// zygisk_loader/src/zygisk_module.cpp
// C++20 | Android NDK arm64-v8a | Zygisk v5 target-spawn loader & root companion payload handoff
#include "elf_loader.hpp"
#include "ipc_channel.hpp"
#include "zygisk.hpp"

#include <android/log.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <jni.h>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace zygisk_pool {

namespace {

constexpr const char* kLogTag = "pool_zygisk";
constexpr std::string_view kTargetPackage = "com.miniclip.eightballpool";
constexpr const char* kPayloadSoname = "libpool_telemetry.so";
constexpr const char* kRelPayloadPath = "payload/libpool_telemetry.so";
constexpr const char* kFallbackPayloadPaths[] = {
    "/data/adb/modules/pool_telemetry_zygisk/payload/libpool_telemetry.so",
    "/data/adb/modules_update/pool_telemetry_zygisk/payload/libpool_telemetry.so",
};

class JniUtfGuard {
public:
    JniUtfGuard(JNIEnv* env, jstring jstr) noexcept
        : env_(env), jstr_(jstr) {
        if (env_ && jstr_) {
            chars_ = env_->GetStringUTFChars(jstr_, nullptr);
        }
    }

    JniUtfGuard(const JniUtfGuard&) = delete;
    JniUtfGuard& operator=(const JniUtfGuard&) = delete;

    ~JniUtfGuard() {
        if (env_ && jstr_ && chars_) {
            env_->ReleaseStringUTFChars(jstr_, chars_);
        }
    }

    [[nodiscard]] std::string_view view() const noexcept {
        return chars_ ? std::string_view(chars_) : std::string_view{};
    }

private:
    JNIEnv* env_ = nullptr;
    jstring jstr_ = nullptr;
    const char* chars_ = nullptr;
};

ScopedFd open_payload_in_companion(const ScopedFd& mod_dir_fd) noexcept {
    if (mod_dir_fd.valid()) {
        ScopedFd fd(openat(mod_dir_fd.get(), kRelPayloadPath, O_RDONLY | O_CLOEXEC));
        if (fd.valid()) {
            return fd;
        }
    }
    for (const char* abs_path : kFallbackPayloadPaths) {
        ScopedFd fd(open(abs_path, O_RDONLY | O_CLOEXEC));
        if (fd.valid()) {
            return fd;
        }
    }
    return ScopedFd{};
}

void companion_handler(int client_fd_raw) {
    ScopedFd client_fd(client_fd_raw);
    if (!client_fd.valid()) {
        return;
    }

    CompanionRequest req{};
    ScopedFd mod_dir_fd;
    if (!recv_packet_with_opt_fd(client_fd.get(), &req, sizeof(req), mod_dir_fd)) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "companion recv request failed: errno=%d", errno);
        return;
    }

    CompanionResponse resp{};
    resp.magic = kProtocolMagic;

    if (req.magic != kProtocolMagic ||
        req.op != static_cast<uint32_t>(CompanionOp::kRequestPayload)) {
        resp.status = -EINVAL;
        send_packet_with_opt_fd(client_fd.get(), &resp, sizeof(resp), -1);
        return;
    }

    ScopedFd payload_fd = open_payload_in_companion(mod_dir_fd);
    mod_dir_fd.reset();

    if (!payload_fd.valid()) {
        resp.status = -(errno != 0 ? errno : ENOENT);
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "companion could not open %s (status=%d)",
                            kRelPayloadPath, resp.status);
        send_packet_with_opt_fd(client_fd.get(), &resp, sizeof(resp), -1);
        return;
    }

    const ElfAuditResult audit = ElfImageAudit::inspect_fd(payload_fd.get());
    if (!audit.valid) {
        resp.status = -(audit.error_code != 0 ? audit.error_code : ENOEXEC);
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "companion ELF64 audit failed: %s (status=%d)",
                            audit.error_detail.c_str(), resp.status);
        send_packet_with_opt_fd(client_fd.get(), &resp, sizeof(resp), -1);
        return;
    }

    resp.status = 0;
    resp.file_size = audit.file_size;
    resp.entry_point = audit.entry_point;
    resp.phnum = audit.phnum;
    resp.load_segments = audit.load_segments;
    resp.min_align = audit.min_load_align;

    if (!send_packet_with_opt_fd(client_fd.get(), &resp, sizeof(resp), payload_fd.get())) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "companion send_packet_with_opt_fd failed: errno=%d", errno);
    }
}

