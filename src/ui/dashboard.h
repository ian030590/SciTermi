#pragma once
#include "app/config.h"
#include "cpu_activity.h"
#include "terminal.h"
#include "system_font.h"
#include "audio/audio.h"
#include "sys/stats.h"
#include <imgui.h>
#include <array>
#include <ctime>
struct GLFWwindow;
namespace sci {
struct Rect;
struct Fonts {
    ImFont *ui = nullptr, *light = nullptr, *mono = nullptr, *code = nullptr;
    std::vector<SystemFont> bundled, fallback;
    std::string fontLocale;
    void load(const Assets &, float scale);
    void setDensity(float scale);
  private:
    float density = 0;
};
class Dashboard {
  public:
    Dashboard(GLFWwindow *, Assets &, Settings, Fonts &, fs::path config = Settings::path(), Launch initial = {});
    bool frame(std::span<const KeyEvent> input = {}, bool reusePanels = false,
               std::optional<SoundTime> focusedSince = std::nullopt);
    double floodRemaining() const { return tabs[active]->floodRemaining(); }
    int fps() const { return settings.fps; }
    int visualTicks() const { return blinkingCursor || (globeVisible && settings.idleFps >= 2) ? 2 : 1; }
    bool animating() const;
    float statsInterval() const { return settings.statsInterval; }
    bool serviceAudio() { return audio.stopIfQuiet(); }
    std::atomic_bool changed = true;

  private:
    GLFWwindow *window;
    Assets &assets;
    Settings settings, draft;
    fs::path configFile;
    Fonts &fonts;
    Audio audio;
    Monitor monitor;
    std::vector<std::unique_ptr<Session>> tabs;
    int active = 0;
    bool panelFocus = false, keyboardOpen = false;
    bool boot, settingsOpen = false, processOpen = false, requestSettings = false, requestProcesses = false;
    int virtualMods = 0;
    double opened = 0;
    OutputSoundGate stdoutGate;
    std::string argsJson, error, settingsError;
    char32_t deadKey = 0;
    bool greekKey = false;
    std::shared_ptr<const Snapshot> stats;
    std::array<double, 64> receive{}, transmit{};
    std::vector<CpuGraph> cpuGraphs;
    std::time_t clockSecond = -1;
    char clockText[16]{}, dateText[32]{};
    size_t historyIndex = 0;
    std::vector<Point> projectedGlobe;
    double globeTick = -1;
    ImVec2 lastPanelSize{};
    bool globeVisible = false, blinkingCursor = false;
    float columnScroll[2]{};
    void newTab(Launch = {});
    void fullscreen(bool);
    void dialogHeading(const char *);
    void drawSettings();
    void drawTerminalBody(Session &, const Rect &);
    void drawProcesses();
    void drawKeyboard(ImVec2, ImVec2);
    void drawFiles(ImVec2, ImVec2);
    void drawInstruments(ImVec2, ImVec2, bool right);
    bool shortcuts();
    const Theme &theme() const { return assets.themes.at(settings.theme); }
};
} // namespace sci
