#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include <functional>

namespace sci {
using Bytes = std::uint64_t;
struct Process {
    int pid;
    std::string name;
    double seconds = -1, cpu = -1;
    Bytes resident = 0;
};
struct Entry {
    std::filesystem::path path;
    std::string name, type;
    bool directory;
};
struct Snapshot {
    std::string os = "N/A", vendor = "N/A", model = "N/A", chassis = "N/A", power = "N/A", interfaceName, ip;
    std::int64_t uptime = -1;
    double temperature = -1, load = -1;
    bool swapKnown = false;
    Bytes ram = 0, used = 0, swap = 0, swapUsed = 0, rx = 0, tx = 0;
    std::vector<double> cores;
    std::vector<Process> processes;
    std::filesystem::path cwd;
    std::shared_ptr<const std::vector<Entry>> entries = std::make_shared<std::vector<Entry>>();
    std::filesystem::file_time_type modified;
    std::string fileError;
    Bytes disk = 0, diskFree = 0;
    double rxRate = 0, txRate = 0;
    int pid = 0;
};
struct Tick {
    Bytes busy, total;
};
std::vector<double> cpuPercent(const std::vector<Tick> &ticks);
std::string chassisName(unsigned code);
void sampleOS(Snapshot &, int pid);
class Monitor {
  public:
    explicit Monitor(std::function<void()> wake);
    ~Monitor();
    void watch(int pid, const std::filesystem::path &fallback, double seconds);
    std::shared_ptr<const Snapshot> latest();

  private:
    struct Worker;
    std::unique_ptr<Worker> worker;
};
} // namespace sci