class PoolZygiskModule final : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api* api, JNIEnv* env) override {
        api_ = api;
        env_ = env;
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs* args) override {
        // Unload the Zygisk loader .so after postAppSpecialize on all processes
        // so zero loader mappings remain in /proc/self/maps or dl_iterate_phdr.
        api_->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);

        is_target_ = false;
        payload_fd_.reset();
        expected_dev_ = 0;
        expected_ino_ = 0;

        if (!args || !args->nice_name || !env_) {
            return;
        }

        const JniUtfGuard proc_name(env_, args->nice_name);
        if (proc_name.view() != kTargetPackage) {
            return;
        }

        is_target_ = true;
        api_->setOption(zygisk::Option::FORCE_DENYLIST_UNMOUNT);

        ScopedFd mod_dir_fd(api_->getModuleDir());
        ScopedFd comp_fd(api_->connectCompanion());
        if (!comp_fd.valid()) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "connectCompanion() failed for %s", kTargetPackage.data());
            return;
        }

        const CompanionRequest req{
            kProtocolMagic,
            static_cast<uint32_t>(CompanionOp::kRequestPayload),
        };
        if (!send_packet_with_opt_fd(comp_fd.get(), &req, sizeof(req), mod_dir_fd.get())) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "failed sending payload request to companion: errno=%d", errno);
            return;
        }
        mod_dir_fd.reset();

        CompanionResponse resp{};
        ScopedFd incoming_fd;
        if (!recv_packet_with_opt_fd(comp_fd.get(), &resp, sizeof(resp), incoming_fd)) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "failed receiving companion response: errno=%d", errno);
            return;
        }
        comp_fd.reset();

        if (resp.magic != kProtocolMagic || resp.status != 0 || !incoming_fd.valid()) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "companion rejected payload handoff: status=%d fd_valid=%d",
                                resp.status, incoming_fd.valid() ? 1 : 0);
            return;
        }

        struct stat pre_st{};
        if (fstat(incoming_fd.get(), &pre_st) != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "fstat(%d) failed before handoff: errno=%d",
                                incoming_fd.get(), errno);
            return;
        }

        if (!api_->exemptFd(incoming_fd.get())) {
            // Android 14-16 USAP / Zygisk Next does not populate fds_to_ignore during
            // specializeAppProcess, so exemptFd() returns false while keeping the fd
            // open. Retain it and verify (st_dev, st_ino) in postAppSpecialize.
            __android_log_print(ANDROID_LOG_WARN, kLogTag,
                                "api->exemptFd(%d) returned false (USAP/ZygiskNext); verifying (dev,ino) in postAppSpecialize",
                                incoming_fd.get());
        }

        expected_dev_ = pre_st.st_dev;
        expected_ino_ = pre_st.st_ino;
        payload_fd_ = std::move(incoming_fd);
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs* /*args*/) override {
        ScopedFd local_fd = std::move(payload_fd_);
        if (!is_target_ || !local_fd.valid()) {
            return;
        }

        struct stat post_st{};
        if (fstat(local_fd.get(), &post_st) != 0 ||
            post_st.st_dev != expected_dev_ ||
            post_st.st_ino != expected_ino_) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "payload fd=%d closed or reassigned across specialization (errno=%d)",
                                local_fd.get(), errno);
            return;
        }

        PayloadHandle payload;
        const bool ok = payload.load_from_fd(local_fd.get(), kPayloadSoname);
        local_fd.reset();

        if (!ok) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "postAppSpecialize failed loading %s", kPayloadSoname);
            return;
        }

        // Keep libpool_telemetry.so resident (its constructor launches worker_loop)
        // while Zygisk dlcloses this loader library immediately after return.
        payload.release_resident();
    }

    void preServerSpecialize(zygisk::ServerSpecializeArgs* /*args*/) override {
        api_->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
    }

private:
    zygisk::Api* api_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool is_target_ = false;
    dev_t expected_dev_ = 0;
    ino_t expected_ino_ = 0;
    ScopedFd payload_fd_{};
};

} // namespace

} // namespace zygisk_pool

REGISTER_ZYGISK_MODULE(zygisk_pool::PoolZygiskModule)
REGISTER_ZYGISK_COMPANION(zygisk_pool::companion_handler)
