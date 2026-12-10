#include "stats.h"
#ifdef _WIN32
#include <windows.h>
#endif
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace sci {
std::string chassisName(unsigned code) {
    static const char *names[] = {
        "N/A",           "Other",       "N/A",         "Desktop",     "Low-profile desktop",
        "Pizza box",     "Mini tower",  "Tower",       "Portable",    "Laptop",
        "Notebook",      "Handheld",    "Dock",        "All-in-one",  "Subnotebook",
        "Space-saving",  "Lunch box",   "Server",      "Expansion",   "Subchassis",
        "Bus expansion", "Peripheral",  "RAID",        "Rack mount",  "Sealed PC",
        "Multi-system",  "CompactPCI",  "AdvancedTCA", "Blade",       "Blade enclosure",
        "Tablet",        "Convertible", "Detachable",  "IoT gateway", "Embedded PC",
        "Mini PC",       "Stick PC"};
    return code < std::size(names) ? names[code] : "N/A";
}
std::vector<double> cpuPercent(const std::vector<Tick> &now) {
    static thread_local std::vector<Tick> prev;
    std::vector<double> result(now.size(), -1);
    for (size_t i = 0; i < std::min(prev.size(), now.size()); ++i)
        if (now[i].total > prev[i].total && now[i].busy >= prev[i].busy)
            result[i] =
                std::min(100., 100. * (now[i].busy - prev[i].busy) / (now[i].total - prev[i].total));
    prev = now;
    return result;
}
struct Monitor::Worker {
    std::mutex mutex;
    std::condition_variable changed;
    bool stop = false, refresh = true;
    int pid = 0;
    double interval = 1;
    std::filesystem::path fallback;
    std::shared_ptr<const Snapshot> published = std::make_shared<Snapshot>();
    std::function<void()> wake;
    std::thread thread;
    explicit Worker(std::function<void()> fn) : wake(std::move(fn)), thread([this] { run(); }) {}
    void run() {
        using Clock = std::chrono::steady_clock;
        auto last = Clock::now();
        std::unordered_map<int, double> previous;
        std::unique_lock lock(mutex);
        while (!stop) {
            auto path = fallback;
            auto current = pid;
            refresh = false;
            auto old = published;
            lock.unlock();
            auto s = std::make_shared<Snapshot>();
            s->pid = current;
            try {
                sampleOS(*s, current);
            } catch (const std::filesystem::filesystem_error &e) {
                s->fileError = e.code().message();
            }
            auto now = Clock::now();
            double dt = std::chrono::duration<double>(now - last).count();
            last = now;
            if (!s->interfaceName.empty() && s->interfaceName == old->interfaceName && dt > 0) {
                if (s->rx >= old->rx)
                    s->rxRate = (s->rx - old->rx) / dt;
                if (s->tx >= old->tx)
                    s->txRate = (s->tx - old->tx) / dt;
            }
            std::unordered_map<int, double> next;
            for (auto &p : s->processes) {
                auto it = previous.find(p.pid);
                if (it != previous.end() && p.seconds >= it->second && it->second >= 0 && dt > 0)
                    p.cpu = 100 * (p.seconds - it->second) / dt;
                next[p.pid] = p.seconds;
            }
            previous.swap(next);
            std::sort(s->processes.begin(), s->processes.end(), [](auto &a, auto &b) {
                return a.cpu == b.cpu ? a.resident > b.resident : a.cpu > b.cpu;
            });
            if (s->cwd.empty())
                s->cwd = path;
            if (!s->cwd.empty()) {
                std::error_code ec;
                auto space = std::filesystem::space(s->cwd, ec);
                if (!ec) {
                    s->disk = space.capacity;
                    s->diskFree = space.available;
                }
                s->modified = std::filesystem::last_write_time(s->cwd, ec);
                if (!ec && old->cwd == s->cwd && old->modified == s->modified && old->fileError.empty()) {
                    s->entries = old->entries;
                } else {
                    auto entries = std::make_shared<std::vector<Entry>>();
                    std::filesystem::directory_iterator it(s->cwd, ec), end;
                    if (s->cwd.has_parent_path() && s->cwd.parent_path() != s->cwd)
                        entries->push_back({s->cwd.parent_path(), "..", "DIR", true});
                    for (; !ec && it != end; it.increment(ec)) {
                        auto name = it->path().filename().u8string();
                        std::string label(name.begin(), name.end());
                        std::error_code e;
                        bool dir = it->is_directory(e), link = it->is_symlink(e);
                        bool hidden = label.starts_with('.');
#ifdef _WIN32
                        auto attributes = GetFileAttributesW(it->path().c_str());
                        hidden |=
                            attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN);
#endif
                        auto type = link ? "LINK" : hidden ? "HIDDEN" : dir ? "DIR" : "FILE";
                        entries->push_back({it->path(), label, type, dir});
                    }
                    if (ec)
                        s->fileError = ec.message();
                    std::sort(entries->begin(), entries->end(), [](auto &a, auto &b) {
                        return a.directory == b.directory ? a.name < b.name : a.directory > b.directory;
                    });
                    s->entries = std::move(entries);
                }
            }
            lock.lock();
            published = std::move(s);
            wake();
            changed.wait_for(lock, std::chrono::duration<double>(interval),
                             [&] { return stop || refresh; });
        }
    }
};
Monitor::Monitor(std::function<void()> wake) : worker(std::make_unique<Worker>(std::move(wake))) {}
Monitor::~Monitor() {
    {
        std::lock_guard lock(worker->mutex);
        worker->stop = true;
    }
    worker->changed.notify_one();
    worker->thread.join();
}
void Monitor::watch(int pid, const std::filesystem::path &path, double interval) {
    std::lock_guard lock(worker->mutex);
    if (pid == worker->pid && path == worker->fallback && interval == worker->interval)
        return;
    worker->pid = pid;
    worker->fallback = path;
    worker->interval = interval;
    worker->refresh = true;
    worker->changed.notify_one();
}
std::shared_ptr<const Snapshot> Monitor::latest() {
    std::lock_guard lock(worker->mutex);
    return worker->published;
}
} // namespace sci
