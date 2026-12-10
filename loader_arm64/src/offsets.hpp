// loader_arm64/src/offsets.hpp
// C++20 | Android NDK arm64-v8a | Offset schema, runtime config loader & native state reader
#pragma once

#include "memory_map.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace telemetry {

struct Vec2d {
    double x = 0.0;
    double y = 0.0;
};

struct BallSnapshot {
    int32_t id = -1;       // 0 = cue ball, 1..15 = object balls
    int32_t state = 0;     // 0 = on table, non-zero = pocketed / inactive
    Vec2d pos{};           // native physics world units
    Vec2d vel{};
    double radius = 3.800475;
    bool valid = false;
};

struct TableBounds {
    double min_x = -127.0;
    double max_x = 127.0;
    double min_y = -63.5;
    double max_y = 63.5;
    double pocket_radius = 8.0;
    std::array<Vec2d, 6> pockets{};
};

struct CueSnapshot {
    double aim_angle_rad = 0.0;
    Vec2d spin{};          // normalized [-1, 1] english (x) and follow/draw (y)
    double power = 0.0;    // normalized [0, 1]
    bool aiming_active = false;
};

struct ViewportMapping {
    // Maps native physics world coordinates -> normalized OpenGL clip space [-1, 1]
    // Configured via offsets.json or auto-calibrated from table screen-space bounds.
    float ndc_center_x = 0.0f;
    float ndc_center_y = -0.04f;
    float ndc_scale_x = 0.00615f;
    float ndc_scale_y = 0.01095f;
    bool invert_y = false;
};

struct GameSnapshot {
    bool in_match = false;
    uint32_t ball_count = 0;
    std::array<BallSnapshot, 16> balls{};
    CueSnapshot cue{};
    TableBounds table{};
    ViewportMapping viewport{};
};

struct PointerChainConfig {
    uintptr_t rva = 0;
    std::vector<intptr_t> offsets;
    intptr_t final_disp = 0;
    std::string aob_pattern;     // Optional ARM64 AOB locating an ADRP+LDR/ADD site
    int32_t aob_insn_offset = 0; // Byte offset from pattern hit to ADRP instruction
    bool aob_is_ldr = true;      // true = ADRP+LDR, false = ADRP+ADD
};

struct OffsetConfig {
    std::string target_library = "libgame-client";
    std::string config_build_tag = "unconfigured";

    // Entry chain resolving the active GameManager / Table instance pointer
    PointerChainConfig game_manager;

    // Field offsets relative to GameManager instance
    intptr_t off_table_ptr = 0;
    intptr_t off_state_manager_ptr = 0;
    intptr_t off_game_state_enum = 0;
    int32_t active_aim_state_value = 4;

    // Field offsets relative to Table instance
    intptr_t off_balls_vector_begin = 0;
    intptr_t off_balls_vector_end = 0;
    intptr_t off_cue_ptr = 0;
    intptr_t off_table_bounds = 0; // Optional 4x double (minX, minY, maxX, maxY)

    // Field offsets relative to each Ball instance
    intptr_t off_ball_pos_x = 0;
    intptr_t off_ball_pos_y = 8;
    intptr_t off_ball_vel_x = 16;
    intptr_t off_ball_vel_y = 24;
    intptr_t off_ball_radius = 32;
    intptr_t off_ball_id = 40;
    intptr_t off_ball_state = 44;

    // Field offsets relative to Cue instance
    intptr_t off_cue_angle = 0;
    intptr_t off_cue_spin_x = 8;
    intptr_t off_cue_spin_y = 16;
    intptr_t off_cue_power = 24;

    // Default table geometry & viewport projection calibration
    TableBounds default_table{};
    ViewportMapping viewport{};

    [[nodiscard]] bool has_valid_entry() const noexcept {
        return game_manager.rva != 0 || !game_manager.aob_pattern.empty();
    }
};

class GameMemoryReader {
public:
    GameMemoryReader() = default;

    // Loads configuration from JSON file on disk (returns false if absent or invalid).
    bool load_config_file(const std::string& json_path);

    // Resolves the target shared library and entry point (AOB scan preferred, RVA fallback).
    bool attach_target();

    // Reads the live native table, cue, and ball state into `out`.
    bool poll_snapshot(GameSnapshot& out) const noexcept;

    [[nodiscard]] bool is_attached() const noexcept { return attached_ && resolved_manager_slot_ != 0; }
    [[nodiscard]] uintptr_t module_base() const noexcept { return module_.base; }
    [[nodiscard]] const OffsetConfig& config() const noexcept { return cfg_; }

private:
    static TableBounds build_standard_table();
    static bool parse_json_config(const std::string& text, OffsetConfig& out);

    OffsetConfig cfg_{};
    ModuleView module_{};
    uintptr_t resolved_manager_slot_ = 0;
    bool attached_ = false;
};

} // namespace telemetry
