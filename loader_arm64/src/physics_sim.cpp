// loader_arm64/src/physics_sim.cpp
// C++20 | Android NDK arm64-v8a | Swept sphere-sphere collision, cushion bank & pocket jaw solver
#include "physics_sim.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace telemetry {

namespace {

constexpr double kEps = 1e-7;

// Packed 0xRRGGBBAA color helpers
constexpr uint32_t kColCuePrimary   = 0xF5F7FAEEu; // crisp white
constexpr uint32_t kColCueDeflect   = 0x4FC3F7CCu; // cyan cue deflection
constexpr uint32_t kColObjectPath   = 0x69F0AEEEu; // emerald object path
constexpr uint32_t kColPocketLock   = 0xFFD740FFu; // gold pocket-lock highlight
constexpr uint32_t kColGhostRing    = 0xFFFFFFDDu;

inline double dot(Vec2d a, Vec2d b) noexcept {
    return a.x * b.x + a.y * b.y;
}

inline double len_sq(Vec2d v) noexcept {
    return v.x * v.x + v.y * v.y;
}

inline Vec2d normalize(Vec2d v) noexcept {
    const double l = std::sqrt(len_sq(v));
    if (l < kEps) return {1.0, 0.0};
    return {v.x / l, v.y / l};
}

inline Vec2d add(Vec2d a, Vec2d b) noexcept {
    return {a.x + b.x, a.y + b.y};
}

inline Vec2d sub(Vec2d a, Vec2d b) noexcept {
    return {a.x - b.x, a.y - b.y};
}

inline Vec2d scale(Vec2d v, double s) noexcept {
    return {v.x * s, v.y * s};
}

} // namespace

PhysicsSolver::BallHit PhysicsSolver::sweep_against_balls(
    const GameSnapshot& snap,
    int32_t ignore_idx,
    Vec2d origin,
    Vec2d unit_dir,
    double ball_radius,
    double max_dist) noexcept {
    BallHit best{};
    best.distance = max_dist;

    for (uint32_t i = 0; i < snap.ball_count; ++i) {
        if (static_cast<int32_t>(i) == ignore_idx) continue;
        const BallSnapshot& b = snap.balls[i];
        if (!b.valid || b.state != 0) continue;

        const double sum_r = ball_radius + b.radius;
        const Vec2d to_ball = sub(b.pos, origin);
        const double proj = dot(to_ball, unit_dir);
        if (proj <= kEps) continue;

        const double perp_sq = len_sq(to_ball) - proj * proj;
        const double sum_r_sq = sum_r * sum_r;
        if (perp_sq >= sum_r_sq) continue;

        const double back = std::sqrt(std::max(0.0, sum_r_sq - perp_sq));
        const double hit_t = proj - back;
        if (hit_t > kEps && hit_t < best.distance) {
            best.hit = true;
            best.distance = hit_t;
            best.ghost_center = add(origin, scale(unit_dir, hit_t));
            best.ball_index = static_cast<int32_t>(i);
        }
    }

    return best;
}

