// loader_arm64/src/offsets.cpp
// C++20 | Android NDK arm64-v8a | Runtime JSON offset loader & native physics state reader
#include "offsets.hpp"

#include <android/log.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <sstream>

namespace telemetry {

namespace {

constexpr const char* kLogTag = "pool_telemetry";

void trim_ws(std::string_view& sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
}

// Locates `"key" : <value_token>` in a flat or lightly nested JSON document.
std::optional<std::string> extract_json_raw(std::string_view json, std::string_view key) {
    std::string quoted_key;
    quoted_key.reserve(key.size() + 2);
    quoted_key.push_back('"');
    quoted_key.append(key);
    quoted_key.push_back('"');

    size_t pos = 0;
    while (true) {
        pos = json.find(quoted_key, pos);
        if (pos == std::string_view::npos) return std::nullopt;
        size_t after = pos + quoted_key.size();
        while (after < json.size() && (json[after] == ' ' || json[after] == '\t' || json[after] == '\r' || json[after] == '\n')) {
            ++after;
        }
        if (after < json.size() && json[after] == ':') {
            pos = after + 1;
            break;
        }
        pos = after;
    }

    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) {
        ++pos;
    }
    if (pos >= json.size()) return std::nullopt;

    if (json[pos] == '"') {
        size_t end = pos + 1;
        while (end < json.size()) {
            if (json[end] == '\\' && end + 1 < json.size()) {
                end += 2;
                continue;
            }
            if (json[end] == '"') break;
            ++end;
        }
        if (end >= json.size()) return std::nullopt;
        return std::string(json.substr(pos + 1, end - pos - 1));
    }

    if (json[pos] == '[') {
        size_t end = json.find(']', pos);
        if (end == std::string_view::npos) return std::nullopt;
        return std::string(json.substr(pos, end - pos + 1));
    }

