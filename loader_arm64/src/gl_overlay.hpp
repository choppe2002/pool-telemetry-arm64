// loader_arm64/src/gl_overlay.hpp
// C++20 | Android NDK arm64-v8a | Zero-dependency GLES2 state-preserving trajectory & floating UI renderer
#pragma once

#include "overlay_menu.hpp"
#include "physics_sim.hpp"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <vector>

namespace telemetry {

class GlOverlayRenderer {
public:
    GlOverlayRenderer() = default;
    ~GlOverlayRenderer();

    GlOverlayRenderer(const GlOverlayRenderer&) = delete;
    GlOverlayRenderer& operator=(const GlOverlayRenderer&) = delete;

    // Must be called on the active EGL/GLES2 render thread inside hooked eglSwapBuffers.
    void render(
        EGLDisplay dpy,
        EGLSurface surface,
        const TrajectoryFrame& frame,
        const OverlaySettings& settings,
        FloatingMenu* menu,
        const RuntimeStatus& status);

    void shutdown();

private:
    struct Vertex {
        float x;
        float y;
        float r;
        float g;
        float b;
        float a;
    };

    bool ensure_initialized(EGLContext ctx);
    static void world_to_ndc(
        const ViewportMapping& vp,
        Vec2d world,
        float& out_x,
        float& out_y) noexcept;
    static void unpack_rgba(uint32_t rgba, float opacity_mul, float& r, float& g, float& b, float& a) noexcept;
    static TrajectoryFrame build_demo_frame(const OverlaySettings& settings);

    EGLContext bound_ctx_ = EGL_NO_CONTEXT;
    GLuint program_ = 0;
    GLuint vbo_ = 0;
    GLint attr_pos_ = -1;
    GLint attr_col_ = -1;
    std::vector<Vertex> vertex_scratch_;
};

} // namespace telemetry
