// loader_arm64/src/overlay_menu.cpp
// C++20 | Android NDK arm64-v8a | Self-contained GLES2 floating overlay menu & touch controller
#include "overlay_menu.hpp"

#include <algorithm>
#include <android/input.h>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace telemetry {

namespace {

constexpr float kPi = 3.14159265358979323846f;

// Dark glassmorphic billiards palette (0xRRGGBBAA)
constexpr uint32_t kColShadow       = 0x04070C88u;
constexpr uint32_t kColPanelBg      = 0x0B1018ECu;
constexpr uint32_t kColHeaderBg     = 0x111926F5u;
constexpr uint32_t kColCardBg       = 0x152030D8u;
constexpr uint32_t kColBorder       = 0x26384EEEu;
constexpr uint32_t kColTextPrimary  = 0xF2F6FCFFu;
constexpr uint32_t kColTextMuted    = 0x8EA4BFFFu;
constexpr uint32_t kColTrackOff     = 0x243347FFu;
constexpr uint32_t kColKnob         = 0xF8FAFCFFu;
constexpr uint32_t kColStatusOk     = 0x10B981FFu;
constexpr uint32_t kColStatusWarn   = 0xF59E0BFFu;
constexpr uint32_t kColBtnDanger    = 0x2C1B24EEu;
constexpr uint32_t kColBtnDangerBdr = 0xE11D48CCu;

// Compact 5x7 uppercase/digit/symbol bitmap font (7 rows, MSB = left pixel bit 4)
struct Glyph5x7 {
    char ch;
    uint8_t rows[7];
};

constexpr Glyph5x7 kFont5x7[] = {
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
    {'3', {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
    {'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
    {'%', {0x19, 0x19, 0x02, 0x04, 0x08, 0x13, 0x13}},
    {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
    {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
};

const uint8_t* lookup_glyph(char raw) noexcept {
    char c = raw;
    if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
    }
    for (const auto& g : kFont5x7) {
        if (g.ch == c) return g.rows;
    }
    return kFont5x7[sizeof(kFont5x7) / sizeof(kFont5x7[0]) - 1].rows;
}

inline void unpack_rgba_f(uint32_t rgba, float& r, float& g, float& b, float& a) noexcept {
    r = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
    g = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
    b = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
    a = static_cast<float>(rgba & 0xFFu) / 255.0f;
}

inline uint32_t with_alpha(uint32_t rgba, uint8_t alpha) noexcept {
    return (rgba & 0xFFFFFF00u) | static_cast<uint32_t>(alpha);
}

} // namespace

uint32_t FloatingMenu::theme_accent_rgba(ColorTheme theme) noexcept {
    switch (theme) {
        case ColorTheme::Emerald: return 0x00E5A0FFu;
        case ColorTheme::Cyan:    return 0x00D4FFFFu;
        case ColorTheme::Gold:    return 0xFFD54FFFu;
        case ColorTheme::Neon:    return 0xFF4081FFu;
    }
    return 0x00E5A0FFu;
}

uint32_t FloatingMenu::theme_secondary_rgba(ColorTheme theme) noexcept {
    switch (theme) {
        case ColorTheme::Emerald: return 0x38BDF8EEu;
        case ColorTheme::Cyan:    return 0x818CF8EEu;
        case ColorTheme::Gold:    return 0xFB923CEEu;
        case ColorTheme::Neon:    return 0xA855F7EEu;
    }
    return 0x38BDF8EEu;
}

uint32_t FloatingMenu::theme_pocket_rgba(ColorTheme theme) noexcept {
    switch (theme) {
        case ColorTheme::Emerald: return 0xFFD740FFu;
        case ColorTheme::Cyan:    return 0x34D399FFu;
        case ColorTheme::Gold:    return 0xFFFFFFFFu;
        case ColorTheme::Neon:    return 0x00E5FFFFu;
    }
    return 0xFFD740FFu;
}

float FloatingMenu::ui_scale_locked() const noexcept {
    if (surf_w_ <= 0 || surf_h_ <= 0) return 1.0f;
    const float short_side = static_cast<float>(std::min(surf_w_, surf_h_));
    return std::clamp(short_side / 1080.0f, 0.65f, 1.55f);
}

void FloatingMenu::ensure_layout_locked(int surf_w, int surf_h) noexcept {
    const bool dims_changed = (surf_w != surf_w_ || surf_h != surf_h_);
    surf_w_ = surf_w;
    surf_h_ = surf_h;
    if (!layout_initialized_) {
        const float s = ui_scale_locked();
        pill_x_ = 36.0f * s;
        pill_y_ = 96.0f * s;
        panel_x_ = (static_cast<float>(surf_w_) - 680.0f * s) * 0.5f;
        panel_y_ = (static_cast<float>(surf_h_) - 560.0f * s) * 0.5f;
        layout_initialized_ = true;
    }
    if (dims_changed) {
        clamp_positions_locked();
    }
}

void FloatingMenu::clamp_positions_locked() noexcept {
    if (surf_w_ <= 0 || surf_h_ <= 0) return;
    const float s = ui_scale_locked();
    const float margin = 12.0f * s;

    const Rect pr = pill_rect_locked();
    pill_x_ = std::clamp(pill_x_, margin, std::max(margin, static_cast<float>(surf_w_) - pr.w - margin));
    pill_y_ = std::clamp(pill_y_, margin, std::max(margin, static_cast<float>(surf_h_) - pr.h - margin));

    const Rect mr = panel_rect_locked();
    panel_x_ = std::clamp(panel_x_, margin, std::max(margin, static_cast<float>(surf_w_) - mr.w - margin));
    panel_y_ = std::clamp(panel_y_, margin, std::max(margin, static_cast<float>(surf_h_) - mr.h - margin));
}

FloatingMenu::Rect FloatingMenu::pill_rect_locked() const noexcept {
    const float s = ui_scale_locked();
    return {pill_x_, pill_y_, 144.0f * s, 56.0f * s};
}

FloatingMenu::Rect FloatingMenu::panel_rect_locked() const noexcept {
    const float s = ui_scale_locked();
    return {panel_x_, panel_y_, 680.0f * s, 560.0f * s};
}

FloatingMenu::Rect FloatingMenu::header_rect_locked() const noexcept {
    const Rect p = panel_rect_locked();
    const float s = ui_scale_locked();
    return {p.x, p.y, p.w, 66.0f * s};
}

FloatingMenu::Rect FloatingMenu::close_btn_rect_locked() const noexcept {
    const Rect h = header_rect_locked();
    const float s = ui_scale_locked();
    const float sz = 42.0f * s;
    return {h.x + h.w - sz - 14.0f * s, h.y + (h.h - sz) * 0.5f, sz, sz};
}

FloatingMenu::Rect FloatingMenu::tab_rect_locked(int idx) const noexcept {
    const Rect p = panel_rect_locked();
    const float s = ui_scale_locked();
    const float pad = 18.0f * s;
    const float gap = 10.0f * s;
    const float tab_w = (p.w - pad * 2.0f - gap * 2.0f) / 3.0f;
    return {p.x + pad + idx * (tab_w + gap), p.y + 78.0f * s, tab_w, 44.0f * s};
}

FloatingMenu::Rect FloatingMenu::row_rect_locked(int row_idx) const noexcept {
    const Rect p = panel_rect_locked();
    const float s = ui_scale_locked();
    const float pad = 18.0f * s;
    const float row_h = 58.0f * s;
    const float gap = 10.0f * s;
    return {p.x + pad, p.y + 138.0f * s + row_idx * (row_h + gap), p.w - pad * 2.0f, row_h};
}

FloatingMenu::Rect FloatingMenu::slider_track_rect_locked(const Rect& row) const noexcept {
    const float s = ui_scale_locked();
    const float track_w = 220.0f * s;
    const float track_h = 34.0f * s;
    return {row.x + row.w - track_w - 84.0f * s, row.y + (row.h - track_h) * 0.5f, track_w, track_h};
}

void FloatingMenu::update_slider_locked(DragTarget target, float px) noexcept {
    int row_idx = 0;
    if (target == DragTarget::SliderBounces) row_idx = 2;
    else if (target == DragTarget::SliderWidth) row_idx = 0;
    else if (target == DragTarget::SliderOpacity) row_idx = 1;
    else return;

    const Rect tr = slider_track_rect_locked(row_rect_locked(row_idx));
    const float t = std::clamp((px - tr.x) / std::max(1.0f, tr.w), 0.0f, 1.0f);

    if (target == DragTarget::SliderBounces) {
        settings_.max_bounces = std::clamp(static_cast<int>(std::lround(t * 4.0f)), 0, 4);
    } else if (target == DragTarget::SliderWidth) {
        settings_.line_width_px = 1.0f + t * 5.0f;
    } else if (target == DragTarget::SliderOpacity) {
        settings_.opacity = 0.25f + t * 0.75f;
    }
}

bool FloatingMenu::on_touch(int action, float x, float y) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!layout_initialized_ || surf_w_ <= 0 || surf_h_ <= 0) {
        return false;
    }

    const int masked = action & AMOTION_EVENT_ACTION_MASK;
    const float s = ui_scale_locked();

    if (masked == AMOTION_EVENT_ACTION_DOWN) {
        drag_target_ = DragTarget::None;
        drag_start_x_ = x;
        drag_start_y_ = y;
        drag_moved_ = false;

        if (!expanded_) {
            if (pill_rect_locked().contains(x, y)) {
                drag_target_ = DragTarget::Pill;
                drag_origin_x_ = pill_x_;
                drag_origin_y_ = pill_y_;
                return true;
            }
            return false;
        }

        const Rect panel = panel_rect_locked();
        if (!panel.contains(x, y)) {
            return false;
        }

        if (close_btn_rect_locked().contains(x, y)) {
            expanded_ = false;
            return true;
        }

        if (header_rect_locked().contains(x, y)) {
            drag_target_ = DragTarget::PanelHeader;
            drag_origin_x_ = panel_x_;
            drag_origin_y_ = panel_y_;
            return true;
        }

        for (int i = 0; i < 3; ++i) {
            if (tab_rect_locked(i).contains(x, y)) {
                active_tab_ = static_cast<Tab>(i);
                return true;
            }
        }

        if (active_tab_ == Tab::Aim) {
            if (row_rect_locked(0).contains(x, y)) {
                settings_.master_enabled = !settings_.master_enabled;
                return true;
            }
            if (row_rect_locked(1).contains(x, y)) {
                settings_.extended_guideline = !settings_.extended_guideline;
                return true;
            }
            if (row_rect_locked(2).contains(x, y)) {
                drag_target_ = DragTarget::SliderBounces;
                update_slider_locked(drag_target_, x);
                return true;
            }
            if (row_rect_locked(3).contains(x, y)) {
                settings_.ghost_ball_ring = !settings_.ghost_ball_ring;
                return true;
            }
            if (row_rect_locked(4).contains(x, y)) {
                settings_.cue_deflection = !settings_.cue_deflection;
                return true;
            }
            if (row_rect_locked(5).contains(x, y)) {
                settings_.pocket_highlight = !settings_.pocket_highlight;
                return true;
            }
        } else if (active_tab_ == Tab::Visual) {
            if (row_rect_locked(0).contains(x, y)) {
                drag_target_ = DragTarget::SliderWidth;
                update_slider_locked(drag_target_, x);
                return true;
            }
            if (row_rect_locked(1).contains(x, y)) {
                drag_target_ = DragTarget::SliderOpacity;
                update_slider_locked(drag_target_, x);
                return true;
            }
            const Rect theme_row = row_rect_locked(2);
            if (theme_row.contains(x, y)) {
                const float btn_area_x = theme_row.x + 190.0f * s;
                const float btn_area_w = theme_row.w - 204.0f * s;
                if (x >= btn_area_x && btn_area_w > 1.0f) {
                    const int idx = std::clamp(
                        static_cast<int>(((x - btn_area_x) / btn_area_w) * 4.0f), 0, 3);
                    settings_.theme = static_cast<ColorTheme>(idx);
                }
                return true;
            }
            if (row_rect_locked(3).contains(x, y)) {
                settings_.preview_demo = !settings_.preview_demo;
                return true;
            }
        } else if (active_tab_ == Tab::System) {
            const Rect btn_row = row_rect_locked(4);
            if (btn_row.contains(x, y)) {
                const float half = (btn_row.w - 12.0f * s) * 0.5f;
                const Rect left_btn{btn_row.x, btn_row.y, half, btn_row.h};
                const Rect right_btn{btn_row.x + half + 12.0f * s, btn_row.y, half, btn_row.h};
                if (left_btn.contains(x, y)) {
                    reload_requested_ = true;
                    std::snprintf(toast_text_, sizeof(toast_text_), "OFFSETS RELOADED");
                    toast_frames_ = 120;
                } else if (right_btn.contains(x, y)) {
                    layout_initialized_ = false;
                    ensure_layout_locked(surf_w_, surf_h_);
                    std::snprintf(toast_text_, sizeof(toast_text_), "LAYOUT RESET");
                    toast_frames_ = 90;
                }
                return true;
            }
            if (row_rect_locked(5).contains(x, y)) {
                expanded_ = false;
                return true;
            }
        }

        // Consume taps anywhere inside the open panel so the game behind does not fire a shot
        return true;
    }

    if (masked == AMOTION_EVENT_ACTION_MOVE) {
        if (drag_target_ == DragTarget::None) {
            return expanded_ && panel_rect_locked().contains(x, y);
        }
        const float dx = x - drag_start_x_;
        const float dy = y - drag_start_y_;
        if (std::fabs(dx) > 12.0f * s || std::fabs(dy) > 12.0f * s) {
            drag_moved_ = true;
        }
        if (drag_target_ == DragTarget::Pill) {
            pill_x_ = drag_origin_x_ + dx;
            pill_y_ = drag_origin_y_ + dy;
            clamp_positions_locked();
        } else if (drag_target_ == DragTarget::PanelHeader) {
            panel_x_ = drag_origin_x_ + dx;
            panel_y_ = drag_origin_y_ + dy;
            clamp_positions_locked();
        } else {
            update_slider_locked(drag_target_, x);
        }
        return true;
    }

    if (masked == AMOTION_EVENT_ACTION_UP || masked == AMOTION_EVENT_ACTION_CANCEL) {
        const DragTarget prev = drag_target_;
        const bool was_moved = drag_moved_;
        drag_target_ = DragTarget::None;
        drag_moved_ = false;

        if (prev == DragTarget::Pill && masked == AMOTION_EVENT_ACTION_UP && !was_moved) {
            expanded_ = true;
            clamp_positions_locked();
            return true;
        }
        if (prev != DragTarget::None) {
            return true;
        }
        return expanded_ && panel_rect_locked().contains(x, y);
    }

    return false;
}

OverlaySettings FloatingMenu::snapshot_settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

bool FloatingMenu::consume_reload_request() {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool out = reload_requested_;
    reload_requested_ = false;
    return out;
}

void FloatingMenu::set_master_enabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    settings_.master_enabled = enabled;
}

void FloatingMenu::reset_layout() {
    std::lock_guard<std::mutex> lock(mutex_);
    layout_initialized_ = false;
}

void FloatingMenu::begin_batch(int surf_w, int surf_h) {
    inv_w_ = 2.0f / static_cast<float>(surf_w);
    inv_h_ = 2.0f / static_cast<float>(surf_h);
    verts_.clear();
    if (verts_.capacity() < 4096) {
        verts_.reserve(4096);
    }
}

void FloatingMenu::push_tri(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgba) {
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    unpack_rgba_f(rgba, r, g, b, a);
    verts_.push_back({x0 * inv_w_ - 1.0f, 1.0f - y0 * inv_h_, r, g, b, a});
    verts_.push_back({x1 * inv_w_ - 1.0f, 1.0f - y1 * inv_h_, r, g, b, a});
    verts_.push_back({x2 * inv_w_ - 1.0f, 1.0f - y2 * inv_h_, r, g, b, a});
}

void FloatingMenu::add_rect(float x, float y, float w, float h, uint32_t rgba) {
    if (w <= 0.0f || h <= 0.0f) return;
    push_tri(x, y, x + w, y, x + w, y + h, rgba);
    push_tri(x, y, x + w, y + h, x, y + h, rgba);
}

void FloatingMenu::add_circle(float cx, float cy, float r, uint32_t rgba, int segments) {
    if (r <= 0.0f || segments < 6) return;
    for (int i = 0; i < segments; ++i) {
        const float a0 = (2.0f * kPi * static_cast<float>(i)) / static_cast<float>(segments);
        const float a1 = (2.0f * kPi * static_cast<float>(i + 1)) / static_cast<float>(segments);
        push_tri(
            cx, cy,
            cx + std::cos(a0) * r, cy + std::sin(a0) * r,
            cx + std::cos(a1) * r, cy + std::sin(a1) * r,
            rgba);
    }
}

void FloatingMenu::add_rounded_rect(float x, float y, float w, float h, float r, uint32_t rgba) {
    if (w <= 0.0f || h <= 0.0f) return;
    r = std::min(r, std::min(w, h) * 0.5f);
    if (r < 1.0f) {
        add_rect(x, y, w, h, rgba);
        return;
    }

    // Center & side rectangles
    add_rect(x + r, y, w - 2.0f * r, h, rgba);
    add_rect(x, y + r, r, h - 2.0f * r, rgba);
    add_rect(x + w - r, y + r, r, h - 2.0f * r, rgba);

    // 4 corner fans
    constexpr int kCornerSteps = 5;
    const float corners[4][3] = {
        {x + r,     y + r,     kPi},            // top-left
        {x + w - r, y + r,     1.5f * kPi},     // top-right
        {x + w - r, y + h - r, 0.0f},           // bottom-right
        {x + r,     y + h - r, 0.5f * kPi},     // bottom-left
    };
    for (const auto& c : corners) {
        for (int i = 0; i < kCornerSteps; ++i) {
            const float a0 = c[2] + (0.5f * kPi * static_cast<float>(i)) / kCornerSteps;
            const float a1 = c[2] + (0.5f * kPi * static_cast<float>(i + 1)) / kCornerSteps;
            push_tri(
                c[0], c[1],
                c[0] + std::cos(a0) * r, c[1] + std::sin(a0) * r,
                c[0] + std::cos(a1) * r, c[1] + std::sin(a1) * r,
                rgba);
        }
    }
}

void FloatingMenu::add_rounded_border(
    float x, float y, float w, float h, float r, float thickness, uint32_t rgba) {
    if (thickness <= 0.0f) return;
    r = std::min(r, std::min(w, h) * 0.5f);
    // Straight edges
    add_rect(x + r, y, w - 2.0f * r, thickness, rgba);
    add_rect(x + r, y + h - thickness, w - 2.0f * r, thickness, rgba);
    add_rect(x, y + r, thickness, h - 2.0f * r, rgba);
    add_rect(x + w - thickness, y + r, thickness, h - 2.0f * r, rgba);

    constexpr int kCornerSteps = 5;
    const float ri = std::max(0.0f, r - thickness);
    const float corners[4][3] = {
        {x + r,     y + r,     kPi},
        {x + w - r, y + r,     1.5f * kPi},
        {x + w - r, y + h - r, 0.0f},
        {x + r,     y + h - r, 0.5f * kPi},
    };
    for (const auto& c : corners) {
        for (int i = 0; i < kCornerSteps; ++i) {
            const float a0 = c[2] + (0.5f * kPi * static_cast<float>(i)) / kCornerSteps;
            const float a1 = c[2] + (0.5f * kPi * static_cast<float>(i + 1)) / kCornerSteps;
            const float ox0 = c[0] + std::cos(a0) * r,  oy0 = c[1] + std::sin(a0) * r;
            const float ox1 = c[0] + std::cos(a1) * r,  oy1 = c[1] + std::sin(a1) * r;
            const float ix0 = c[0] + std::cos(a0) * ri, iy0 = c[1] + std::sin(a0) * ri;
            const float ix1 = c[0] + std::cos(a1) * ri, iy1 = c[1] + std::sin(a1) * ri;
            push_tri(ox0, oy0, ox1, oy1, ix1, iy1, rgba);
            push_tri(ox0, oy0, ix1, iy1, ix0, iy0, rgba);
        }
    }
}

float FloatingMenu::measure_text(const char* text, float px_size) noexcept {
    if (!text || !text[0]) return 0.0f;
    const size_t len = std::strlen(text);
    const float cell = px_size / 7.0f;
    return static_cast<float>(len) * (6.0f * cell) - cell;
}

void FloatingMenu::add_text(float x, float y, float px_size, const char* text, uint32_t rgba) {
    if (!text) return;
    const float cell = px_size / 7.0f;
    float cur_x = x;
    for (const char* p = text; *p; ++p) {
        const uint8_t* rows = lookup_glyph(*p);
        for (int ry = 0; ry < 7; ++ry) {
            const uint8_t bits = rows[ry];
            if (!bits) continue;
            for (int rx = 0; rx < 5; ++rx) {
                if (bits & (1u << (4 - rx))) {
                    add_rect(cur_x + static_cast<float>(rx) * cell,
                             y + static_cast<float>(ry) * cell,
                             cell + 0.35f,
                             cell + 0.35f,
                             rgba);
                }
            }
        }
        cur_x += 6.0f * cell;
    }
}

void FloatingMenu::draw_toggle_row(const Rect& row, float s, const char* label, bool on, uint32_t accent) {
    add_rounded_rect(row.x, row.y, row.w, row.h, 12.0f * s, kColCardBg);
    add_rounded_border(row.x, row.y, row.w, row.h, 12.0f * s, 1.5f * s,
                       on ? with_alpha(accent, 0x66u) : kColBorder);

    const float text_sz = 19.0f * s;
    add_text(row.x + 18.0f * s, row.y + (row.h - text_sz) * 0.5f, text_sz, label, kColTextPrimary);

    const float sw_w = 72.0f * s;
    const float sw_h = 34.0f * s;
    const float sw_x = row.x + row.w - sw_w - 16.0f * s;
    const float sw_y = row.y + (row.h - sw_h) * 0.5f;
    add_rounded_rect(sw_x, sw_y, sw_w, sw_h, sw_h * 0.5f, on ? accent : kColTrackOff);

    const float knob_r = 13.0f * s;
    const float knob_cx = on ? (sw_x + sw_w - knob_r - 4.0f * s) : (sw_x + knob_r + 4.0f * s);
    add_circle(knob_cx, sw_y + sw_h * 0.5f, knob_r, kColKnob, 14);
}

void FloatingMenu::draw_slider_row(
    const Rect& row, float s, const char* label, const char* val_text, float t, uint32_t accent) {
    t = std::clamp(t, 0.0f, 1.0f);
    add_rounded_rect(row.x, row.y, row.w, row.h, 12.0f * s, kColCardBg);
    add_rounded_border(row.x, row.y, row.w, row.h, 12.0f * s, 1.5f * s, kColBorder);

    const float text_sz = 18.5f * s;
    add_text(row.x + 18.0f * s, row.y + (row.h - text_sz) * 0.5f, text_sz, label, kColTextPrimary);

    const Rect tr = slider_track_rect_locked(row);
    const float bar_h = 8.0f * s;
    const float bar_y = tr.y + (tr.h - bar_h) * 0.5f;
    add_rounded_rect(tr.x, bar_y, tr.w, bar_h, bar_h * 0.5f, kColTrackOff);
    const float fill_w = std::max(bar_h, tr.w * t);
    add_rounded_rect(tr.x, bar_y, fill_w, bar_h, bar_h * 0.5f, accent);
    add_circle(tr.x + tr.w * t, bar_y + bar_h * 0.5f, 12.0f * s, kColKnob, 14);

    const float val_sz = 18.0f * s;
    const float vw = measure_text(val_text, val_sz);
    add_text(row.x + row.w - vw - 16.0f * s, row.y + (row.h - val_sz) * 0.5f, val_sz, val_text, accent);
}

void FloatingMenu::draw_theme_row(const Rect& row, float s, ColorTheme active_theme) {
    add_rounded_rect(row.x, row.y, row.w, row.h, 12.0f * s, kColCardBg);
    add_rounded_border(row.x, row.y, row.w, row.h, 12.0f * s, 1.5f * s, kColBorder);

    const float text_sz = 18.5f * s;
    add_text(row.x + 18.0f * s, row.y + (row.h - text_sz) * 0.5f, text_sz, "COLOR THEME", kColTextPrimary);

    const char* names[4] = {"EMER", "CYAN", "GOLD", "NEON"};
    const float start_x = row.x + 190.0f * s;
    const float total_w = row.w - 204.0f * s;
    const float gap = 8.0f * s;
    const float bw = (total_w - 3.0f * gap) / 4.0f;
    const float bh = 36.0f * s;
    const float by = row.y + (row.h - bh) * 0.5f;

    for (int i = 0; i < 4; ++i) {
        const auto th = static_cast<ColorTheme>(i);
        const uint32_t col = theme_accent_rgba(th);
        const bool sel = (th == active_theme);
        const float bx = start_x + static_cast<float>(i) * (bw + gap);
        add_rounded_rect(bx, by, bw, bh, 8.0f * s, sel ? with_alpha(col, 0x3Cu) : 0x0F1722FFu);
        add_rounded_border(bx, by, bw, bh, 8.0f * s, sel ? 2.0f * s : 1.0f * s, sel ? col : kColBorder);
        const float lbl_sz = 15.0f * s;
        const float tw = measure_text(names[i], lbl_sz);
        add_text(bx + (bw - tw) * 0.5f, by + (bh - lbl_sz) * 0.5f, lbl_sz, names[i], sel ? col : kColTextMuted);
    }
}

void FloatingMenu::draw_action_btn(
    const Rect& r, float s, const char* label, uint32_t fill, uint32_t border, uint32_t text_col) {
    add_rounded_rect(r.x, r.y, r.w, r.h, 12.0f * s, fill);
    add_rounded_border(r.x, r.y, r.w, r.h, 12.0f * s, 1.8f * s, border);
    const float sz = 18.0f * s;
    const float tw = measure_text(label, sz);
    add_text(r.x + (r.w - tw) * 0.5f, r.y + (r.h - sz) * 0.5f, sz, label, text_col);
}

void FloatingMenu::draw_info_row(
    const Rect& row, float s, const char* key, const char* val, uint32_t val_col) {
    add_rounded_rect(row.x, row.y, row.w, row.h, 12.0f * s, kColCardBg);
    add_rounded_border(row.x, row.y, row.w, row.h, 12.0f * s, 1.2f * s, kColBorder);
    const float sz = 17.5f * s;
    add_text(row.x + 18.0f * s, row.y + (row.h - sz) * 0.5f, sz, key, kColTextMuted);
    const float vw = measure_text(val, sz);
    add_text(row.x + row.w - vw - 18.0f * s, row.y + (row.h - sz) * 0.5f, sz, val, val_col);
}

void FloatingMenu::render(
    int surf_w,
    int surf_h,
    const RuntimeStatus& status,
    GLuint program,
    GLuint vbo,
    GLint attr_pos,
    GLint attr_col) {
    if (surf_w < 480 || surf_h < 320 || program == 0 || vbo == 0 || attr_pos < 0 || attr_col < 0) {
        return;
    }

    OverlaySettings snap_cfg;
    bool is_expanded = false;
    Tab tab = Tab::Aim;
    float s = 1.0f;
    Rect pill_r{}, panel_r{}, header_r{}, close_r{};
    Rect tabs_r[3]{};
    Rect rows_r[6]{};
    char toast_copy[40] = {};
    bool show_toast = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        ensure_layout_locked(surf_w, surf_h);
        snap_cfg = settings_;
        is_expanded = expanded_;
        tab = active_tab_;
        s = ui_scale_locked();
        pill_r = pill_rect_locked();
        panel_r = panel_rect_locked();
        header_r = header_rect_locked();
        close_r = close_btn_rect_locked();
        for (int i = 0; i < 3; ++i) tabs_r[i] = tab_rect_locked(i);
        for (int i = 0; i < 6; ++i) rows_r[i] = row_rect_locked(i);
        if (toast_frames_ > 0) {
            --toast_frames_;
            std::memcpy(toast_copy, toast_text_, sizeof(toast_copy));
            show_toast = true;
        }
    }