    size_t end = pos;
    while (end < json.size() && json[end] != ',' && json[end] != '}' && json[end] != ']' &&
           json[end] != '\n' && json[end] != '\r') {
        ++end;
    }
    std::string_view tok = json.substr(pos, end - pos);
    trim_ws(tok);
    return std::string(tok);
}

bool parse_int64_token(const std::string& raw, int64_t& out) noexcept {
    if (raw.empty()) return false;
    char* end_ptr = nullptr;
    const int base = (raw.size() > 2 && raw[0] == '0' && (raw[1] == 'x' || raw[1] == 'X')) ? 16 : 10;
    const long long val = std::strtoll(raw.c_str(), &end_ptr, base);
    if (end_ptr == raw.c_str()) return false;
    out = static_cast<int64_t>(val);
    return true;
}

bool parse_double_token(const std::string& raw, double& out) noexcept {
    if (raw.empty()) return false;
    char* end_ptr = nullptr;
    const double val = std::strtod(raw.c_str(), &end_ptr);
    if (end_ptr == raw.c_str() || !std::isfinite(val)) return false;
    out = val;
    return true;
}

void read_intptr(std::string_view json, std::string_view key, intptr_t& dst) {
    if (auto raw = extract_json_raw(json, key)) {
        int64_t v = 0;
        if (parse_int64_token(*raw, v)) {
            dst = static_cast<intptr_t>(v);
        }
    }
}

void read_uintptr(std::string_view json, std::string_view key, uintptr_t& dst) {
    if (auto raw = extract_json_raw(json, key)) {
        int64_t v = 0;
        if (parse_int64_token(*raw, v) && v >= 0) {
            dst = static_cast<uintptr_t>(v);
        }
    }
}

void read_int32(std::string_view json, std::string_view key, int32_t& dst) {
    if (auto raw = extract_json_raw(json, key)) {
        int64_t v = 0;
        if (parse_int64_token(*raw, v)) {
            dst = static_cast<int32_t>(v);
        }
    }
}

void read_double(std::string_view json, std::string_view key, double& dst) {
    if (auto raw = extract_json_raw(json, key)) {
        double v = 0.0;
        if (parse_double_token(*raw, v)) {
            dst = v;
        }
    }
}

void read_float(std::string_view json, std::string_view key, float& dst) {
    if (auto raw = extract_json_raw(json, key)) {
        double v = 0.0;
        if (parse_double_token(*raw, v)) {
            dst = static_cast<float>(v);
        }
    }
}

void read_bool(std::string_view json, std::string_view key, bool& dst) {
    if (auto raw = extract_json_raw(json, key)) {
        if (*raw == "true" || *raw == "1") dst = true;
        else if (*raw == "false" || *raw == "0") dst = false;
    }
}

void read_offset_array(std::string_view json, std::string_view key, std::vector<intptr_t>& dst) {
    auto raw = extract_json_raw(json, key);
    if (!raw || raw->size() < 2 || raw->front() != '[' || raw->back() != ']') {
        return;
    }
    dst.clear();
    std::string inner = raw->substr(1, raw->size() - 2);
    std::stringstream ss(inner);
    std::string item;
    while (std::getline(ss, item, ',')) {
        std::string_view sv(item);
        trim_ws(sv);
        // Strip optional quotes around hex offset strings
        if (sv.size() >= 2 && sv.front() == '"' && sv.back() == '"') {
            sv.remove_prefix(1);
            sv.remove_suffix(1);
        }
        int64_t v = 0;
        if (parse_int64_token(std::string(sv), v)) {
            dst.push_back(static_cast<intptr_t>(v));
        }
    }
}

bool is_valid_coord(double v) noexcept {
    return std::isfinite(v) && std::abs(v) < 10000.0;
}

bool is_user_ptr(uintptr_t p) noexcept {
    const uintptr_t u = p & 0x00FFFFFFFFFFFFFFull;
    return u >= 0x10000ull && u <= 0x0000FFFFFFFFFFFFull;
}

// Reads element pointers from a GNUstep NSArray (inline _objects @ +0x10)
// or NSMutableArray (_capacity @ +0x10, _objects* @ +0x18).
size_t read_nsarray_ptrs(uintptr_t arr_ptr, uintptr_t* out_ptrs, size_t max_ptrs) noexcept {
    if (!is_user_ptr(arr_ptr) || !out_ptrs || max_ptrs == 0) {
        return 0;
    }
    auto count_opt = MemoryMap::read<uint64_t>(arr_ptr + 0x08);
    if (!count_opt || *count_opt == 0 || *count_opt > 128) {
        return 0;
    }
    const size_t count = static_cast<size_t>(*count_opt);
    const size_t to_read = count > max_ptrs ? max_ptrs : count;

    auto slot10 = MemoryMap::read<uintptr_t>(arr_ptr + 0x10);
    auto slot18 = MemoryMap::read<uintptr_t>(arr_ptr + 0x18);
    if (!slot10) {
        return 0;
    }

    // NSMutableArray stores _capacity (small integer >= count) at +0x10 and _objects* at +0x18.
    // Inline NSArray stores _objects[0] (canonical object pointer) directly at +0x10.
    uintptr_t data_base = arr_ptr + 0x10;
    if (*slot10 >= count && *slot10 <= 4096 && slot18 && is_user_ptr(*slot18)) {
        data_base = *slot18;
    }

    if (!MemoryMap::safe_read(data_base, out_ptrs, to_read * sizeof(uintptr_t))) {
        return 0;
    }
    return to_read;
}

std::optional<ModuleView> find_decrypted_game_module() {
    auto regions = MemoryMap::snapshot_regions();
    std::string best_path;
    size_t best_exec_span = 0;

    for (const auto& r : regions) {
        if ((r.perms & 4u) == 0) continue; // require executable
        if (r.pathname.find("eightballpool") == std::string::npos) continue;
        if (r.pathname.find(".apk") != std::string::npos ||
            r.pathname.find(".jar") != std::string::npos ||
            r.pathname.find(".vdex") != std::string::npos ||
            r.pathname.find(".odex") != std::string::npos) {
            continue;
        }
        const size_t span = static_cast<size_t>(r.end - r.start);
        if (span > best_exec_span && span >= (32u * 1024u * 1024u)) {
            best_exec_span = span;
            best_path = r.pathname;
        }
    }

    if (best_path.empty()) {
        return std::nullopt;
    }

    ModuleView mod{};
    mod.name = best_path;
    for (const auto& r : regions) {
        if (r.pathname != best_path) continue;
        if (mod.base == 0 || r.start < mod.base) mod.base = r.start;
        if (r.end > mod.end) mod.end = r.end;
        mod.regions.push_back(r);
    }
    return mod.base != 0 ? std::optional<ModuleView>(std::move(mod)) : std::nullopt;
}

} // namespace