PhysicsSolver::RailHit PhysicsSolver::trace_to_rail_or_pocket(
    const TableBounds& table,
    Vec2d origin,
    Vec2d unit_dir,
    double ball_radius,
    double max_dist) noexcept {
    RailHit result{};

    const double min_x = table.min_x + ball_radius;
    const double max_x = table.max_x - ball_radius;
    const double min_y = table.min_y + ball_radius;
    const double max_y = table.max_y - ball_radius;

    double best_t = max_dist;
    Vec2d normal{0.0, 0.0};

    if (unit_dir.x < -kEps) {
        const double t = (min_x - origin.x) / unit_dir.x;
        if (t > kEps && t < best_t) {
            best_t = t;
            normal = {1.0, 0.0};
        }
    } else if (unit_dir.x > kEps) {
        const double t = (max_x - origin.x) / unit_dir.x;
        if (t > kEps && t < best_t) {
            best_t = t;
            normal = {-1.0, 0.0};
        }
    }

    if (unit_dir.y < -kEps) {
        const double t = (min_y - origin.y) / unit_dir.y;
        if (t > kEps && t < best_t) {
            best_t = t;
            normal = {0.0, 1.0};
        }
    } else if (unit_dir.y > kEps) {
        const double t = (max_y - origin.y) / unit_dir.y;
        if (t > kEps && t < best_t) {
            best_t = t;
            normal = {0.0, -1.0};
        }
    }

    if (best_t >= max_dist) {
        result.hit = false;
        result.distance = max_dist;
        result.point = add(origin, scale(unit_dir, max_dist));
        return result;
    }

    result.hit = true;
    result.distance = best_t;
    result.point = add(origin, scale(unit_dir, best_t));

    // Check pocket jaw capture radius against all 6 pockets
    const double capture_r_sq = table.pocket_radius * table.pocket_radius;
    for (int32_t p = 0; p < 6; ++p) {
        const Vec2d delta = sub(result.point, table.pockets[static_cast<size_t>(p)]);
        if (len_sq(delta) <= capture_r_sq) {
            result.pocketed = true;
            result.pocket_index = p;
            result.point = table.pockets[static_cast<size_t>(p)];
            return result;
        }
    }

    // Specular rail reflection
    const double vn = dot(unit_dir, normal);
    result.reflected_dir = normalize(sub(unit_dir, scale(normal, 2.0 * vn)));
    return result;
}

