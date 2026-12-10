// loader_arm64/src/gl_overlay.cpp
// C++20 | Android NDK arm64-v8a | GLES2 trajectory & floating menu overlay renderer (<0.30ms/frame)
#include "gl_overlay.hpp"

#include <algorithm>
#include <android/log.h>
#include <cmath>
#include <cstddef>

namespace telemetry {

namespace {

constexpr const char* kLogTag = "pool_telemetry";

constexpr const char* kVertSrc = R"(
attribute vec2 aPos;
attribute vec4 aColor;
varying vec4 vColor;
void main() {
    gl_Position = vec4(aPos, 0.0, 1.0);
    vColor = aColor;
}
)";

constexpr const char* kFragSrc = R"(
precision mediump float;
varying vec4 vColor;
void main() {
    gl_FragColor = vColor;
}
)";

GLuint compile_shader(GLenum type, const char* src) {
    GLuint shader = glCreateShader(type);
    if (!shader) return 0;
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log_buf[256] = {};
        glGetShaderInfoLog(shader, sizeof(log_buf), nullptr, log_buf);
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "GLES2 shader compile error: %s", log_buf);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

struct GlStateGuard {
    GLint prev_program = 0;
    GLint prev_vbo = 0;
    GLint prev_viewport[4] = {};
    GLint prev_blend_src_rgb = 0;
    GLint prev_blend_dst_rgb = 0;
    GLint prev_blend_src_a = 0;
    GLint prev_blend_dst_a = 0;
    GLfloat prev_line_width = 1.0f;
    GLboolean blend_enabled = GL_FALSE;
    GLboolean depth_enabled = GL_FALSE;
    GLboolean scissor_enabled = GL_FALSE;
    GLboolean cull_enabled = GL_FALSE;

    GlStateGuard() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &prev_program);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_vbo);
        glGetIntegerv(GL_VIEWPORT, prev_viewport);
        glGetIntegerv(GL_BLEND_SRC_RGB, &prev_blend_src_rgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &prev_blend_dst_rgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &prev_blend_src_a);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &prev_blend_dst_a);
        glGetFloatv(GL_LINE_WIDTH, &prev_line_width);
        blend_enabled = glIsEnabled(GL_BLEND);
        depth_enabled = glIsEnabled(GL_DEPTH_TEST);
        scissor_enabled = glIsEnabled(GL_SCISSOR_TEST);
        cull_enabled = glIsEnabled(GL_CULL_FACE);
    }

    ~GlStateGuard() {
        glUseProgram(static_cast<GLuint>(prev_program));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prev_vbo));
        glViewport(prev_viewport[0], prev_viewport[1], prev_viewport[2], prev_viewport[3]);
        glBlendFuncSeparate(
            static_cast<GLenum>(prev_blend_src_rgb),
            static_cast<GLenum>(prev_blend_dst_rgb),
            static_cast<GLenum>(prev_blend_src_a),
            static_cast<GLenum>(prev_blend_dst_a));
        glLineWidth(prev_line_width);
        if (blend_enabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        if (depth_enabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (scissor_enabled) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        if (cull_enabled) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    }
};

uint32_t remap_segment_color(uint32_t raw_rgba, ColorTheme theme) noexcept {
    // Preserve crisp white cue ray; theme-map emerald/cyan/gold semantic colors
    if (raw_rgba == 0x69F0AEEEu) return FloatingMenu::theme_accent_rgba(theme);
    if (raw_rgba == 0x4FC3F7CCu) return FloatingMenu::theme_secondary_rgba(theme);
    if (raw_rgba == 0xFFD740FFu) return FloatingMenu::theme_pocket_rgba(theme);
    return raw_rgba;
}

} // namespace

GlOverlayRenderer::~GlOverlayRenderer() {
    shutdown();
}

void GlOverlayRenderer::shutdown() {
    if (vbo_ != 0) {
        glDeleteBuffers(1, &vbo_);
        vbo_ = 0;
    }
    if (program_ != 0) {
        glDeleteProgram(program_);
        program_ = 0;
    }
    bound_ctx_ = EGL_NO_CONTEXT;
}