TableBounds GameMemoryReader::build_standard_table() {
    TableBounds t{};
    t.min_x = -127.0;
    t.max_x = 127.0;
    t.min_y = -63.5;
    t.max_y = 63.5;
    t.pocket_radius = 8.0;
    t.pockets = {{
        {t.min_x, t.min_y},
        {0.0,     t.min_y - 1.5},
        {t.max_x, t.min_y},
        {t.min_x, t.max_y},
        {0.0,     t.max_y + 1.5},
        {t.max_x, t.max_y},
    }};
    return t;
}

bool GameMemoryReader::parse_json_config(const std::string& text, OffsetConfig& out) {
    out = OffsetConfig{};
    out.default_table = build_standard_table();

    if (auto s = extract_json_raw(text, "target_library")) {
        if (!s->empty()) out.target_library = *s;
    }
    if (auto s = extract_json_raw(text, "build_tag")) {
        out.config_build_tag = *s;
    }
    if (auto s = extract_json_raw(text, "manager_symbol")) {
        out.manager_symbol = *s;
    }

    read_uintptr(text, "manager_rva", out.game_manager.rva);
    read_offset_array(text, "manager_offsets", out.game_manager.offsets);
    read_intptr(text, "manager_final_disp", out.game_manager.final_disp);
    if (auto s = extract_json_raw(text, "manager_aob")) {
        out.game_manager.aob_pattern = *s;
    }
    read_int32(text, "manager_aob_insn_offset", out.game_manager.aob_insn_offset);
    read_bool(text, "manager_aob_is_ldr", out.game_manager.aob_is_ldr);

    read_intptr(text, "off_table_ptr", out.off_table_ptr);
    read_intptr(text, "off_state_manager_ptr", out.off_state_manager_ptr);
    read_intptr(text, "off_state_stack_ptr", out.off_state_stack_ptr);
    read_intptr(text, "off_game_state_enum", out.off_game_state_enum);
    read_int32(text, "active_aim_state_value", out.active_aim_state_value);

    read_intptr(text, "off_balls_nsarray_ptr", out.off_balls_nsarray_ptr);
    read_intptr(text, "off_balls_vector_begin", out.off_balls_vector_begin);
    read_intptr(text, "off_balls_vector_end", out.off_balls_vector_end);
    read_intptr(text, "off_cue_ptr", out.off_cue_ptr);
    read_intptr(text, "off_cue_guide_ptr", out.off_cue_guide_ptr);
    read_intptr(text, "off_cue_prev_angle", out.off_cue_prev_angle);
    read_intptr(text, "off_english_control_ptr", out.off_english_control_ptr);
    read_intptr(text, "off_table_bounds", out.off_table_bounds);

    read_intptr(text, "off_ball_pos_x", out.off_ball_pos_x);
    read_intptr(text, "off_ball_pos_y", out.off_ball_pos_y);
    read_intptr(text, "off_ball_vel_x", out.off_ball_vel_x);
    read_intptr(text, "off_ball_vel_y", out.off_ball_vel_y);
    read_intptr(text, "off_ball_radius", out.off_ball_radius);
    read_intptr(text, "off_ball_id", out.off_ball_id);
    read_intptr(text, "off_ball_state", out.off_ball_state);

    read_intptr(text, "off_cue_angle", out.off_cue_angle);
    read_intptr(text, "off_cue_spin_x", out.off_cue_spin_x);
    read_intptr(text, "off_cue_spin_y", out.off_cue_spin_y);
    read_intptr(text, "off_cue_power", out.off_cue_power);

    read_double(text, "table_min_x", out.default_table.min_x);
    read_double(text, "table_max_x", out.default_table.max_x);
    read_double(text, "table_min_y", out.default_table.min_y);
    read_double(text, "table_max_y", out.default_table.max_y);
    read_double(text, "pocket_radius", out.default_table.pocket_radius);
    out.default_table.pockets = {{
        {out.default_table.min_x, out.default_table.min_y},
        {0.0,                     out.default_table.min_y - 1.5},
        {out.default_table.max_x, out.default_table.min_y},
        {out.default_table.min_x, out.default_table.max_y},
        {0.0,                     out.default_table.max_y + 1.5},
        {out.default_table.max_x, out.default_table.max_y},
    }};

    read_float(text, "ndc_center_x", out.viewport.ndc_center_x);
    read_float(text, "ndc_center_y", out.viewport.ndc_center_y);
    read_float(text, "ndc_scale_x", out.viewport.ndc_scale_x);
    read_float(text, "ndc_scale_y", out.viewport.ndc_scale_y);
    read_bool(text, "invert_y", out.viewport.invert_y);

    return true;
}

