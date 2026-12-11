#include "ui/dashboard.h"
#include "ui/retained_framebuffer.h"
#include <GLFW/glfw3.h>
#ifdef __APPLE__
#include <CoreGraphics/CoreGraphics.h>
extern "C" bool sciWindowOccluded(GLFWwindow *window);
extern "C" bool sciWindowComposing(GLFWwindow *window);
#elif defined(_WIN32)
#include "app/handoff_win.h"
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstring>
#endif
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <utility>
#include <fstream>

namespace sci {
struct Input {
    bool dirty = true, focused = false, iconified = false;
    std::optional<SoundTime> focusedSince;
    const char *benchState = nullptr;
    void recordWindow(GLFWwindow *w) const {
        if (benchState) {
            int width, height;
            glfwGetFramebufferSize(w, &width, &height);
            std::ofstream(benchState) << focused << ' ' << iconified << ' ' << width << ' ' << height << '\n';
        }
    }
    int textMods = 0;
    ImVec2 toPoints{1, 1};
    std::vector<KeyEvent> keys;
    static Input &of(GLFWwindow *w) { return *static_cast<Input *>(glfwGetWindowUserPointer(w)); }
};
static int selftest(Assets &assets) {
    ImGui::CreateContext();
    Fonts fonts;
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    fonts.load(assets, 1);
    std::cout << "CJK locale: " << fonts.fontLocale << '\n';
    for (const auto &face : fonts.fallback)
        std::cout << "CJK fallback: " << face.faceName << " at " << pathText(face.path)
                  << " (face " << face.index << ")\n";
    if (fonts.fallback.empty() || !fonts.mono->IsGlyphInFont(U'中'))
        std::cout << "No system Chinese font found; missing glyphs use a visible replacement.\n";
    for (auto font : {fonts.ui, fonts.light, fonts.mono, fonts.code}) {
        auto baked = font->GetFontBaked(font->LegacySize);
        for (char32_t ch : std::u32string_view(U"中あ한\u0378")) {
            auto glyph = font->IsGlyphInFont(ch) ? baked->FindGlyphNoFallback(ch) : baked->FindGlyph(ch);
            if (!glyph || !glyph->Visible)
                throw std::runtime_error("CJK glyph or replacement failed to rasterize");
        }
    }
    ImGui::DestroyContext();
    Audio::verify(assets.root);
    std::cout << assets.themes.size() << " themes, " << assets.layouts.size()
              << " layouts, four fonts, WAV effects, boot log and " << assets.globe.size()
              << " globe points loaded\n"
              << std::flush;
    Launch launch;
#ifdef _WIN32
    std::cout << "ConPTY provider: " << Pty::conptyProvider() << std::endl;
    std::cout << "Default-terminal handoff: CLSID " << handoffClsid << std::endl;
    launch.shell = "cmd.exe";
    launch.args = {"/d", "/c", "echo", "ok"};
#else
    launch.shell = "/bin/sh";
    launch.args = {"-c", "echo ok"};
#endif
    std::mutex mutex;
    std::condition_variable wake;
    Session session(launch, 5, [&] {
        std::lock_guard guard(mutex);
        wake.notify_one();
    });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::unique_lock lock(mutex);
    for (;;) {
        session.dirty = false;
        session.snapshot(0, false);
        if (std::any_of(session.view.rows.begin(), session.view.rows.end(), [&](const Row &row) {
                return rowText(row, 0, session.view.cols).find("ok") != std::string::npos;
            }))
            break;
        if (!wake.wait_until(lock, deadline, [&] { return session.dirty.load(); }))
            throw std::runtime_error("PTY selftest timed out waiting for echo");
    }
    std::cout << "PTY echo reached screen model\n";
    return 0;
}
} // namespace sci
int main(int argc, char **argv) try {
    struct Glfw {
        bool initialized = false;
        bool init() {
            if (!initialized)
                initialized = glfwInit() == GLFW_TRUE;
            return initialized;
        }
        ~Glfw() { if (initialized) glfwTerminate(); }
    } glfw;
    sci::Launch initial;
#ifdef _WIN32
    std::optional<sci::HandoffServer> server;
    std::unique_ptr<sci::HandoffConnection> handoff;
    if (std::any_of(argv + 1, argv + argc, [](const char *arg) {
            return !_stricmp(arg, "-Embedding") || !_stricmp(arg, "/Embedding");
        })) {
        server.emplace();
        // Only the event queue is needed while waiting. The window and assets follow the handoff.
        handoff = server->wait(glfw.init());
        if (!handoff)
            return 0;
        initial.handoff = handoff.get();
        argc = 1;
    }
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
#ifdef _WIN32
        // A GUI-subsystem executable can start at a prompt without an attached stdout.
        if (_fileno(stdout) < 0 && AttachConsole(ATTACH_PARENT_PROCESS)) {
            std::FILE *console;
            if (freopen_s(&console, "CONOUT$", "w", stdout) != 0)
                return 1;
        }
#endif
        return (std::cout << SCITERMI_VERSION_STRING << std::endl) ? 0 : 1;
    }
    std::filesystem::path config;
    if (argc == 3 && std::string_view(argv[1]) == "--config" && *argv[2]) {
#ifdef _WIN32
        int count;
        auto wide = CommandLineToArgvW(GetCommandLineW(), &count);
        if (wide && count == 3)
            config = wide[2];
        LocalFree(wide);
        if (config.empty())
            throw std::runtime_error("Invalid configuration path");
#else
        config = sci::utfPath(argv[2]);
#endif
        config = std::filesystem::absolute(config);
    } else if (argc != 1 && !(argc == 2 && std::string_view(argv[1]) == "--selftest"))
        throw std::runtime_error("Usage: scitermi [--config <path> | --selftest | --version]");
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
    if (!glfw.init())
        throw std::runtime_error("Cannot initialize the display");
    if (config.empty())
        config = sci::Settings::path();
    auto settings = sci::Settings::load(config);
    const char *benchState = argc == 3 ? std::getenv("SCITERMI_BENCH_WINDOW_STATE") : nullptr;
    if (benchState && std::getenv("SCITERMI_BENCH_KEEP_FULLSCREEN"))
        glfwWindowHint(GLFW_AUTO_ICONIFY, GLFW_FALSE);
    glfwWindowHint(GLFW_DEPTH_BITS, 0);
    glfwWindowHint(GLFW_STENCIL_BITS, 0);
    glfwWindowHint(GLFW_SAMPLES, 0);
    glfwWindowHint(GLFW_DOUBLEBUFFER, GLFW_TRUE);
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
    sci::Input input;
    input.focused = glfwGetWindowAttrib(window, GLFW_FOCUSED);
    if (input.focused)
        input.focusedSince = sci::SoundClock::now();
    input.iconified = glfwGetWindowAttrib(window, GLFW_ICONIFIED);
    input.benchState = benchState;
    input.recordWindow(window);
    glfwSetWindowUserPointer(window, &input);
    glfwSetWindowFocusCallback(window, [](GLFWwindow *w, int focused) {
        auto &in = sci::Input::of(w);
        in.focused = focused;
        in.focusedSince = focused ? std::optional{sci::SoundClock::now()} : std::nullopt;
        in.recordWindow(w);
        in.dirty = true;
    });
    glfwSetWindowIconifyCallback(window, [](GLFWwindow *w, int iconified) {
        auto &in = sci::Input::of(w);
        in.iconified = iconified;
        in.recordWindow(w);
        in.dirty = true;
    });
    glfwSetKeyCallback(window, [](GLFWwindow *w, int key, int, int action, int mods) {
        auto &input = sci::Input::of(w);
        input.dirty = true;
        // Shortcut modifiers belong to the next character from this printable key.
        // An IME may deliver the rest of a commit without any further key events.
        input.textMods = action != GLFW_RELEASE && key >= GLFW_KEY_SPACE && key <= GLFW_KEY_GRAVE_ACCENT
                             ? mods : 0;
#ifdef __APPLE__
        if (sciWindowComposing(w)) {
            input.textMods = 0;
            return;
        }
#endif
        if (action != GLFW_RELEASE)
            input.keys.push_back({key, mods, 0, action == GLFW_REPEAT});
    });
    glfwSetCharCallback(window, [](GLFWwindow *w, unsigned c) {
        auto &input = sci::Input::of(w);
        input.dirty = true;
        int mods = std::exchange(input.textMods, 0);
        if ((mods & GLFW_MOD_CONTROL) && !(mods & GLFW_MOD_ALT) && !input.keys.empty()) {
            int key = input.keys.back().key;
            unsigned base = c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
            if (base != unsigned(key))
                mods = 0;
        }
        input.keys.push_back({0, mods, c});
    });
    glfwSetScrollCallback(window, [](GLFWwindow *w, double, double) { sci::Input::of(w).dirty = true; });
    glfwSetMouseButtonCallback(window,
                               [](GLFWwindow *w, int, int, int) { sci::Input::of(w).dirty = true; });
    glfwSetWindowRefreshCallback(window, [](GLFWwindow *w) { sci::Input::of(w).dirty = true; });
    if (!ImGui_ImplGlfw_InitForOpenGL(window, true) || !ImGui_ImplOpenGL3_Init("#version 330 core"))
        throw std::runtime_error("Renderer initialization failed");
    fonts.load(assets, std::max({1.f, sx, sy, float(fw) / std::max(1, ww)}));
    glfwSetCursorPosCallback(window, [](GLFWwindow *w, double x, double y) {
        auto &input = sci::Input::of(w);
        input.dirty = true;
        ImGui_ImplGlfw_CursorPosCallback(w, x * input.toPoints.x, y * input.toPoints.y);
    });
    {
        if (!ImGui_ImplOpenGL3_CreateDeviceObjects())
            throw std::runtime_error("Cannot upload dashboard resources");
        sci::Dashboard app(window, assets, settings, fonts, config, std::move(initial));
        sci::RetainedFramebuffer retained;
        double previous = -100, nextVisual = 0, nextOutputFrame = 0;
        double inputUntil = -1;
        bool singleDrawList = false;
        while (!glfwWindowShouldClose(window)) {
            input.textMods = 0;
            glfwPollEvents();
            if (glfwWindowShouldClose(window))
                break;
            bool soundPlaying = app.serviceAudio();
            bool hidden = input.iconified;
#ifdef __APPLE__
            if (!hidden && !input.focused && sciWindowOccluded(window)) {
                hidden = true;
                input.dirty = true; // Present the latest snapshot when exposed, even without a focus change.
            }
#endif
            if (hidden || (!input.focused && !input.dirty && !app.changed.load())) {
                retained.reset();
                if (soundPlaying)
                    glfwWaitEventsTimeout(.25);
                else if (hidden && !input.iconified)
                    glfwWaitEventsTimeout(app.statsInterval());
                else
                    glfwWaitEvents();
                continue;
            }
            double now = glfwGetTime();
            double floodRemaining = app.floodRemaining();
            if (input.dirty)
                inputUntil = now + .1;
            bool animating = app.animating();
            bool interactive = now < inputUntil || animating;
            double deadline = previous + app.statsInterval();
            if (input.focused) {
                deadline = previous + 1. / app.fps();
                if (!input.dirty && !animating) {
                    double next = app.changed.load() ? (interactive ? now : nextOutputFrame) : nextVisual;
                    if (floodRemaining > 0)
                        next = std::min(next, now + floodRemaining);
                    else if (retained.active())
                        next = now;
                    deadline = std::max(deadline, next);
                    if (floodRemaining > 0 && !interactive)
                        deadline = std::max(deadline, previous + 1. / 20);
                }
            }
            if (now < deadline) {
                glfwWaitEventsTimeout(deadline - now);
                continue;
            }
            app.changed = false;
            previous = now;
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
            fonts.setDensity(std::max(1.f, io.DisplayFramebufferScale.x));
            ImGui::NewFrame();
            glfwGetFramebufferSize(window, &fw, &fh);
            bool reusePanels = false;
            if (floodRemaining > 0 && input.focused && !interactive)
                reusePanels = retained.begin(fw, fh) && singleDrawList;
            else
                retained.reset();
            bool terminalOnly = app.frame(input.keys, reusePanels, input.focusedSince);
            int ticks = app.visualTicks();
            nextVisual = (std::floor(now * ticks) + 1) / ticks;
            input.keys.clear();
            ImGui::Render();
            singleDrawList = ImGui::GetDrawData()->CmdListsCount == 1;
            glViewport(0, 0, fw, fh);
            if (!terminalOnly) {
                glClearColor(0, 0, 0, 1);
                glClear(GL_COLOR_BUFFER_BIT);
            }
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            retained.present();
            glfwSwapBuffers(window);
            double presented = glfwGetTime();
            double frameTime = presented - previous;
            // Give the reader time when another update arrives during an over-budget frame.
            nextOutputFrame = app.changed.load() && frameTime > 1. / app.fps()
                                  ? presented + std::min(frameTime, .1)
                                  : 0;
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