    const uint32_t accent = theme_accent_rgba(snap_cfg.theme);
    const uint32_t led_col = snap_cfg.master_enabled
                                 ? (status.target_attached ? kColStatusOk : accent)
                                 : kColStatusWarn;

    begin_batch(surf_w, surf_h);

    if (!is_expanded) {
        // Sleek floating pill button
        add_rounded_rect(pill_r.x + 3.0f * s, pill_r.y + 5.0f * s, pill_r.w, pill_r.h, pill_r.h * 0.5f, kColShadow);
        add_rounded_rect(pill_r.x, pill_r.y, pill_r.w, pill_r.h, pill_r.h * 0.5f, kColPanelBg);
        add_rounded_border(pill_r.x, pill_r.y, pill_r.w, pill_r.h, pill_r.h * 0.5f, 2.2f * s, accent);
        add_circle(pill_r.x + 28.0f * s, pill_r.y + pill_r.h * 0.5f, 8.5f * s, led_col, 14);
        const float lbl_sz = 20.0f * s;
        add_text(pill_r.x + 48.0f * s, pill_r.y + (pill_r.h - lbl_sz) * 0.5f, lbl_sz, "8BP", kColTextPrimary);
    } else {
        // Drop shadow + main glassmorphic card
        add_rounded_rect(panel_r.x + 8.0f * s, panel_r.y + 10.0f * s, panel_r.w, panel_r.h, 20.0f * s, kColShadow);
        add_rounded_rect(panel_r.x, panel_r.y, panel_r.w, panel_r.h, 20.0f * s, kColPanelBg);

        // Header bar
        add_rounded_rect(header_r.x, header_r.y, header_r.w, header_r.h, 20.0f * s, kColHeaderBg);
        add_rect(header_r.x, header_r.y + header_r.h - 2.0f * s, header_r.w, 2.0f * s, with_alpha(accent, 0xAAu));
        add_rounded_border(panel_r.x, panel_r.y, panel_r.w, panel_r.h, 20.0f * s, 2.0f * s, kColBorder);

        // Header LED + title + live status badge
        add_circle(header_r.x + 26.0f * s, header_r.y + header_r.h * 0.5f, 7.5f * s, led_col, 14);
        const float title_sz = 21.0f * s;
        add_text(header_r.x + 44.0f * s, header_r.y + (header_r.h - title_sz) * 0.5f, title_sz,
                 "8BP TELEMETRY", kColTextPrimary);

        const char* badge_txt = status.target_attached ? "ATTACHED" : "STANDBY";
        const uint32_t badge_col = status.target_attached ? kColStatusOk : kColStatusWarn;
        const float badge_w = 116.0f * s;
        const float badge_h = 30.0f * s;
        const float badge_x = close_r.x - badge_w - 14.0f * s;
        const float badge_y = header_r.y + (header_r.h - badge_h) * 0.5f;
        add_rounded_rect(badge_x, badge_y, badge_w, badge_h, 15.0f * s, with_alpha(badge_col, 0x2Cu));
        add_rounded_border(badge_x, badge_y, badge_w, badge_h, 15.0f * s, 1.4f * s, badge_col);
        const float b_sz = 14.0f * s;
        const float btw = measure_text(badge_txt, b_sz);
        add_text(badge_x + (badge_w - btw) * 0.5f, badge_y + (badge_h - b_sz) * 0.5f, b_sz, badge_txt, badge_col);

        // Minimize button
        add_rounded_rect(close_r.x, close_r.y, close_r.w, close_r.h, 10.0f * s, kColCardBg);
        add_rounded_border(close_r.x, close_r.y, close_r.w, close_r.h, 10.0f * s, 1.5f * s, kColBorder);
        add_rect(close_r.x + 11.0f * s, close_r.y + close_r.h * 0.5f - 1.5f * s,
                 close_r.w - 22.0f * s, 3.0f * s, kColTextPrimary);

        // Segmented tabs
        const char* tab_names[3] = {"AIM", "VISUAL", "SYSTEM"};
        for (int i = 0; i < 3; ++i) {
            const bool active = (static_cast<int>(tab) == i);
            add_rounded_rect(tabs_r[i].x, tabs_r[i].y, tabs_r[i].w, tabs_r[i].h, 10.0f * s,
                             active ? with_alpha(accent, 0x32u) : kColCardBg);
            add_rounded_border(tabs_r[i].x, tabs_r[i].y, tabs_r[i].w, tabs_r[i].h, 10.0f * s,
                               active ? 2.0f * s : 1.2f * s, active ? accent : kColBorder);
            const float t_sz = 17.5f * s;
            const float tw = measure_text(tab_names[i], t_sz);
            add_text(tabs_r[i].x + (tabs_r[i].w - tw) * 0.5f,
                     tabs_r[i].y + (tabs_r[i].h - t_sz) * 0.5f,
                     t_sz, tab_names[i], active ? accent : kColTextMuted);
        }

        // Active tab body
        if (tab == Tab::Aim) {
            char bounce_buf[16];
            std::snprintf(bounce_buf, sizeof(bounce_buf), "%d", snap_cfg.max_bounces);
            draw_toggle_row(rows_r[0], s, "MASTER OVERLAY", snap_cfg.master_enabled, accent);
            draw_toggle_row(rows_r[1], s, "EXTENDED GUIDELINE", snap_cfg.extended_guideline, accent);
            draw_slider_row(rows_r[2], s, "CUSHION BOUNCES", bounce_buf,
                            static_cast<float>(snap_cfg.max_bounces) / 4.0f, accent);
            draw_toggle_row(rows_r[3], s, "GHOST BALL RING", snap_cfg.ghost_ball_ring, accent);
            draw_toggle_row(rows_r[4], s, "CUE DEFLECTION", snap_cfg.cue_deflection, accent);
            draw_toggle_row(rows_r[5], s, "POCKET LOCK RING", snap_cfg.pocket_highlight, accent);
        } else if (tab == Tab::Visual) {
            char width_buf[16];
            char alpha_buf[16];
            std::snprintf(width_buf, sizeof(width_buf), "%.1fPX", snap_cfg.line_width_px);
            std::snprintf(alpha_buf, sizeof(alpha_buf), "%d%%",
                          static_cast<int>(std::lround(snap_cfg.opacity * 100.0f)));
            draw_slider_row(rows_r[0], s, "LINE THICKNESS", width_buf,
                            (snap_cfg.line_width_px - 1.0f) / 5.0f, accent);
            draw_slider_row(rows_r[1], s, "OVERLAY OPACITY", alpha_buf,
                            (snap_cfg.opacity - 0.25f) / 0.75f, accent);
            draw_theme_row(rows_r[2], s, snap_cfg.theme);
            draw_toggle_row(rows_r[3], s, "DEMO PREVIEW LINES", snap_cfg.preview_demo, accent);

            char hint_val[32];
            std::snprintf(hint_val, sizeof(hint_val), "%dX%d %.0f FPS",
                          status.surface_w, status.surface_h, status.fps);
            draw_info_row(rows_r[4], s, "RENDER SURFACE", hint_val, kColTextPrimary);
            draw_info_row(rows_r[5], s, "CONFIG BUILD", status.build_tag,
                          status.config_loaded ? accent : kColStatusWarn);
        } else {
            char hooks_buf[32];
            char surf_buf[32];
            std::snprintf(hooks_buf, sizeof(hooks_buf), "EGL:%zu  INP:%zu",
                          status.egl_hook_count, status.input_hook_count);
            std::snprintf(surf_buf, sizeof(surf_buf), "%dX%d  %.0f FPS",
                          status.surface_w, status.surface_h, status.fps);

            draw_info_row(rows_r[0], s, "RUNTIME ENGINE",
                          status.target_attached ? "ATTACHED" : "WAITING OFFSETS",
                          status.target_attached ? kColStatusOk : kColStatusWarn);
            draw_info_row(rows_r[1], s, "ACTIVE HOOKS", hooks_buf, accent);
            draw_info_row(rows_r[2], s, "SURFACE / FPS", surf_buf, kColTextPrimary);
            draw_info_row(rows_r[3], s, "OFFSET PROFILE", status.build_tag,
                          status.config_loaded ? kColTextPrimary : kColStatusWarn);

            const float half = (rows_r[4].w - 12.0f * s) * 0.5f;
            const Rect reload_btn{rows_r[4].x, rows_r[4].y, half, rows_r[4].h};
            const Rect reset_btn{rows_r[4].x + half + 12.0f * s, rows_r[4].y, half, rows_r[4].h};
            draw_action_btn(reload_btn, s, "RELOAD OFFSETS", with_alpha(accent, 0x2Eu), accent, accent);
            draw_action_btn(reset_btn, s, "RESET LAYOUT", kColCardBg, kColBorder, kColTextPrimary);
            draw_action_btn(rows_r[5], s, "MINIMIZE TO PILL", kColBtnDanger, kColBtnDangerBdr, kColTextPrimary);
        }

        if (show_toast) {
            const float tw = measure_text(toast_copy, 16.0f * s) + 34.0f * s;
            const float th = 34.0f * s;
            const float tx = panel_r.x + (panel_r.w - tw) * 0.5f;
            const float ty = panel_r.y + panel_r.h - th - 10.0f * s;
            add_rounded_rect(tx, ty, tw, th, 17.0f * s, 0x09131BF5u);
            add_rounded_border(tx, ty, tw, th, 17.0f * s, 1.5f * s, accent);
            add_text(tx + 17.0f * s, ty + (th - 16.0f * s) * 0.5f, 16.0f * s, toast_copy, accent);
        }
    }

    if (verts_.empty()) {
        return;
    }

    glUseProgram(program);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(
        GL_ARRAY_BUFFER,
        static_cast<GLsizeiptr>(verts_.size() * sizeof(UiVertex)),
        verts_.data(),
        GL_STREAM_DRAW);

    glEnableVertexAttribArray(static_cast<GLuint>(attr_pos));
    glEnableVertexAttribArray(static_cast<GLuint>(attr_col));

    glVertexAttribPointer(
        static_cast<GLuint>(attr_pos),
        2,
        GL_FLOAT,
        GL_FALSE,
        static_cast<GLsizei>(sizeof(UiVertex)),
        reinterpret_cast<const void*>(offsetof(UiVertex, x)));

    glVertexAttribPointer(
        static_cast<GLuint>(attr_col),
        4,
        GL_FLOAT,
        GL_FALSE,
        static_cast<GLsizei>(sizeof(UiVertex)),
        reinterpret_cast<const void*>(offsetof(UiVertex, r)));

    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts_.size()));

    glDisableVertexAttribArray(static_cast<GLuint>(attr_pos));
    glDisableVertexAttribArray(static_cast<GLuint>(attr_col));
}

} // namespace telemetry
