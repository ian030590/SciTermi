#pragma once
#include "app/session.h"
#include "app/config.h"
#include <imgui.h>
#include <span>
namespace sci {
ImU32 colour(int rgb, int alpha = 255);
// Returns whether cursor blinking needs a timer between PTY updates.
bool terminalView(Session &, const Theme &, ImFont *, float size, ImVec2 pos, ImVec2 extent, bool input);
struct KeyEvent {
    int key, mods;
    char32_t text;
    bool repeat = false;
};
bool terminalInput(Session &, std::span<const KeyEvent>);
std::string selection(Session &);
void paste(Session &, std::string_view);
} // namespace sci