TrajectoryFrame PhysicsSolver::solve(const GameSnapshot& snap, const Params& params) {
    TrajectoryFrame frame{};
    frame.viewport = snap.viewport;

    if (!snap.in_match || !snap.cue.aiming_active || snap.ball_count == 0) {
        return frame;
    }

    // Locate cue ball (id == 0, fallback to index 0)
    int32_t cue_idx = -1;
    for (uint32_t i = 0; i < snap.ball_count; ++i) {
        if (snap.balls[i].valid && snap.balls[i].state == 0 && snap.balls[i].id == 0) {
            cue_idx = static_cast<int32_t>(i);
            break;
        }
    }
    if (cue_idx < 0 && snap.balls[0].valid && snap.balls[0].state == 0) {
        cue_idx = 0;
    }
    if (cue_idx < 0) {
        return frame;
    }

    const BallSnapshot& cue = snap.balls[static_cast<size_t>(cue_idx)];
    frame.active = true;
    frame.segments.reserve(16);
    frame.circles.reserve(4);

    Vec2d cur_origin = cue.pos;
    Vec2d cur_dir = {std::cos(snap.cue.aim_angle_rad), std::sin(snap.cue.aim_angle_rad)};
    cur_dir = normalize(cur_dir);

    double remaining_dist = params.max_ray_length;
    bool hit_object = false;
    BallHit obj_hit{};

    // Trace cue ball path (supports kick shots off cushions before first ball contact)
    for (int bounce = 0; bounce <= params.max_cue_bounces && remaining_dist > 1.0; ++bounce) {
        const RailHit rail = trace_to_rail_or_pocket(
            snap.table, cur_origin, cur_dir, cue.radius, remaining_dist);
        const BallHit ball = sweep_against_balls(
            snap, cue_idx, cur_origin, cur_dir, cue.radius, rail.distance);

        if (ball.hit) {
            frame.segments.push_back({cur_origin, ball.ghost_center, kColCuePrimary, 2.4f});
            frame.circles.push_back({ball.ghost_center, cue.radius, kColGhostRing});
            obj_hit = ball;
            hit_object = true;
            break;
        }

        frame.segments.push_back({cur_origin, rail.point, kColCuePrimary, bounce == 0 ? 2.4f : 1.7f});
        if (!rail.hit || rail.pocketed) {
            break;
        }

        remaining_dist -= rail.distance;
        cur_origin = rail.point;
        cur_dir = rail.reflected_dir;
    }

    if (!hit_object || obj_hit.ball_index < 0) {
        return frame;
    }

    // Elastic sphere-sphere collision decomposition at contact point
    const BallSnapshot& target = snap.balls[static_cast<size_t>(obj_hit.ball_index)];
    frame.target_ball_id = target.id;

    const Vec2d impact_normal = normalize(sub(target.pos, obj_hit.ghost_center));
    const double cos_cut = std::clamp(dot(cur_dir, impact_normal), 0.0, 1.0);

    // 1. Cue ball post-impact tangent + spin follow/draw preview
    Vec2d tangent = sub(cur_dir, scale(impact_normal, dot(cur_dir, impact_normal)));
    const double tangent_len = std::sqrt(len_sq(tangent));
    if (tangent_len > 0.02) {
        tangent = {tangent.x / tangent_len, tangent.y / tangent_len};
        // Blend follow (+spin.y) or draw (-spin.y) along impact normal
        const double spin_bias = std::clamp(snap.cue.spin.y, -1.0, 1.0) * 0.45 * cos_cut;
        const Vec2d cue_post_dir = normalize(add(tangent, scale(impact_normal, spin_bias)));
        const double deflect_len = params.cue_deflection_preview_len * std::max(0.25, 1.0 - cos_cut * 0.65);

        const RailHit cue_rail = trace_to_rail_or_pocket(
            snap.table, obj_hit.ghost_center, cue_post_dir, cue.radius, deflect_len);
        const BallHit cue_second = sweep_against_balls(
            snap, cue_idx, obj_hit.ghost_center, cue_post_dir, cue.radius, cue_rail.distance);
        const Vec2d cue_end = cue_second.hit ? cue_second.ghost_center : cue_rail.point;
        frame.segments.push_back({obj_hit.ghost_center, cue_end, kColCueDeflect, 1.8f});
    }

    // 2. Object ball multi-bounce bank & pocket trajectory
    Vec2d obj_origin = target.pos;
    Vec2d obj_dir = impact_normal;
    double obj_rem = params.max_ray_length * std::max(0.35, cos_cut);

    for (int bounce = 0; bounce <= params.max_object_bounces && obj_rem > 1.0; ++bounce) {
        const RailHit rail = trace_to_rail_or_pocket(
            snap.table, obj_origin, obj_dir, target.radius, obj_rem);
        const BallHit combo = sweep_against_balls(
            snap, obj_hit.ball_index, obj_origin, obj_dir, target.radius, rail.distance);

        if (combo.hit) {
            frame.segments.push_back({obj_origin, combo.ghost_center, kColObjectPath, 2.2f});
            frame.circles.push_back({combo.ghost_center, target.radius, kColObjectPath});
            // Trace secondary combination ball path one segment
            const BallSnapshot& combo_target = snap.balls[static_cast<size_t>(combo.ball_index)];
            const Vec2d combo_dir = normalize(sub(combo_target.pos, combo.ghost_center));
            const RailHit combo_rail = trace_to_rail_or_pocket(
                snap.table, combo_target.pos, combo_dir, combo_target.radius, obj_rem * 0.75);
            const uint32_t combo_col = combo_rail.pocketed ? kColPocketLock : kColObjectPath;
            frame.segments.push_back({combo_target.pos, combo_rail.point, combo_col, 2.0f});
            if (combo_rail.pocketed) {
                frame.pocket_predicted = true;
                frame.target_pocket_index = combo_rail.pocket_index;
                frame.circles.push_back({combo_rail.point, snap.table.pocket_radius * 0.65, kColPocketLock});
            }
            break;
        }

        const uint32_t seg_col = rail.pocketed ? kColPocketLock : kColObjectPath;
        frame.segments.push_back({obj_origin, rail.point, seg_col, bounce == 0 ? 2.6f : 1.9f});

        if (rail.pocketed) {
            frame.pocket_predicted = true;
            frame.target_pocket_index = rail.pocket_index;
            frame.circles.push_back({rail.point, snap.table.pocket_radius * 0.65, kColPocketLock});
            break;
        }
        if (!rail.hit) {
            break;
        }

        obj_rem = (obj_rem - rail.distance) * params.cushion_restitution;
        obj_origin = rail.point;
        obj_dir = rail.reflected_dir;
    }

    return frame;
}

} // namespace telemetry
