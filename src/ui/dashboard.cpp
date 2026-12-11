#include "dashboard.h"
#include "widgets.h"
#include <GLFW/glfw3.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace sci {
namespace {
std::filesystem::path startDir(const Settings &s) {
    if (!s.cwd.empty())
        return fs::absolute(utfPath(s.cwd));
#ifdef _WIN32
    auto home = _wgetenv(L"USERPROFILE");
    return home ? fs::path(home) : fs::current_path();
#else
    auto home = std::getenv("HOME");
    return home ? utfPath(home) : fs::current_path();
#endif
}
void applyStyle(const Theme &theme) {
    auto &s = ImGui::GetStyle();
    ImGui::StyleColorsDark(&s);
    auto accent = ImGui::ColorConvertU32ToFloat4(colour(theme.accent));
    auto base = ImGui::ColorConvertU32ToFloat4(colour(theme.black));
    for (auto &col : s.Colors) {
        float value = .3f * col.x + .59f * col.y + .11f * col.z;
        col = {base.x + (accent.x - base.x) * value, base.y + (accent.y - base.y) * value,
               base.z + (accent.z - base.z) * value, col.w};
    }
    s.WindowRounding = s.FrameRounding = s.PopupRounding = 0;
    s.WindowBorderSize = 1;
    s.FrameBorderSize = 1;
    for (auto pair : {std::pair{ImGuiCol_Text, colour(theme.fg)},
                      {ImGuiCol_WindowBg, colour(theme.panel)},
                      {ImGuiCol_PopupBg, colour(theme.panel)},
                      {ImGuiCol_FrameBg, colour(theme.black)},
                      {ImGuiCol_Border, colour(theme.accent, 150)},
                      {ImGuiCol_Button, colour(theme.grey)},
                      {ImGuiCol_ButtonHovered, colour(theme.accent, 90)},
                      {ImGuiCol_ButtonActive, colour(theme.accent, 120)},
                      {ImGuiCol_CheckMark, colour(theme.accent)},
                      {ImGuiCol_Header, colour(theme.grey)},
                      {ImGuiCol_HeaderHovered, colour(theme.accent, 90)},
                      {ImGuiCol_HeaderActive, colour(theme.accent, 110)},
                      {ImGuiCol_FrameBgHovered, colour(theme.grey)},
                      {ImGuiCol_FrameBgActive, colour(theme.grey)},
                      {ImGuiCol_SliderGrab, colour(theme.accent)},
                      {ImGuiCol_SliderGrabActive, colour(theme.fg)},
                      {ImGuiCol_NavCursor, colour(theme.accent)},
                      {ImGuiCol_TitleBgActive, colour(theme.grey)}})
        s.Colors[pair.first] = ImGui::ColorConvertU32ToFloat4(pair.second);
}
} // namespace
Dashboard::Dashboard(GLFWwindow *w, Assets &a, Settings s, Fonts &f, fs::path config, Launch initial)
    : window(w), assets(a), settings(std::move(s)), configFile(std::move(config)), fonts(f), monitor([this] {
          if (!changed.exchange(true))
              glfwPostEmptyEvent();
      }),
      boot(!settings.nointro) {
    if (!assets.themes.contains(settings.theme))
        settings.theme = "tron";
    if (!assets.layouts.contains(settings.keyboard))
        settings.keyboard = "en-US";
    applyStyle(theme());
#ifdef _WIN32
    if (initial.handoff) {
        boot = false;
        opened = -1;
    }
#endif
    newTab(std::move(initial));
    audio.configure(assets.root, settings.audio, settings.audioVolume);
    audio.play(boot ? "scan" : "panels");
    if (opened >= 0)
        opened = glfwGetTime();
}
bool Dashboard::animating() const { return boot || glfwGetTime() - opened < .4 || ImGui::IsAnyMouseDown(); }
void Dashboard::newTab(Launch l) {
    if (tabs.size() == 5)
        return;
    l.shell = settings.shell;
    l.args = settings.shellArgs;
    l.cwd = startDir(settings);
    auto t = std::make_unique<Session>(l, settings.scrollback, [this] {
        if (!changed.exchange(true))
            glfwPostEmptyEvent();
    });
    tabs.push_back(std::move(t));
    active = int(tabs.size()) - 1;
}
void Dashboard::fullscreen(bool on) {
    if (on == bool(glfwGetWindowMonitor(window)))
        return;
    auto m = glfwGetPrimaryMonitor();
    auto v = m ? glfwGetVideoMode(m) : nullptr;
    if (on && v)
        glfwSetWindowMonitor(window, m, 0, 0, v->width, v->height, v->refreshRate);
    if (!on)
        glfwSetWindowMonitor(window, nullptr, 40, 40, v ? std::min(v->width, 1280) : 1280,
                             v ? std::min(v->height, 800) : 800, GLFW_DONT_CARE);
}
bool Dashboard::shortcuts() {
    auto &io = ImGui::GetIO();
    auto key = [](auto k) { return ImGui::IsKeyPressed(k, false); };
    if (key(ImGuiKey_F11)) {
        settings.fullscreen = !settings.fullscreen;
        fullscreen(settings.fullscreen);
        settings.save(configFile);
        return true;
    }
    if (io.KeyCtrl && io.KeyShift && key(ImGuiKey_F6)) {
        panelFocus = !panelFocus;
        return true;
    }
    if (settingsOpen || processOpen || keyboardOpen || !error.empty())
        return true;
    if (io.KeyCtrl && key(ImGuiKey_Tab)) {
        active = (active + int(tabs.size()) + (io.KeyShift ? -1 : 1)) % int(tabs.size());
        return true;
    }
    if (!io.KeyCtrl || !io.KeyShift)
        return false;
    if (key(ImGuiKey_T))
        newTab();
    else if (key(ImGuiKey_W)) {
        if (tabs.size() > 1) {
            tabs.erase(tabs.begin() + active);
            active = std::min(active, int(tabs.size()) - 1);
        } else
            glfwSetWindowShouldClose(window, true);
    } else if (key(ImGuiKey_K)) {
        settings.hideKeyboard = !settings.hideKeyboard;
        settings.save(configFile);
    } else if (key(ImGuiKey_S))
        requestSettings = true;
    else if (key(ImGuiKey_P))
        requestProcesses = true;
    else if (key(ImGuiKey_C)) {
        auto text = selection(*tabs[active]);
        if (!text.empty())
            ImGui::SetClipboardText(text.c_str());
    } else if (key(ImGuiKey_V)) {
        if (auto text = ImGui::GetClipboardText())
            paste(*tabs[active], text);
    } else
        return false;
    return true;
}
void Dashboard::drawTerminalBody(Session &tab, const Rect &r) {
    auto &th = theme();
    Canvas c(th, fonts);
    blinkingCursor = terminalView(tab, th, th.codeFont ? fonts.code : fonts.mono, settings.termFontSize,
                                  {r.x + 6, r.y + 42}, {r.w - 12, r.h - 48},
                                  !panelFocus && !settingsOpen && !processOpen && !keyboardOpen && error.empty());
    std::string_view title = tab.view.title;
    if (title.empty())
        title = tab.ended ? "Shell exited" : "Shell";
    c.d->PushClipRect({r.x + 6, r.y + 22}, {r.x + r.w - 6, r.y + 41}, true);
    c.text(r.x + 7, r.y + 23, 13, title, th.fg);
    c.d->PopClipRect();
}
bool Dashboard::frame(std::span<const KeyEvent> input, bool reusePanels, std::optional<SoundTime> focusedSince) {
    auto &io = ImGui::GetIO();
    auto size = io.DisplaySize;
    auto time = glfwGetTime();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("SciTermi", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar(2);
    Canvas c(theme(), fonts);
    auto &th = theme();
    bool bootFrame = boot;
    if (boot) {
        c.d->AddRectFilled({0, 0}, size, colour(th.black));
        bool skip = !io.InputQueueCharacters.empty();
        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END && !skip; ++k)
            skip = ImGui::IsKeyPressed(ImGuiKey(k), false);
        double elapsed = time - opened;
        if (skip || elapsed > 3.8) {
            boot = false;
            opened = time;
            audio.play("panels");
        } else {
            if (elapsed < 2.6) {
                int end = std::min(int(assets.boot.size()), int(elapsed * assets.boot.size() / 2.6) + 1);
                int start = std::max(0, end - int((size.y - 48) / 18));
                for (int i = start; i < end; ++i)
                    c.text(24, 20 + (i - start) * 18, 14, assets.boot[i], th.fg, fonts.mono);
            } else {
                float fontSize = std::min(96.f, size.x / 8);
                auto width = fonts.light->CalcTextSizeA(fontSize, 1e5f, 0, "SciTermi").x;
                c.text((size.x - width) / 2, size.y * .43f, fontSize, "SciTermi", th.accent, fonts.light);
            }
            ImGui::End();
            return false;
        }
    }
    bool consumed = true;
    try {
        consumed = bootFrame || shortcuts();
    } catch (const std::exception &e) {
        error = e.what();
    }
    auto &tab = *tabs[active];
    monitor.watch(tab.pty->pid(), tab.directory, settings.statsInterval);
    auto next = monitor.latest();
    bool statsTick = next != stats;
    if (statsTick) {
        stats = next;
        receive[historyIndex % receive.size()] = stats->rxRate;
        transmit[historyIndex % transmit.size()] = stats->txRate;
        sampleCpuGraphs(cpuGraphs, stats->cores, historyIndex);
        ++historyIndex;
    }
    bool tabExited = false;
    for (auto &t : tabs) {
        if (!t->dirty.exchange(false))
            continue;
        tabExited |= t->ended.load();
        auto events = t->takeOutputEvents();
        if (t.get() == &tab && settings.audio &&
            stdoutGate.shouldPlay(events, settings.stdoutSound, focusedSince, SoundClock::now()))
            audio.play("stdout");
    }
    if (panelFocus || settingsOpen || processOpen || keyboardOpen)
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    else
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    if (!consumed && !panelFocus) {
        terminalInput(tab, input);
        if (std::any_of(input.begin(), input.end(), [](const KeyEvent &e) { return !e.text && !e.repeat; }))
            audio.play("keyboard");
    }
    float gap = 6, top = 34, side = std::clamp(size.x * .174f, 158.f, 320.f);
    bool hide = settings.hideKeyboard || th.layout == Layout::NoKeyboard;
    bool focus = th.layout == Layout::Focus, adjacent = th.layout == Layout::AdjacentMonitors;
    float split = hide ? size.y * .79f : size.y * .68f;
    Rect terminal{adjacent ? 2 * side + gap : side + gap, top, size.x - 2 * (side + gap),
                  (focus ? size.y - gap : split) - top};
    if (reusePanels && !bootFrame && input.empty() && !consumed && !tabExited && !statsTick &&
        !panelFocus && !animating() && !requestSettings && !requestProcesses &&
        size.x == lastPanelSize.x && size.y == lastPanelSize.y && clockSecond == std::time(nullptr) &&
        (!globeVisible || globeTick == std::floor(time * std::min(2, settings.idleFps)))) {
        ImVec2 lo{terminal.x + 6, terminal.y + 22}, hi{terminal.x + terminal.w - 6, terminal.y + terminal.h - 6};
        c.d->PushClipRect(lo, hi, true);
        // The GL scissor rounds fractional edges to pixels. Clear its entire area before blending scanlines.
        c.d->AddRectFilled({lo.x - 2, lo.y - 2}, {hi.x + 2, hi.y + 2}, colour(th.panel));
        drawTerminalBody(tab, terminal);
        if (settings.scanlines)
            for (float y = 4 * std::floor((lo.y - 1) / 4); y <= hi.y + 1; y += 4)
                c.d->AddLine({0, y}, {size.x, y}, IM_COL32(0, 0, 0, 20));
        c.d->PopClipRect();
        ImGui::End();
        return true;
    }
    lastPanelSize = size;
    c.d->AddRectFilled({0, 0}, size, colour(th.black));
    c.text(10, 3, 25, "SciTermi", th.accent, fonts.light);
    c.d->AddLine({117, 17}, {size.x - 112, 17}, colour(th.accent, 100));
    Rect set{size.x - 100, 4, 92, 25};
    c.text(set.x + 10, 8, 15, "SETTINGS", th.accent);
    if (c.hit(set, "settings"))
        requestSettings = true;
    drawInstruments({gap, top}, {side - gap, split - top}, false);
    drawInstruments({adjacent ? side + gap : size.x - side, top}, {side - gap, split - top}, true);
    c.frame(terminal, "TERMINAL");
    float tabWidth = std::min(95.f, (terminal.w - 84) / 6);
    for (size_t i = 0; i < tabs.size(); ++i) {
        Rect r{terminal.x + 80 + i * tabWidth, top + 1, tabWidth - 2, 20};
        if (int(i) == active)
            c.d->AddRectFilled(r.start(), r.end(), colour(th.accent, 45));
        char label[24];
        std::snprintf(label, sizeof(label), "%02d%s", int(i + 1), tabs[i]->ended ? "  EXIT" : "");
        c.text(r.x + 6, r.y + 2, 14, label, th.accent);
        if (c.hit(r, label))
            active = int(i);
    }
    if (tabs.size() < 5) {
        Rect r{terminal.x + 80 + tabs.size() * tabWidth, top + 1, tabWidth - 2, 20};
        c.text(r.x + 5, r.y, 18, "+", th.accent);
        if (c.hit(r, "new tab")) {
            try {
                newTab();
            } catch (const std::exception &e) {
                error = e.what();
            }
        }
    }
    drawTerminalBody(tab, terminal);
    float lower = split + gap, fileWidth = hide ? size.x - 2 * gap : size.x * .41f - gap;
    if (focus)
        fileWidth = side - gap;
    bool onlyKeys = !hide && th.layout == Layout::KeyboardOnly;
    bool reversed = !hide && th.layout == Layout::KeyboardLeft;
    if (!onlyKeys)
        drawFiles({reversed ? size.x - fileWidth - gap : gap, lower}, {fileWidth, size.y - lower - gap});
    if (focus && !hide) {
        Rect pad{size.x - side, lower, side - gap, size.y - lower - gap};
        c.frame(pad, "KEYBOARD");
        std::string_view pressed;
        for (int k = ImGuiKey_Tab; k <= ImGuiKey_AppForward; ++k)
            if (ImGui::IsKeyDown(ImGuiKey(k))) {
                pressed = ImGui::GetKeyName(ImGuiKey(k));
                break;
            }
        c.text(pad.x + 8, pad.y + 32, 24, pressed, th.accent, fonts.light);
        Rect button{pad.x + 6, pad.y + pad.h - 34, pad.w - 12, 27};
        c.text(button.x + 4, button.y + 4, 15, "OPEN KEYBOARD", th.fg);
        if (c.hit(button, "open keyboard")) {
            keyboardOpen = true;
            ImGui::OpenPopup("Keyboard");
        }
        ImGui::SetNextWindowSize({size.x * .88f, std::max(240.f, size.y * .36f)}, ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("Keyboard", &keyboardOpen, ImGuiWindowFlags_NoResize)) {
            auto at = ImGui::GetCursorScreenPos();
            auto space = ImGui::GetContentRegionAvail();
            drawKeyboard(at, space);
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                keyboardOpen = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    } else if (!hide) {
        float keyWidth = onlyKeys ? size.x - 2 * gap : size.x - fileWidth - 3 * gap;
        drawKeyboard({reversed || onlyKeys ? gap : size.x - keyWidth - gap, lower},
                     {keyWidth, size.y - lower - gap});
    }
    if (settings.scanlines)
        for (float y = 0; y < size.y; y += 4)
            c.d->AddLine({0, y}, {size.x, y}, IM_COL32(0, 0, 0, 20));
    if (settings.glow)
        c.d->AddRect(terminal.start(), terminal.end(), colour(th.accent, 22), 0, 4.f);
    if (time - opened < .32) {
        float phase = float(1 - (time - opened) / .32);
        c.d->AddRectFilled({0, 0}, size, colour(th.black, int(180 * phase)));
    }
    drawSettings();
    drawProcesses();
    if (!error.empty()) {
        ImGui::OpenPopup("Session message");
        if (ImGui::BeginPopupModal("Session message", nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
            dialogHeading("SESSION");
            ImGui::TextWrapped("%s", error.c_str());
            if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                error.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::End();
    return false;
}

void Dashboard::dialogHeading(const char *title) {
    auto at = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    Canvas c(theme(), fonts);
    c.text(at.x, at.y, 25, title, theme().accent, fonts.light);
    c.d->AddLine({at.x, at.y + 29}, {at.x + w, at.y + 29}, colour(theme().accent, 145));
    ImGui::Dummy({w, 33});
}
void Dashboard::drawSettings() {
    if (requestSettings) {
        requestSettings = false;
        draft = settings;
        argsJson = Json(draft.shellArgs).dump();
        settingsOpen = true;
        ImGui::OpenPopup("Settings");
        audio.play("expand");
    }
    if (!settingsOpen)
        return;
    ImGui::SetNextWindowSize({std::min(540.f, ImGui::GetIO().DisplaySize.x - 32),
                              std::min(640.f, ImGui::GetIO().DisplaySize.y - 48)},
                             ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Settings", &settingsOpen,
                                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize))
        return;
    dialogHeading("SETTINGS");
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * .53f);
    auto choice = [](const char *name, std::string &current, const auto &values) {
        if (ImGui::BeginCombo(name, current.c_str())) {
            for (auto &[item, _] : values)
                if (ImGui::Selectable(item.c_str(), item == current))
                    current = item;
            ImGui::EndCombo();
        }
    };
    ImGui::TextUnformatted("DISPLAY");
    ImGui::Separator();
    choice("Theme", draft.theme, assets.themes);
    choice("Keyboard layout", draft.keyboard, assets.layouts);
    ImGui::SliderFloat("Terminal font size", &draft.termFontSize, 8, 48, "%.0f px");
    ImGui::Checkbox("Fullscreen", &draft.fullscreen);
    ImGui::SameLine();
    ImGui::Checkbox("Hide keyboard", &draft.hideKeyboard);
    ImGui::Checkbox("Skip boot log", &draft.nointro);
    ImGui::SameLine();
    ImGui::Checkbox("Scanlines", &draft.scanlines);
    ImGui::SameLine();
    ImGui::Checkbox("Border glow", &draft.glow);
    ImGui::SliderInt("Animation FPS", &draft.fps, 1, 240);
    ImGui::SliderInt("Idle FPS", &draft.idleFps, 1, 60);
    ImGui::Spacing();
    ImGui::TextUnformatted("SOUND AND MONITORING");
    ImGui::Separator();
    ImGui::Checkbox("Audio effects", &draft.audio);
    if (ImGui::BeginCombo("Terminal output sound", draft.stdoutSound.c_str())) {
        for (auto mode : {"smart", "always", "off"})
            if (ImGui::Selectable(mode, draft.stdoutSound == mode))
                draft.stdoutSound = mode;
        ImGui::EndCombo();
    }
    ImGui::SliderFloat("Volume", &draft.audioVolume, 0, 1, "%.2f");
    ImGui::SliderFloat("Stats interval", &draft.statsInterval, .25f, 60, "%.2f s",
                       ImGuiSliderFlags_Logarithmic);
    ImGui::Spacing();
    ImGui::TextUnformatted("NEW TERMINAL SESSIONS");
    ImGui::Separator();
    ImGui::InputText("Shell", &draft.shell);
    ImGui::InputText("Arguments (JSON array)", &argsJson);
    ImGui::InputText("Starting directory", &draft.cwd);
    ImGui::InputInt("Scrollback lines", &draft.scrollback);
    if (ImGui::Button("Save")) {
        try {
            draft.shellArgs = Json::parse(argsJson).get<std::vector<std::string>>();
            draft.validate();
            draft.save(configFile);
            settings = draft;
            applyStyle(theme());
            fullscreen(settings.fullscreen);
            audio.configure(assets.root, settings.audio, settings.audioVolume);
            audio.play("theme");
            settingsOpen = false;
            ImGui::CloseCurrentPopup();
        } catch (const std::exception &e) {
            settingsError = e.what();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        settingsOpen = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine(0, 20);
    ImGui::TextWrapped("SciTermi %s", SCITERMI_VERSION_STRING);
    if (!settingsError.empty())
        ImGui::TextWrapped("%s", settingsError.c_str());
    if (!settingsOpen)
        settingsError.clear();
    ImGui::PopItemWidth();
    ImGui::EndPopup();
}
void Dashboard::drawProcesses() {
    if (requestProcesses) {
        requestProcesses = false;
        processOpen = true;
        ImGui::OpenPopup("Processes");
        audio.play("expand");
    }
    if (!processOpen)
        return;
    ImGui::SetNextWindowSize(
        {std::min(660.f, ImGui::GetIO().DisplaySize.x * .85f), ImGui::GetIO().DisplaySize.y * .72f},
        ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Processes", &processOpen,
                                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize))
        return;
    dialogHeading("PROCESSES");
    ImGui::Text("%d processes", int(stats->processes.size()));
    if (ImGui::BeginTable("processes", 4,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
                          {0, -32})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (auto name : {"PID", "PROCESS", "CPU", "RESIDENT"})
            ImGui::TableSetupColumn(name);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin(int(stats->processes.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                auto &p = stats->processes[i];
                ImGui::TableNextColumn();
                ImGui::Text("%d", p.pid);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(p.name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(percent(p.cpu).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(p.resident ? amount(p.resident).c_str() : "N/A");
            }
        ImGui::EndTable();
    }
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        processOpen = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
} // namespace sci
