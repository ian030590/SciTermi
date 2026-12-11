#include "retained_framebuffer.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glfw/deps/glad/gl.h>

namespace sci {
namespace {
struct FramebufferApi {
#define FRAMEBUFFER_PROC(name) decltype(glad_gl##name) name = reinterpret_cast<decltype(name)>(glfwGetProcAddress("gl" #name))
    FRAMEBUFFER_PROC(GenFramebuffers);
    FRAMEBUFFER_PROC(BindFramebuffer);
    FRAMEBUFFER_PROC(DeleteFramebuffers);
    FRAMEBUFFER_PROC(GenRenderbuffers);
    FRAMEBUFFER_PROC(BindRenderbuffer);
    FRAMEBUFFER_PROC(DeleteRenderbuffers);
    FRAMEBUFFER_PROC(RenderbufferStorage);
    FRAMEBUFFER_PROC(FramebufferRenderbuffer);
    FRAMEBUFFER_PROC(CheckFramebufferStatus);
    FRAMEBUFFER_PROC(BlitFramebuffer);
#undef FRAMEBUFFER_PROC
    bool available() const {
        return GenFramebuffers && BindFramebuffer && DeleteFramebuffers && GenRenderbuffers &&
               BindRenderbuffer && DeleteRenderbuffers && RenderbufferStorage && FramebufferRenderbuffer &&
               CheckFramebufferStatus && BlitFramebuffer;
    }
};
const FramebufferApi &api() {
    static const FramebufferApi functions;
    return functions;
}
} // namespace
RetainedFramebuffer::~RetainedFramebuffer() { reset(); }

bool RetainedFramebuffer::begin(int w, int h) {
    if (w == width && h == height) {
        if (framebuffer)
            api().BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        return framebuffer != 0;
    }
    reset();
    width = w;
    height = h;
    const auto &gl = api();
    if (!gl.available() || w <= 0 || h <= 0)
        return false;
    gl.GenRenderbuffers(1, &color);
    gl.BindRenderbuffer(GL_RENDERBUFFER, color);
    gl.RenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    gl.BindRenderbuffer(GL_RENDERBUFFER, 0);
    gl.GenFramebuffers(1, &framebuffer);
    gl.BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        gl.DeleteFramebuffers(1, &framebuffer);
        gl.DeleteRenderbuffers(1, &color);
        framebuffer = color = 0;
    }
    return false;
}

void RetainedFramebuffer::present() const {
    if (framebuffer) {
        const auto &gl = api();
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    }
}

void RetainedFramebuffer::reset() {
    if (framebuffer)
        api().DeleteFramebuffers(1, &framebuffer);
    if (color)
        api().DeleteRenderbuffers(1, &color);
    framebuffer = color = 0;
    width = height = 0;
}
} // namespace sci
