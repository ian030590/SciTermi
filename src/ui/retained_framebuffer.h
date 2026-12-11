#pragma once

namespace sci {
class RetainedFramebuffer {
  public:
    RetainedFramebuffer() = default;
    RetainedFramebuffer(const RetainedFramebuffer &) = delete;
    RetainedFramebuffer &operator=(const RetainedFramebuffer &) = delete;
    ~RetainedFramebuffer();
    bool active() const { return framebuffer != 0; }
    // Bind the render target. Only a previous frame of the same size can be updated in place.
    bool begin(int width, int height);
    void present() const;
    void reset();

  private:
    unsigned framebuffer = 0, color = 0;
    int width = 0, height = 0;
};
} // namespace sci