bool GameMemoryReader::load_config_file(const std::string& json_path) {
    std::ifstream file(json_path);
    if (!file.is_open()) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "Config not found at %s; using defaults (awaiting offset config)",
                            json_path.c_str());
        cfg_.default_table = build_standard_table();
        return false;
    }

    std::ostringstream ss;
    ss << file.rdbuf();
    const bool ok = parse_json_config(ss.str(), cfg_);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "Loaded config [%s] target=%s rva=0x%lx aob_len=%zu",
                        cfg_.config_build_tag.c_str(),
                        cfg_.target_library.c_str(),
                        static_cast<unsigned long>(cfg_.game_manager.rva),
                        cfg_.game_manager.aob_pattern.size());
    return ok;
}

bool GameMemoryReader::attach_target() {
    attached_ = false;
    resolved_manager_slot_ = 0;

    // Priority 0: Exported dynamic symbol (works even when libloader maps an unlinked randomized path)
    if (!cfg_.manager_symbol.empty()) {
        void* sym = dlsym(RTLD_DEFAULT, cfg_.manager_symbol.c_str());
        if (sym != nullptr) {
            Dl_info info{};
            if (dladdr(sym, &info) != 0 && info.dli_fbase != nullptr) {
                module_.base = reinterpret_cast<uintptr_t>(info.dli_fbase);
                module_.name = info.dli_fname ? info.dli_fname : cfg_.target_library;
            } else if (auto dec = find_decrypted_game_module()) {
                module_ = std::move(*dec);
            } else {
                module_.base = reinterpret_cast<uintptr_t>(sym);
                module_.name = cfg_.target_library;
            }
            resolved_manager_slot_ = reinterpret_cast<uintptr_t>(sym);
            attached_ = true;
            __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                "Attached via symbol %s=%p base=0x%lx rva=0x%lx",
                                cfg_.manager_symbol.c_str(),
                                sym,
                                static_cast<unsigned long>(module_.base),
                                static_cast<unsigned long>(resolved_manager_slot_ - module_.base));
            return true;
        }
    }

    auto mod = MemoryMap::find_module(cfg_.target_library);
    if (!mod) {
        mod = find_decrypted_game_module();
    }
    if (!mod) {
        return false;
    }
    module_ = std::move(*mod);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "Found module %s base=0x%lx end=0x%lx (%zu segments)",
                        module_.name.c_str(),
                        static_cast<unsigned long>(module_.base),
                        static_cast<unsigned long>(module_.end),
                        module_.regions.size());

    // Priority 1: ARM64 AOB pattern scan + ADRP/LDR or ADRP/ADD PC-relative decode
    if (!cfg_.game_manager.aob_pattern.empty()) {
        if (auto pat = BytePattern::parse(cfg_.game_manager.aob_pattern)) {
            if (auto hit = MemoryMap::scan_module(module_, *pat, true)) {
                const uintptr_t insn_addr = static_cast<uintptr_t>(
                    static_cast<intptr_t>(*hit) + cfg_.game_manager.aob_insn_offset);
                auto decoded = cfg_.game_manager.aob_is_ldr
                                   ? MemoryMap::decode_adrp_ldr(insn_addr)
                                   : MemoryMap::decode_adrp_add(insn_addr);
                if (decoded) {
                    resolved_manager_slot_ = *decoded;
                    attached_ = true;
                    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                        "Resolved manager via AOB hit=0x%lx -> slot=0x%lx (rva=0x%lx)",
                                        static_cast<unsigned long>(*hit - module_.base),
                                        static_cast<unsigned long>(resolved_manager_slot_),
                                        static_cast<unsigned long>(resolved_manager_slot_ - module_.base));
                    return true;
                }
            }
        }
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "AOB pattern did not resolve; falling back to RVA");
    }

    // Priority 2: Explicit RVA from offsets.json
    if (cfg_.game_manager.rva != 0) {
        resolved_manager_slot_ = module_.base + cfg_.game_manager.rva;
        attached_ = true;
        return true;
    }

    __android_log_print(ANDROID_LOG_WARN, kLogTag,
                        "Module attached at 0x%lx, but no manager_symbol/rva/aob configured",
                        static_cast<unsigned long>(module_.base));
    return false;
}

