#include "ui/dashboard.h"
#include <GLFW/glfw3.h>
#ifdef __APPLE__
#include <CoreGraphics/CoreGraphics.h>
#endif
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <fstream>

namespace sci {
struct Input {
    bool dirty = true;
    int mods = 0;
    ImVec2 toPoints{1, 1};
    std::vector<KeyEvent> keys;
    static Input &of(GLFWwindow *w) { return *static_cast<Input *>(glfwGetWindowUserPointer(w)); }
};
static int selftest(Assets &assets) {
    ImGui::CreateContext();
    Fonts fonts;
    fonts.load(assets, 1);
    ImGui::DestroyContext();
    Audio::verify(assets.root);
    std::cout << assets.themes.size() << " themes, " << assets.layouts.size()
              << " layouts, four fonts, WAV effects, boot log and " << assets.globe.size()
              << " globe points loaded\n"
              << std::flush;
    Launch launch;
#ifdef _WIN32
    launch.shell = "cmd.exe";
    launch.args = {"/d", "/c", "echo", "ok"};
#else
    launch.shell = "/bin/sh";
    launch.args = {"-c", "echo ok"};
#endif
    std::mutex mutex;
    std::condition_variable wake;
    bool received = false;
    Screen screen;
    auto pty = Pty::open(
        launch,
        [&](auto bytes) {
            std::lock_guard guard(mutex);
            screen.feed(bytes);
            for (int i = 0; i < screen.rows(); ++i)
                if (screen.text(i, 0, screen.cols()).find("ok") != std::string::npos)
                    received = true;
            wake.notify_one();
        },
        [] {});
    std::unique_lock lock(mutex);
    if (!wake.wait_for(lock, std::chrono::seconds(5), [&] { return received; }))
        throw std::runtime_error("PTY selftest timed out waiting for echo");
    std::cout << "PTY echo reached screen model\n";
    return 0;
}
} // namespace sci
int main(int argc, char **argv) try {
    sci::Assets assets(sci::Assets::locate());
    if (argc == 2 && std::string_view(argv[1]) == "--selftest")
        return sci::selftest(assets);
#ifdef __APPLE__
    glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);
    uint32_t displays = 0;
    if (CGGetActiveDisplayList(0, nullptr, &displays) != kCGErrorSuccess || !displays)
        throw std::runtime_error("No active display available to Cocoa");
#endif
    glfwSetErrorCallback(
        [](int code, const char *msg) { std::cerr << "GLFW " << code << ": " << msg << '\n'; });
    if (!glfwInit())
        throw std::runtime_error("Cannot initialize the display");
    struct Glfw {
        ~Glfw() { glfwTerminate(); }
    } glfw;
    auto settings = sci::Settings::load();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    auto monitor = glfwGetPrimaryMonitor();
    auto mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
    GLFWwindow *window = glfwCreateWindow(settings.fullscreen && mode ? mode->width : 1280,
                                          settings.fullscreen && mode ? mode->height : 800, "SciTermi",
                                          settings.fullscreen ? monitor : nullptr, nullptr);
    if (!window)
        throw std::runtime_error("Cannot create an OpenGL window");
    glfwSetWindowSizeLimits(window, 800, 560, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigMacOSXBehaviors = false;
    float sx, sy;
    glfwGetWindowContentScale(window, &sx, &sy);
    int ww, wh, fw, fh;
    glfwGetWindowSize(window, &ww, &wh);
    glfwGetFramebufferSize(window, &fw, &fh);
    sci::Fonts fonts;
    fonts.load(assets, std::max({1.f, sx, sy, float(fw) / std::max(1, ww)}));
    sci::Input input;
    glfwSetWindowUserPointer(window, &input);
    glfwSetKeyCallback(window, [](GLFWwindow *w, int key, int, int action, int mods) {
        auto &input = sci::Input::of(w);
        input.dirty = true;
        input.mods = mods;
        if (action != GLFW_RELEASE)
            input.keys.push_back({key, mods, 0});
    });
    glfwSetCharCallback(window, [](GLFWwindow *w, unsigned c) {
        auto &input = sci::Input::of(w);
        input.dirty = true;
        input.keys.push_back({0, input.mods, c});
    });
    glfwSetScrollCallback(window, [](GLFWwindow *w, double, double) { sci::Input::of(w).dirty = true; });
    glfwSetMouseButtonCallback(window,
                               [](GLFWwindow *w, int, int, int) { sci::Input::of(w).dirty = true; });
    glfwSetWindowRefreshCallback(window, [](GLFWwindow *w) { sci::Input::of(w).dirty = true; });
    if (!ImGui_ImplGlfw_InitForOpenGL(window, true) || !ImGui_ImplOpenGL3_Init("#version 330 core"))
        throw std::runtime_error("Renderer initialization failed");
    glfwSetCursorPosCallback(window, [](GLFWwindow *w, double x, double y) {
        auto &input = sci::Input::of(w);
        input.dirty = true;
        ImGui_ImplGlfw_CursorPosCallback(w, x * input.toPoints.x, y * input.toPoints.y);
    });
    {
        sci::Dashboard app(window, assets, settings, fonts);
        double previous = -1;
        while (!glfwWindowShouldClose(window)) {
            double now = glfwGetTime();
            if (glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {
                glfwWaitEventsTimeout(.5);
                continue;
            }
            double period =
                1. / (input.dirty || app.animating() || app.changed.load() ? app.fps() : app.idleFps());
            if (now - previous < period) {
                glfwWaitEventsTimeout(period - (now - previous));
                // Input callbacks feed ImGui's queue before the next frame.
                continue;
            }
            app.changed = false;
            previous = now;
            glfwPollEvents();
            input.dirty = false;
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            glfwGetWindowContentScale(window, &sx, &sy);
            if (sx > 0 && sy > 0 && io.DisplayFramebufferScale.x > 0 && io.DisplayFramebufferScale.y > 0) {
                // GLFW window units are points on Retina and pixels on scaled Windows displays.
                input.toPoints = {io.DisplayFramebufferScale.x / sx, io.DisplayFramebufferScale.y / sy};
                io.DisplaySize.x *= input.toPoints.x;
                io.DisplaySize.y *= input.toPoints.y;
                io.DisplayFramebufferScale = {sx, sy};
                if ((input.toPoints.x != 1 || input.toPoints.y != 1) &&
                    glfwGetWindowAttrib(window, GLFW_FOCUSED)) {
                    double x, y;
                    glfwGetCursorPos(window, &x, &y);
                    io.AddMousePosEvent(float(x) * input.toPoints.x, float(y) * input.toPoints.y);
                }
            }
            ImGui::NewFrame();
            app.frame(input.keys);
            input.keys.clear();
            ImGui::Render();
            glfwGetFramebufferSize(window, &fw, &fh);
            glViewport(0, 0, fw, fh);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            glfwSwapBuffers(window);
        }
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    return 0;
} catch (const std::exception &e) {
    std::cerr << "SciTermi: " << e.what() << '\n';
    return 1;
}
