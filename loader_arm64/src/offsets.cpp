// loader_arm64/src/offsets.cpp
// C++20 | Android NDK arm64-v8a | Runtime JSON offset loader & native physics state reader
#include "offsets.hpp"

#include <android/log.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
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
    read_intptr(text, "off_game_state_enum", out.off_game_state_enum);
    read_int32(text, "active_aim_state_value", out.active_aim_state_value);

    read_intptr(text, "off_balls_vector_begin", out.off_balls_vector_begin);
    read_intptr(text, "off_balls_vector_end", out.off_balls_vector_end);
    read_intptr(text, "off_cue_ptr", out.off_cue_ptr);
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

    auto mod = MemoryMap::find_module(cfg_.target_library);
    if (!mod) {
        return false;
    }
    module_ = std::move(*mod);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "Found module %s base=0x%lx end=0x%lx (%zu segments)",
                        cfg_.target_library.c_str(),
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
                        "Module attached at 0x%lx, but no manager_rva or manager_aob is configured in offsets.json",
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

    // Dereference entry pointer chain -> GameManager instance
    const uintptr_t entry_rva = resolved_manager_slot_ - module_.base;
    auto manager_opt = MemoryMap::resolve_chain(
        module_.base,
        entry_rva,
        cfg_.game_manager.offsets,
        cfg_.game_manager.final_disp);
    if (!manager_opt) {
        return false;
    }
    const uintptr_t manager_ptr = *manager_opt;

    // Optional state manager gate to verify active match/aim phase
    if (cfg_.off_state_manager_ptr != 0 && cfg_.off_game_state_enum != 0) {
        auto state_mgr = MemoryMap::read<uintptr_t>(manager_ptr + cfg_.off_state_manager_ptr);
        if (state_mgr) {
            auto state_val = MemoryMap::read<int32_t>(*state_mgr + cfg_.off_game_state_enum);
            if (state_val) {
                out.cue.aiming_active = (*state_val == cfg_.active_aim_state_value);
            }
        }
    }

    // Resolve Table instance
    uintptr_t table_ptr = manager_ptr;
    if (cfg_.off_table_ptr != 0) {
        auto t = MemoryMap::read<uintptr_t>(manager_ptr + cfg_.off_table_ptr);
        if (!t) return false;
        table_ptr = *t;
    }

    // Optional dynamic table bounds read (4 consecutive doubles: minX, minY, maxX, maxY)
    if (cfg_.off_table_bounds != 0) {
        double bounds[4] = {};
        if (MemoryMap::safe_read(table_ptr + cfg_.off_table_bounds, bounds, sizeof(bounds))) {
            if (is_valid_coord(bounds[0]) && is_valid_coord(bounds[1]) &&
                is_valid_coord(bounds[2]) && is_valid_coord(bounds[3]) &&
                bounds[2] > bounds[0] && bounds[3] > bounds[1]) {
                out.table.min_x = bounds[0];
                out.table.min_y = bounds[1];
                out.table.max_x = bounds[2];
                out.table.max_y = bounds[3];
                out.table.pockets = {{
                    {bounds[0], bounds[1]},
                    {(bounds[0] + bounds[2]) * 0.5, bounds[1] - 1.5},
                    {bounds[2], bounds[1]},
                    {bounds[0], bounds[3]},
                    {(bounds[0] + bounds[2]) * 0.5, bounds[3] + 1.5},
                    {bounds[2], bounds[3]},
                }};
            }
        }
    }

    // Read std::vector<Ball*> (begin, end) from Table
    auto vec_begin = MemoryMap::read<uintptr_t>(table_ptr + cfg_.off_balls_vector_begin);
    auto vec_end = MemoryMap::read<uintptr_t>(table_ptr + cfg_.off_balls_vector_end);
    if (!vec_begin || !vec_end || *vec_end <= *vec_begin) {
        return false;
    }

    const size_t byte_span = *vec_end - *vec_begin;
    const size_t ptr_count = byte_span / sizeof(uintptr_t);
    if (ptr_count == 0 || ptr_count > 32) {
        return false;
    }

    uintptr_t ball_ptrs[32] = {};
    if (!MemoryMap::safe_read(*vec_begin, ball_ptrs, ptr_count * sizeof(uintptr_t))) {
        return false;
    }

    uint32_t valid_count = 0;
    const size_t capped = ptr_count > out.balls.size() ? out.balls.size() : ptr_count;
    for (size_t i = 0; i < capped; ++i) {
        const uintptr_t bptr = ball_ptrs[i];
        if (bptr == 0) continue;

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

    // Read Cue state (aim angle, spin, power)
    if (cfg_.off_cue_ptr != 0) {
        auto cue_ptr = MemoryMap::read<uintptr_t>(table_ptr + cfg_.off_cue_ptr);
        if (cue_ptr) {
            auto angle = MemoryMap::read<double>(*cue_ptr + cfg_.off_cue_angle);
            if (angle && std::isfinite(*angle)) {
                out.cue.aim_angle_rad = *angle;
                out.cue.spin.x = MemoryMap::read<double>(*cue_ptr + cfg_.off_cue_spin_x).value_or(0.0);
                out.cue.spin.y = MemoryMap::read<double>(*cue_ptr + cfg_.off_cue_spin_y).value_or(0.0);
                out.cue.power = MemoryMap::read<double>(*cue_ptr + cfg_.off_cue_power).value_or(0.5);
                if (cfg_.off_state_manager_ptr == 0) {
                    out.cue.aiming_active = true;
                }
            }
        }
    }

    return true;
}

} // namespace telemetry