bool GameMemoryReader::poll_snapshot(GameSnapshot& out) const noexcept {
    out = GameSnapshot{};
    out.table = cfg_.default_table;
    out.viewport = cfg_.viewport;

    if (!is_attached()) {
        return false;
    }

    // Dereference entry pointer slot -> GameManager instance
    uintptr_t manager_ptr = 0;
    if (cfg_.game_manager.offsets.empty() ||
        (cfg_.game_manager.offsets.size() == 1 && cfg_.game_manager.offsets[0] == 0 &&
         cfg_.game_manager.final_disp == 0)) {
        auto direct = MemoryMap::read<uintptr_t>(resolved_manager_slot_);
        if (!direct || !is_user_ptr(*direct)) {
            return false;
        }
        manager_ptr = *direct;
    } else {
        const uintptr_t entry_rva = resolved_manager_slot_ - module_.base;
        auto manager_opt = MemoryMap::resolve_chain(
            module_.base,
            entry_rva,
            cfg_.game_manager.offsets,
            cfg_.game_manager.final_disp);
        if (!manager_opt || !is_user_ptr(*manager_opt)) {
            return false;
        }
        manager_ptr = *manager_opt;
    }

    // Read active state from StateManager -> mStateStack (NSMutableArray<State*>) -> top->mStateId
    if (cfg_.off_state_manager_ptr != 0 && cfg_.off_game_state_enum != 0) {
        auto state_mgr = MemoryMap::read<uintptr_t>(manager_ptr + cfg_.off_state_manager_ptr);
        if (state_mgr && is_user_ptr(*state_mgr)) {
            if (cfg_.off_state_stack_ptr != 0) {
                auto stack_arr = MemoryMap::read<uintptr_t>(*state_mgr + cfg_.off_state_stack_ptr);
                uintptr_t state_ptrs[16] = {};
                const size_t scount = stack_arr ? read_nsarray_ptrs(*stack_arr, state_ptrs, 16) : 0;
                if (scount > 0 && is_user_ptr(state_ptrs[scount - 1])) {
                    auto state_val = MemoryMap::read<int32_t>(state_ptrs[scount - 1] + cfg_.off_game_state_enum);
                    if (state_val) {
                        out.cue.aiming_active = (*state_val == cfg_.active_aim_state_value);
                    }
                }
            } else {
                auto state_val = MemoryMap::read<int32_t>(*state_mgr + cfg_.off_game_state_enum);
                if (state_val) {
                    out.cue.aiming_active = (*state_val == cfg_.active_aim_state_value);
                }
            }
        }
    }

    // Resolve Table instance (GameManager::mTable)
    uintptr_t table_ptr = manager_ptr;
    if (cfg_.off_table_ptr != 0) {
        auto t = MemoryMap::read<uintptr_t>(manager_ptr + cfg_.off_table_ptr);
        if (!t || !is_user_ptr(*t)) return false;
        table_ptr = *t;
    }

    // Optional dynamic table bounds read (MCRect: origin_x, origin_y, width, height)
    if (cfg_.off_table_bounds != 0) {
        double bounds[4] = {};
        if (MemoryMap::safe_read(table_ptr + cfg_.off_table_bounds, bounds, sizeof(bounds))) {
            if (is_valid_coord(bounds[0]) && is_valid_coord(bounds[1]) &&
                is_valid_coord(bounds[2]) && is_valid_coord(bounds[3]) &&
                bounds[2] > 50.0 && bounds[3] > 25.0) {
                const double min_x = bounds[0];
                const double min_y = bounds[1];
                const double max_x = bounds[0] + bounds[2];
                const double max_y = bounds[1] + bounds[3];
                if (max_x > min_x + 50.0 && max_y > min_y + 25.0) {
                    out.table.min_x = min_x;
                    out.table.min_y = min_y;
                    out.table.max_x = max_x;
                    out.table.max_y = max_y;
                    out.table.pockets = {{
                        {min_x, min_y},
                        {(min_x + max_x) * 0.5, min_y - 1.5},
                        {max_x, min_y},
                        {min_x, max_y},
                        {(min_x + max_x) * 0.5, max_y + 1.5},
                        {max_x, max_y},
                    }};
                }
            }
        }
    }

    // Read Ball* pointers from Table::mBalls (NSArray*) or fallback std::vector<Ball*>
    uintptr_t ball_ptrs[32] = {};
    size_t ptr_count = 0;

    if (cfg_.off_balls_nsarray_ptr != 0) {
        auto arr_ptr = MemoryMap::read<uintptr_t>(table_ptr + cfg_.off_balls_nsarray_ptr);
        if (arr_ptr) {
            ptr_count = read_nsarray_ptrs(*arr_ptr, ball_ptrs, 32);
        }
    } else if (cfg_.off_balls_vector_begin != 0 && cfg_.off_balls_vector_end != 0) {
        auto vec_begin = MemoryMap::read<uintptr_t>(table_ptr + cfg_.off_balls_vector_begin);
        auto vec_end = MemoryMap::read<uintptr_t>(table_ptr + cfg_.off_balls_vector_end);
        if (vec_begin && vec_end && *vec_end > *vec_begin) {
            const size_t n = (*vec_end - *vec_begin) / sizeof(uintptr_t);
            if (n > 0 && n <= 32 && MemoryMap::safe_read(*vec_begin, ball_ptrs, n * sizeof(uintptr_t))) {
                ptr_count = n;
            }
        }
    }

    if (ptr_count == 0) {
        return false;
    }

    uint32_t valid_count = 0;
    const size_t capped = ptr_count > out.balls.size() ? out.balls.size() : ptr_count;
    for (size_t i = 0; i < capped; ++i) {
        const uintptr_t bptr = ball_ptrs[i];
        if (!is_user_ptr(bptr)) continue;

        auto px = MemoryMap::read<double>(bptr + cfg_.off_ball_pos_x);
        auto py = MemoryMap::read<double>(bptr + cfg_.off_ball_pos_y);
        if (!px || !py || !is_valid_coord(*px) || !is_valid_coord(*py)) {
            continue;
        }

        BallSnapshot& dst = out.balls[valid_count];
        dst.pos = {*px, *py};
        dst.vel.x = MemoryMap::read<double>(bptr + cfg_.off_ball_vel_x).value_or(0.0);
        dst.vel.y = MemoryMap::read<double>(bptr + cfg_.off_ball_vel_y).value_or(0.0);
        const double rad = MemoryMap::read<double>(bptr + cfg_.off_ball_radius).value_or(3.800475);
        dst.radius = (std::isfinite(rad) && rad > 0.5 && rad < 20.0) ? rad : 3.800475;
        dst.id = MemoryMap::read<int32_t>(bptr + cfg_.off_ball_id).value_or(static_cast<int32_t>(i));
        dst.state = MemoryMap::read<int32_t>(bptr + cfg_.off_ball_state).value_or(0);
        dst.valid = true;
        ++valid_count;
    }

    if (valid_count == 0) {
        return false;
    }
    out.ball_count = valid_count;
    out.in_match = true;

    // Read VisualCue from GameManager::mVisualCue (+0x500) -> mVisualGuide (+0x3e8) -> aimAngle (+0x28)
    if (cfg_.off_cue_ptr != 0) {
        auto cue_ptr = MemoryMap::read<uintptr_t>(manager_ptr + cfg_.off_cue_ptr);
        if (cue_ptr && is_user_ptr(*cue_ptr)) {
            std::optional<double> angle;
            if (cfg_.off_cue_guide_ptr != 0) {
                auto guide_ptr = MemoryMap::read<uintptr_t>(*cue_ptr + cfg_.off_cue_guide_ptr);
                if (guide_ptr && is_user_ptr(*guide_ptr)) {
                    angle = MemoryMap::read<double>(*guide_ptr + cfg_.off_cue_angle);
                }
            }
            if ((!angle || !std::isfinite(*angle)) && cfg_.off_cue_prev_angle != 0) {
                angle = MemoryMap::read<double>(*cue_ptr + cfg_.off_cue_prev_angle);
            }
            if (angle && std::isfinite(*angle)) {
                out.cue.aim_angle_rad = *angle;
                out.cue.power = MemoryMap::read<double>(*cue_ptr + cfg_.off_cue_power).value_or(0.5);
                if (cfg_.off_state_manager_ptr == 0) {
                    out.cue.aiming_active = true;
                }
            }
        }
    }

    // Read spin (english) from GameManager::mVisualEnglishControl (+0x510)
    if (cfg_.off_english_control_ptr != 0) {
        auto eng_ptr = MemoryMap::read<uintptr_t>(manager_ptr + cfg_.off_english_control_ptr);
        if (eng_ptr && is_user_ptr(*eng_ptr)) {
            out.cue.spin.x = MemoryMap::read<double>(*eng_ptr + cfg_.off_cue_spin_x).value_or(0.0);
            out.cue.spin.y = MemoryMap::read<double>(*eng_ptr + cfg_.off_cue_spin_y).value_or(0.0);
        }
    }

    return true;
}

} // namespace telemetry