bool GlOverlayRenderer::ensure_initialized(EGLContext ctx) {
    if (ctx == EGL_NO_CONTEXT) {
        return false;
    }
    if (program_ != 0 && bound_ctx_ == ctx) {
        return true;
    }

    if (bound_ctx_ != EGL_NO_CONTEXT && bound_ctx_ != ctx) {
        program_ = 0;
        vbo_ = 0;
    }

    GLuint vs = compile_shader(GL_VERTEX_SHADER, kVertSrc);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, kFragSrc);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return false;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        glDeleteProgram(prog);
        return false;
    }

    program_ = prog;
    attr_pos_ = glGetAttribLocation(program_, "aPos");
    attr_col_ = glGetAttribLocation(program_, "aColor");
    glGenBuffers(1, &vbo_);
    bound_ctx_ = ctx;
    vertex_scratch_.reserve(512);
    return true;
}

void GlOverlayRenderer::world_to_ndc(
    const ViewportMapping& vp,
    Vec2d world,
    float& out_x,
    float& out_y) noexcept {
    const float y_sign = vp.invert_y ? -1.0f : 1.0f;
    out_x = vp.ndc_center_x + static_cast<float>(world.x) * vp.ndc_scale_x;
    out_y = vp.ndc_center_y + static_cast<float>(world.y) * vp.ndc_scale_y * y_sign;
}

void GlOverlayRenderer::unpack_rgba(
    uint32_t rgba, float opacity_mul, float& r, float& g, float& b, float& a) noexcept {
    r = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
    g = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
    b = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
    a = std::clamp((static_cast<float>(rgba & 0xFFu) / 255.0f) * opacity_mul, 0.0f, 1.0f);
}

TrajectoryFrame GlOverlayRenderer::build_demo_frame(const OverlaySettings& settings) {
    TrajectoryFrame demo{};
    demo.active = true;
    demo.viewport = ViewportMapping{};

    const uint32_t col_accent = FloatingMenu::theme_accent_rgba(settings.theme);
    const uint32_t col_sec = FloatingMenu::theme_secondary_rgba(settings.theme);
    const uint32_t col_pocket = FloatingMenu::theme_pocket_rgba(settings.theme);
    const uint32_t col_rail = (col_accent & 0xFFFFFF00u) | 0x44u;

    // Subtle table rail bounds preview
    demo.segments.push_back({{-127.0, -63.5}, {127.0, -63.5}, col_rail, 1.5f});
    demo.segments.push_back({{127.0, -63.5}, {127.0, 63.5}, col_rail, 1.5f});
    demo.segments.push_back({{127.0, 63.5}, {-127.0, 63.5}, col_rail, 1.5f});
    demo.segments.push_back({{-127.0, 63.5}, {-127.0, -63.5}, col_rail, 1.5f});

    if (settings.extended_guideline) {
        demo.segments.push_back({{-58.0, -8.0}, {32.0, 22.0}, 0xF5F7FAEEu, settings.line_width_px});
        demo.segments.push_back({{32.0, 22.0}, {118.0, 56.0}, col_accent, settings.line_width_px});
        if (settings.max_bounces >= 1) {
            demo.segments.push_back({{32.0, 22.0}, {76.0, -58.0}, col_sec, settings.line_width_px});
        }
        if (settings.max_bounces >= 2) {
            demo.segments.push_back({{76.0, -58.0}, {118.0, 6.0}, col_sec, settings.line_width_px});
        }
    }

    if (settings.ghost_ball_ring) {
        demo.circles.push_back({{32.0, 22.0}, 3.800475, 0xFFFFFFDDu});
    }
    if (settings.pocket_highlight) {
        demo.circles.push_back({{122.0, 58.0}, 8.0, col_pocket});
    }
    return demo;
}

