// loader_arm64/src/physics_sim.hpp
// C++20 | Android NDK arm64-v8a | Deterministic 2D rigid-body cue & cushion trajectory solver
#pragma once

#include "offsets.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace telemetry {

struct LineSegment {
    Vec2d a{};
    Vec2d b{};
    uint32_t color_rgba = 0xFFFFFFFFu;
    float width_px = 2.0f;
};

struct CircleMarker {
    Vec2d center{};
    double radius = 3.800475;
    uint32_t color_rgba = 0xFFFFFFFFu;
};

struct TrajectoryFrame {
    bool active = false;
    ViewportMapping viewport{};
    std::vector<LineSegment> segments;
    std::vector<CircleMarker> circles;
    bool pocket_predicted = false;
    int32_t target_ball_id = -1;
    int32_t target_pocket_index = -1;
};

struct PhysicsParams {
    int max_cue_bounces = 2;
    int max_object_bounces = 3;
    double cushion_restitution = 0.804;
    double max_ray_length = 420.0;
    double cue_deflection_preview_len = 72.0;
};

class PhysicsSolver {
public:
    using Params = PhysicsParams;

    static TrajectoryFrame solve(const GameSnapshot& snap, const Params& params = Params{});

private:
    struct BallHit {
        bool hit = false;
        double distance = 0.0;
        Vec2d ghost_center{};
        int32_t ball_index = -1;
    };

    struct RailHit {
        bool hit = false;
        bool pocketed = false;
        int32_t pocket_index = -1;
        double distance = 0.0;
        Vec2d point{};
        Vec2d reflected_dir{};
    };

    static BallHit sweep_against_balls(
        const GameSnapshot& snap,
        int32_t ignore_idx,
        Vec2d origin,
        Vec2d unit_dir,
        double ball_radius,
        double max_dist) noexcept;

    static RailHit trace_to_rail_or_pocket(
        const TableBounds& table,
        Vec2d origin,
        Vec2d unit_dir,
        double ball_radius,
        double max_dist) noexcept;
};

} // namespace telemetry
