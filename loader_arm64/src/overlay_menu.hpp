// loader_arm64/src/overlay_menu.hpp
// C++20 | Android NDK arm64-v8a | Self-contained GLES2 floating overlay menu & touch controller
#pragma once

#include <GLES2/gl2.h>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace telemetry {

enum class ColorTheme : uint8_t {
    Emerald = 0,
    Cyan = 1,
    Gold = 2,
    Neon = 3,
};

struct OverlaySettings {
    bool master_enabled = true;
    bool extended_guideline = true;
    int max_bounces = 2;          // 0..4
    bool ghost_ball_ring = true;
    bool cue_deflection = true;
    bool pocket_highlight = true;
    float line_width_px = 3.0f;   // 1.0..6.0
    float opacity = 0.92f;        // 0.25..1.0
    ColorTheme theme = ColorTheme::Emerald;
    bool preview_demo = false;
};

struct RuntimeStatus {
    bool target_attached = false;
    bool config_loaded = false;
    size_t egl_hook_count = 0;
    size_t input_hook_count = 0;
    int surface_w = 0;
    int surface_h = 0;
    float fps = 0.0f;
    char build_tag[48] = "unconfigured";
};

class FloatingMenu {
public:
    FloatingMenu() = default;
    ~FloatingMenu() = default;

    FloatingMenu(const FloatingMenu&) = delete;
    FloatingMenu& operator=(const FloatingMenu&) = delete;

    // Called from input hook thread. Returns true if the touch belongs to the pill or panel.
    bool on_touch(int action, float x, float y);

    // Called on the EGL/GLES2 render thread inside GlOverlayRenderer::render (shares active shader/VBO).
    void render(
        int surf_w,
        int surf_h,
        const RuntimeStatus& status,
        GLuint program,
        GLuint vbo,
        GLint attr_pos,
        GLint attr_col);

    [[nodiscard]] OverlaySettings snapshot_settings() const;
    [[nodiscard]] bool consume_reload_request();

    void set_master_enabled(bool enabled);
    void reset_layout();

    static uint32_t theme_accent_rgba(ColorTheme theme) noexcept;
    static uint32_t theme_secondary_rgba(ColorTheme theme) noexcept;
    static uint32_t theme_pocket_rgba(ColorTheme theme) noexcept;

private:
    struct UiVertex {
        float x;
        float y;
        float r;
        float g;
        float b;
        float a;
    };

    struct Rect {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;

        [[nodiscard]] bool contains(float px, float py) const noexcept {
            return px >= x && px <= (x + w) && py >= y && py <= (y + h);
        }
    };

    enum class Tab : uint8_t {
        Aim = 0,
        Visual = 1,
        System = 2,
    };

    enum class DragTarget : uint8_t {
        None = 0,
        Pill = 1,
        PanelHeader = 2,
        SliderBounces = 3,
        SliderWidth = 4,
        SliderOpacity = 5,
    };

    void ensure_layout_locked(int surf_w, int surf_h) noexcept;
    void clamp_positions_locked() noexcept;
    float ui_scale_locked() const noexcept;

    Rect pill_rect_locked() const noexcept;
    Rect panel_rect_locked() const noexcept;
    Rect header_rect_locked() const noexcept;
    Rect close_btn_rect_locked() const noexcept;
    Rect tab_rect_locked(int idx) const noexcept;
    Rect row_rect_locked(int row_idx) const noexcept;
    Rect slider_track_rect_locked(const Rect& row) const noexcept;
    void update_slider_locked(DragTarget target, float px) noexcept;

    // Geometry batching helpers (pixel space -> NDC triangles)
    void begin_batch(int surf_w, int surf_h);
    void push_tri(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgba);
    void add_rect(float x, float y, float w, float h, uint32_t rgba);
    void add_rounded_rect(float x, float y, float w, float h, float r, uint32_t rgba);
    void add_rounded_border(float x, float y, float w, float h, float r, float thickness, uint32_t rgba);
    void add_circle(float cx, float cy, float r, uint32_t rgba, int segments = 16);
    void add_text(float x, float y, float px_size, const char* text, uint32_t rgba);
    static float measure_text(const char* text, float px_size) noexcept;

    void draw_toggle_row(const Rect& row, float s, const char* label, bool on, uint32_t accent);
    void draw_slider_row(const Rect& row, float s, const char* label, const char* val_text, float t, uint32_t accent);
    void draw_theme_row(const Rect& row, float s, ColorTheme active_theme);
    void draw_action_btn(const Rect& r, float s, const char* label, uint32_t fill, uint32_t border, uint32_t text_col);
    void draw_info_row(const Rect& row, float s, const char* key, const char* val, uint32_t val_col);

    mutable std::mutex mutex_;
    OverlaySettings settings_{};
    bool expanded_ = false;
    bool layout_initialized_ = false;
    bool reload_requested_ = false;
    Tab active_tab_ = Tab::Aim;

    int surf_w_ = 0;
    int surf_h_ = 0;
    float pill_x_ = 48.0f;
    float pill_y_ = 90.0f;
    float panel_x_ = 120.0f;
    float panel_y_ = 72.0f;

    DragTarget drag_target_ = DragTarget::None;
    float drag_start_x_ = 0.0f;
    float drag_start_y_ = 0.0f;
    float drag_origin_x_ = 0.0f;
    float drag_origin_y_ = 0.0f;
    bool drag_moved_ = false;

    int toast_frames_ = 0;
    char toast_text_[40] = {};

    // Render-thread-only scratch buffer
    float inv_w_ = 1.0f;
    float inv_h_ = 1.0f;
    std::vector<UiVertex> verts_;
};

} // namespace telemetry
