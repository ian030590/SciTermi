#include "widgets.h"
#include <GLFW/glfw3.h>
#include <ctime>
namespace sci {
namespace {
std::string shellPath(const fs::path &path, const std::string &shell) {
    auto value = pathText(path);
    if (std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        throw std::runtime_error("This path contains terminal control characters");
#ifdef _WIN32
    auto name = utfPath(shell).stem().string();
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    if (name == "cmd") {
        if (value.find_first_of("%!\"") != std::string::npos)
            throw std::runtime_error("This path needs manual quoting in cmd");
        return "\"" + value + "\"";
    }
    bool powershell = shell.empty() || name == "powershell" || name == "pwsh";
#else
    (void)shell;
    constexpr bool powershell = false;
#endif
    std::string result = "'";
    for (char c : value) {
        if (c == '\'')
            result += powershell ? "''" : "'\\''";
        else
            result += c;
    }
    return result + "'";
}
} // namespace
void Dashboard::drawInstruments(ImVec2 pos, ImVec2 extent, bool right) {
    Canvas c(theme(), fonts);
    const auto &t = theme();
    const auto &s = *stats;
    int sections = right ? 3 : 6;
    const float leftFractions[] = {.13f, .18f, .14f, .22f, .15f, .18f},
                rightFractions[] = {.21f, .48f, .31f};
    const char *leftNames[] = {"LOCAL TIME", "SYSTEM", "HARDWARE", "CPU ACTIVITY", "MEMORY", "PROCESSES"};
    const char *rightNames[] = {"NETWORK STATUS", "NETWORK GLOBE", "INTERFACE TRAFFIC"};
    float available = extent.y;
    float content = std::max(available, right ? 370.f : 500.f);
    auto &scroll = columnScroll[right ? 1 : 0];
    ImVec2 lower{pos.x + extent.x, pos.y + available};
    if (ImGui::IsMouseHoveringRect(pos, lower))
        scroll -= ImGui::GetIO().MouseWheel * 35;
    scroll = std::clamp(scroll, 0.f, content - available);
    ImGui::PushClipRect(pos, lower, true);
    float y = pos.y - scroll;
    if (!right) {
        auto now = std::time(nullptr);
        if (now != clockSecond) {
            clockSecond = now;
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &now);
#else
            localtime_r(&now, &tm);
#endif
            std::strftime(clockText, sizeof(clockText), "%H:%M:%S", &tm);
            std::strftime(dateText, sizeof(dateText), "%Y / %m / %d", &tm);
        }
    }
    for (int i = 0; i < sections; ++i) {
        Rect r{pos.x, y, extent.x,
               (content - (sections - 1) * 4) * (right ? rightFractions[i] : leftFractions[i])};
        y += r.h + 4;
        c.frame(r, right ? rightNames[i] : leftNames[i]);
        c.d->PushClipRect({r.x + 3, r.y + 22}, {r.x + r.w - 3, r.y + r.h - 2}, true);
        float x = r.x + 8, inner = r.w - 16, body = r.y + 23, bh = std::max(1.f, r.h - 26);
        auto line = [&](int n, int total, std::string_view value) {
            float size = std::clamp(bh / total, 9.f, 17.f);
            auto width =
                fonts.ui->CalcTextSizeA(size, 1e6f, 0, value.data(), value.data() + value.size()).x;
            float fitted = width > inner ? std::max(10.f, size * inner / width) : size;
            c.text(x, body + n * size, fitted, value, t.fg);
        };
        if (!right) {
            switch (i) {
            case 0:
                c.text(x, body - 2, std::min({bh + 1, inner / 4.7f, 48.f}), clockText, t.accent, fonts.light);
                break;
            case 1: {
                line(0, 4, dateText);
                line(1, 4, s.os);
                line(2, 4,
                     s.uptime < 0 ? "UPTIME  N/A"
                                  : "UP  " + std::to_string(s.uptime / 86400) + "d " +
                                        std::to_string(s.uptime / 3600 % 24) + "h " +
                                        std::to_string(s.uptime / 60 % 60) + "m");
                line(3, 4, "POWER  " + s.power);
                break;
            }
            case 2:
                line(0, 3, s.vendor);
                line(1, 3, s.model);
                line(2, 3, "CHASSIS  " + s.chassis);
                break;
            case 3: {
                line(0, 4,
                     std::to_string(s.processes.size()) + " tasks   " +
                         (s.temperature < 0 ? "Temp N/A" : std::to_string(int(s.temperature)) + " C"));
                if (cpuGraphs.empty()) {
                    line(1, 3, "Sampling CPU counters");
                    break;
                }
                size_t columns = std::min<size_t>(2, cpuGraphs.size());
                size_t rows = (cpuGraphs.size() + columns - 1) / columns;
                float dx = inner / columns, dy = (bh - 18) / rows;
                for (size_t k = 0; k < cpuGraphs.size(); ++k) {
                    const auto &group = cpuGraphs[k];
                    Rect tile{x + (k % columns) * dx, body + 18 + (k / columns) * dy, dx - 3, dy - 2};
                    constexpr float nativeSize = 18.f;
                    float width = fonts.ui->CalcTextSizeA(nativeSize, 1e6f, 0, group.label.c_str()).x;
                    float labelSize = nativeSize * std::min(1.f, tile.w / width);
                    c.text(tile.x, tile.y, labelSize, group.label, t.fg);
                    Rect graph{tile.x, tile.y + labelSize, tile.w, tile.h - labelSize};
                    c.d->AddRectFilled(graph.start(), graph.end(), colour(t.grey, 120));
                    c.graph(graph, group.history, historyIndex, 100, 225);
                    if (ImGui::IsMouseHoveringRect(tile.start(), tile.end())) {
                        auto latest = group.history[(historyIndex - 1) % group.history.size()];
                        ImGui::SetTooltip("%s   %s", group.label.c_str(), percent(latest).c_str());
                    }
                }
                break;
            }
            case 4: {
                line(0, 3, s.ram ? amount(s.used) + " / " + amount(s.ram) : "RAM  N/A");
                int cols = std::max(8, int(inner / 6)), rows = std::clamp(int((bh - 28) / 5), 1, 5);
                double used = s.ram ? double(s.used) / s.ram : 0;
                for (int n = 0; n < cols * rows; ++n) {
                    float xx = x + (n % cols) * inner / cols, yy = body + 14 + (n / cols) * 5;
                    c.d->AddRectFilled({xx, yy}, {xx + 3, yy + 3},
                                       colour(n < cols * rows * used ? t.accent : t.grey));
                }
                c.text(x, r.y + r.h - 14, 11, s.swapKnown ? "SWAP" : "SWAP N/A", t.accent);
                c.bar({x + 58, r.y + r.h - 9, inner - 58, 3}, s.swap ? double(s.swapUsed) / s.swap : 0);
                break;
            }
            case 5: {
                constexpr float rowHeight = 18;
                int count = std::min(int(s.processes.size()), std::max(1, int(bh / rowHeight)));
                for (int k = 0; k < count; ++k) {
                    auto &p = s.processes[k];
                    auto value = percent(p.cpu);
                    float valueX = x + inner - fonts.ui->CalcTextSizeA(rowHeight, 1e6f, 0, value.c_str()).x;
                    float yy = body + k * rowHeight;
                    c.d->PushClipRect({x, yy}, {valueX - 6, yy + rowHeight}, true);
                    c.text(x, yy, rowHeight, p.name, t.fg);
                    c.d->PopClipRect();
                    c.text(valueX, yy, rowHeight, value, t.accent);
                }
                if (!count)
                    line(0, 1, "Sampling processes");
                break;
            }
            }
        } else if (i == 0) {
            line(0, 3, s.interfaceName.empty() ? "LINK DOWN" : "LINK UP");
            line(1, 3, s.interfaceName.empty() ? "Interface N/A" : s.interfaceName);
            line(2, 3, s.ip.empty() ? "IPv4  N/A" : s.ip);
        } else if (i == 1) {
            globeVisible = body < lower.y && body + bh > pos.y;
            if (!globeVisible) {
                c.d->PopClipRect();
                continue;
            }
            float radius = std::max(1.f, std::min(inner, bh) * .45f);
            ImVec2 mid{x + inner * .5f, body + bh * .5f};
            c.d->AddCircleFilled(mid, radius, colour(t.globeBase, 115), 64);
            c.d->AddCircle(mid, radius, colour(t.accent, 130), 64);
            for (int lat = -60; lat <= 60; lat += 30) {
                float angle = lat * .017453293f;
                c.d->AddLine({mid.x - radius * std::cos(angle), mid.y - radius * std::sin(angle)},
                             {mid.x + radius * std::cos(angle), mid.y - radius * std::sin(angle)},
                             colour(t.accent, 32));
            }
            double tick = std::floor(glfwGetTime() * std::min(2, settings.idleFps));
            if (tick != globeTick) {
                globeTick = tick;
                double angle = tick * .12 / std::min(2, settings.idleFps);
                float cs = float(std::cos(angle)), sn = float(std::sin(angle));
                projectedGlobe.clear();
                for (const auto &p : assets.globe) {
                    float z = p.x * sn + p.z * cs;
                    if (z > 0)
                        projectedGlobe.push_back({p.x * cs - p.z * sn, p.y, z});
                }
            }
            int points = static_cast<int>(projectedGlobe.size());
            c.d->PrimReserve(points * 6, points * 4);
            for (const auto &p : projectedGlobe) {
                ImVec2 at{mid.x + p.x * radius, mid.y - p.y * radius};
                c.d->PrimRect(at, {at.x + 1.45f, at.y + 1.45f}, colour(t.globe, 80 + int(170 * p.z)));
            }
        } else {
            line(0, 5, "RX   " + amount(s.rxRate) + "/s");
            line(1, 5, "TX   " + amount(s.txRate) + "/s");
            double peak = std::max({1., *std::max_element(receive.begin(), receive.end()),
                                    *std::max_element(transmit.begin(), transmit.end())});
            Rect graph{x, body + std::min(34.f, bh * .4f), inner, std::max(3.f, bh * .40f)};
            for (int j = 0; j <= 3; ++j)
                c.d->AddLine({x, graph.y + graph.h * j / 3}, {x + inner, graph.y + graph.h * j / 3},
                             colour(t.accent, 35));
            c.graph(graph, receive, historyIndex, peak, 235);
            c.graph(graph, transmit, historyIndex, peak, 110);
            c.text(x, r.y + r.h - 28, 12, "IN    " + amount(s.rx), t.fg);
            c.text(x, r.y + r.h - 15, 12, "OUT   " + amount(s.tx), t.fg);
        }
        c.d->PopClipRect();
        if (!right && i == 5 && c.hit(r, "process list"))
            requestProcesses = true;
    }
    if (content > available) {
        float h = available * available / content;
        float y = pos.y + (available - h) * scroll / (content - available);
        c.d->AddRectFilled({lower.x - 3, y}, {lower.x - 1, y + h}, colour(t.accent, 165));
    }
    ImGui::PopClipRect();
}
void Dashboard::drawFiles(ImVec2 pos, ImVec2 extent) {
    Canvas c(theme(), fonts);
    const auto &t = theme();
    auto &tab = *tabs[active];
    auto &s = *stats;
    Rect r{pos.x, pos.y, extent.x, extent.y};
    c.frame(r, "FILESYSTEM");
    c.d->PushClipRect({r.x + 6, r.y + 23}, {r.x + r.w - 5, r.y + r.h - 3}, true);
    if (s.pid != tab.pty->pid())
        c.text(r.x + 8, r.y + 26, 15, "Reading directory", t.fg);
    else {
        c.text(r.x + 8, r.y + 25, 15, pathText(s.cwd), t.fg, fonts.mono);
        float row = 20;
        int visible = std::max(0, int((r.h - 66) / row));
        int maxOffset = std::max(0, int(s.entries->size()) - visible);
        if (ImGui::IsMouseHoveringRect(r.start(), r.end()))
            tab.fileOffset -= int(ImGui::GetIO().MouseWheel * 3);
        tab.fileOffset = std::clamp(tab.fileOffset, 0, maxOffset);
        if (!s.fileError.empty())
            c.text(r.x + 8, r.y + 46, 14, s.fileError, t.fg);
        else if (s.entries->empty())
            c.text(r.x + 8, r.y + 46, 14, "Directory is empty", t.fg);
        for (int i = 0; i < visible && tab.fileOffset + i < int(s.entries->size()); ++i) {
            auto &e = (*s.entries)[tab.fileOffset + i];
            Rect item{r.x + 6, r.y + 44 + i * row, r.w - 12, row - 1};
            c.text(item.x + 1, item.y + 2, 12, e.type, t.accent);
            c.text(item.x + 58, item.y + 1, 14, e.name, t.fg, fonts.mono);
            ImGui::PushID(i);
            if (c.hit(item, "entry")) {
                try {
                    auto path = shellPath(e.path, tab.pty->shell);
                    if (e.directory) {
#ifdef _WIN32
                        auto exe = utfPath(tab.pty->shell).stem().string();
                        std::transform(exe.begin(), exe.end(), exe.begin(),
                                       [](unsigned char ch) { return char(std::tolower(ch)); });
                        auto prefix = exe == "cmd"                           ? "cd /d "
                                      : exe == "powershell" || exe == "pwsh" ? "Set-Location -LiteralPath "
                                                                             : "cd ";
#else
                        auto prefix = "cd ";
#endif
                        tab.send(std::string(prefix) + path + "\r");
                        tab.directory = e.path;
                        tab.fileOffset = 0;
                        audio.play("folder");
                    } else
                        tab.send(path);
                } catch (const std::exception &ex) {
                    error = ex.what();
                }
            }
            ImGui::PopID();
        }
        c.text(r.x + 8, r.y + r.h - 20, 12, s.disk ? amount(s.diskFree) + " available" : "Disk usage N/A",
               t.accent);
        c.bar({r.x + r.w * .5f, r.y + r.h - 13, r.w * .5f - 9, 4},
              s.disk ? 1. - double(s.diskFree) / s.disk : 0);
    }
    c.d->PopClipRect();
}

} // namespace sci