void GlOverlayRenderer::render(
    EGLDisplay dpy,
    EGLSurface surface,
    const TrajectoryFrame& frame,
    const OverlaySettings& settings,
    FloatingMenu* menu,
    const RuntimeStatus& status) {
    EGLint surf_w = 0;
    EGLint surf_h = 0;
    eglQuerySurface(dpy, surface, EGL_WIDTH, &surf_w);
    eglQuerySurface(dpy, surface, EGL_HEIGHT, &surf_h);
    if (surf_w < 480 || surf_h < 320) {
        return;
    }

    const bool draw_live = settings.master_enabled && frame.active &&
                           (!frame.segments.empty() || !frame.circles.empty());
    const bool draw_demo = settings.master_enabled && !frame.active && settings.preview_demo;
    const bool draw_menu = (menu != nullptr);
    if (!draw_live && !draw_demo && !draw_menu) {
        return;
    }

    EGLContext ctx = eglGetCurrentContext();
    if (!ensure_initialized(ctx)) {
        return;
    }

    TrajectoryFrame demo_frame;
    const TrajectoryFrame* active_frame = nullptr;
    if (draw_live) {
        active_frame = &frame;
    } else if (draw_demo) {
        demo_frame = build_demo_frame(settings);
        active_frame = &demo_frame;
    }

    vertex_scratch_.clear();
    if (active_frame) {
        if (settings.extended_guideline) {
            for (const auto& seg : active_frame->segments) {
                float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
                float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
                world_to_ndc(active_frame->viewport, seg.a, ax, ay);
                world_to_ndc(active_frame->viewport, seg.b, bx, by);
                const uint32_t mapped = remap_segment_color(seg.color_rgba, settings.theme);
                unpack_rgba(mapped, settings.opacity, r, g, b, a);
                vertex_scratch_.push_back({ax, ay, r, g, b, a});
                vertex_scratch_.push_back({bx, by, r, g, b, a});
            }
        }

        constexpr int kCircleSteps = 28;
        constexpr double kTwoPi = 6.28318530717958647692;
        for (const auto& c : active_frame->circles) {
            const bool is_pocket_ring = (c.radius > 5.0);
            if (is_pocket_ring && !settings.pocket_highlight) continue;
            if (!is_pocket_ring && !settings.ghost_ball_ring) continue;

            float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
            const uint32_t mapped = remap_segment_color(c.color_rgba, settings.theme);
            unpack_rgba(mapped, settings.opacity, r, g, b, a);
            for (int i = 0; i < kCircleSteps; ++i) {
                const double th0 = (kTwoPi * i) / kCircleSteps;
                const double th1 = (kTwoPi * (i + 1)) / kCircleSteps;
                Vec2d p0{c.center.x + std::cos(th0) * c.radius, c.center.y + std::sin(th0) * c.radius};
                Vec2d p1{c.center.x + std::cos(th1) * c.radius, c.center.y + std::sin(th1) * c.radius};
                float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
                world_to_ndc(active_frame->viewport, p0, x0, y0);
                world_to_ndc(active_frame->viewport, p1, x1, y1);
                vertex_scratch_.push_back({x0, y0, r, g, b, a});
                vertex_scratch_.push_back({x1, y1, r, g, b, a});
            }
        }
    }

    GlStateGuard guard;
    glViewport(0, 0, surf_w, surf_h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    if (!vertex_scratch_.empty()) {
        glLineWidth(std::clamp(settings.line_width_px, 1.0f, 6.0f));
        glUseProgram(program_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glBufferData(
            GL_ARRAY_BUFFER,
            static_cast<GLsizeiptr>(vertex_scratch_.size() * sizeof(Vertex)),
            vertex_scratch_.data(),
            GL_STREAM_DRAW);

        glEnableVertexAttribArray(static_cast<GLuint>(attr_pos_));
        glEnableVertexAttribArray(static_cast<GLuint>(attr_col_));

        glVertexAttribPointer(
            static_cast<GLuint>(attr_pos_),
            2,
            GL_FLOAT,
            GL_FALSE,
            static_cast<GLsizei>(sizeof(Vertex)),
            reinterpret_cast<const void*>(offsetof(Vertex, x)));

        glVertexAttribPointer(
            static_cast<GLuint>(attr_col_),
            4,
            GL_FLOAT,
            GL_FALSE,
            static_cast<GLsizei>(sizeof(Vertex)),
            reinterpret_cast<const void*>(offsetof(Vertex, r)));

        glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(vertex_scratch_.size()));

        glDisableVertexAttribArray(static_cast<GLuint>(attr_pos_));
        glDisableVertexAttribArray(static_cast<GLuint>(attr_col_));
    }

    if (draw_menu) {
        menu->render(surf_w, surf_h, status, program_, vbo_, attr_pos_, attr_col_);
    }
}

} // namespace telemetry
