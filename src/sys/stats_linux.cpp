#include "stats.h"
#include <algorithm>
#include <cstdlib>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <fstream>
#include <sstream>

namespace sci {
static std::string first(const std::filesystem::path &p) {
    std::ifstream f(p);
    std::string line;
    std::getline(f, line);
    return line.empty() ? "N/A" : line;
}
void sampleOS(Snapshot &s, int pid) {
    namespace fs = std::filesystem;
    utsname os{};
    if (!uname(&os))
        s.os = std::string(os.sysname) + " " + os.release;
    s.vendor = first("/sys/class/dmi/id/sys_vendor");
    s.model = first("/sys/class/dmi/id/product_name");
    s.chassis = chassisName(std::strtoul(first("/sys/class/dmi/id/chassis_type").c_str(), nullptr, 10));
    double up;
    if (std::ifstream("/proc/uptime") >> up)
        s.uptime = static_cast<int64_t>(up);
    std::ifstream("/proc/loadavg") >> s.load;
    std::string line, key;
    std::vector<Tick> ticks;
    std::ifstream stat("/proc/stat");
    while (std::getline(stat, line) && line.starts_with("cpu")) {
        std::istringstream in(line);
        in >> key;
        if (key == "cpu")
            continue;
        Bytes vals[8]{};
        Bytes total = 0;
        for (auto &v : vals) {
            in >> v;
            total += v;
        }
        ticks.push_back({total - vals[3] - vals[4], total});
    }
    s.cores = cpuPercent(ticks);
    std::ifstream mem("/proc/meminfo");
    Bytes avail = 0, swapFree = 0;
    while (std::getline(mem, line)) {
        std::istringstream in(line);
        Bytes val;
        if (!(in >> key >> val))
            continue;
        val *= 1024;
        if (key == "MemTotal:")
            s.ram = val;
        else if (key == "MemAvailable:")
            avail = val;
        else if (key == "SwapTotal:") {
            s.swap = val;
            s.swapKnown = true;
        } else if (key == "SwapFree:")
            swapFree = val;
    }
    s.used = s.ram - std::min(s.ram, avail);
    s.swapUsed = s.swap - std::min(s.swap, swapFree);
    std::error_code ec;
    if (pid > 0)
        s.cwd = fs::read_symlink("/proc/" + std::to_string(pid) + "/cwd", ec);
    long hz = sysconf(_SC_CLK_TCK), page = sysconf(_SC_PAGESIZE);
    for (auto &e : fs::directory_iterator("/proc", ec)) {
        auto name = e.path().filename().string();
        if (name.find_first_not_of("0123456789") != std::string::npos)
            continue;
        auto data = first(e.path() / "stat");
        auto a = data.find('('), b = data.rfind(')');
        if (a == std::string::npos || b == std::string::npos)
            continue;
        std::istringstream in(data.substr(b + 1));
        std::string field;
        double cpu = 0;
        Bytes rss = 0;
        for (int i = 3; i <= 24 && in >> field; ++i) {
            if (i == 14 || i == 15)
                cpu += std::strtod(field.c_str(), nullptr);
            if (i == 24)
                rss = std::strtoull(field.c_str(), nullptr, 10) * page;
        }
        s.processes.push_back({std::stoi(name), data.substr(a + 1, b - a - 1), cpu / hz, -1, rss});
    }
    ifaddrs *list = nullptr;
    if (!getifaddrs(&list)) {
        for (auto *p = list; p; p = p->ifa_next)
            if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET && (p->ifa_flags & IFF_UP) &&
                !(p->ifa_flags & IFF_LOOPBACK)) {
                char ip[INET_ADDRSTRLEN]{};
                inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in *>(p->ifa_addr)->sin_addr, ip, sizeof(ip));
                s.interfaceName = p->ifa_name;
                s.ip = ip;
                break;
            }
        freeifaddrs(list);
    }
    std::ifstream net("/proc/net/dev");
    while (std::getline(net, line)) {
        auto pos = line.find(':');
        if (pos == std::string::npos)
            continue;
        std::istringstream name(line.substr(0, pos));
        name >> key;
        if (key != s.interfaceName)
            continue;
        std::istringstream in(line.substr(pos + 1));
        in >> s.rx;
        Bytes other;
        for (int i = 0; i < 7; ++i)
            in >> other;
        in >> s.tx;
    }
    for (auto &e : fs::directory_iterator("/sys/class/power_supply", ec))
        if (first(e.path() / "type") == "Battery") {
            s.power = first(e.path() / "status") + " " + first(e.path() / "capacity") + "%";
            break;
        }
    for (auto &e : fs::directory_iterator("/sys/class/thermal", ec)) {
        auto type = first(e.path() / "type");
        if (type == "x86_pkg_temp" || type.starts_with("cpu")) {
            double t;
            if (std::ifstream(e.path() / "temp") >> t)
                s.temperature = t / 1000.;
            break;
        }
    }
}
} // namespace sci
