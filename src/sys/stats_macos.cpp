#include "stats.h"
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/ps/IOPSKeys.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <net/if.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <ctime>
#include <unordered_map>

namespace sci {
static std::string sysString(const char *key) {
    char buf[256]{};
    size_t len = sizeof(buf);
    return sysctlbyname(key, buf, &len, nullptr, 0) == 0 ? buf : "N/A";
}
static std::string powerSource() {
    std::string power = "N/A";
    if (auto info = IOPSCopyPowerSourcesInfo()) {
        auto source = IOPSGetProvidingPowerSourceType(info);
        if (source)
            power = CFEqual(source, CFSTR(kIOPSACPowerValue)) ? "AC" : "Battery";
        if (auto list = IOPSCopyPowerSourcesList(info)) {
            if (CFArrayGetCount(list) > 0) {
                auto desc = IOPSGetPowerSourceDescription(info, CFArrayGetValueAtIndex(list, 0));
                if (desc) {
                    auto cap = static_cast<CFNumberRef>(
                        CFDictionaryGetValue(desc, CFSTR(kIOPSCurrentCapacityKey)));
                    auto max =
                        static_cast<CFNumberRef>(CFDictionaryGetValue(desc, CFSTR(kIOPSMaxCapacityKey)));
                    int a = 0, b = 0;
                    if (cap && max && CFNumberGetValue(cap, kCFNumberIntType, &a) &&
                        CFNumberGetValue(max, kCFNumberIntType, &b) && b)
                        power += " " + std::to_string(100 * a / b) + "%";
                }
            }
            CFRelease(list);
        }
        CFRelease(info);
    }
    return power;
}
void sampleOS(Snapshot &s, int pid) {
    static const std::string model = sysString("hw.model"),
                             os = "macOS " + sysString("kern.osproductversion");
    s.os = os;
    s.vendor = "Apple";
    s.model = model;
    if (model.starts_with("MacBook"))
        s.chassis = "Notebook";
    else if (model.starts_with("Macmini") || model.starts_with("iMac") || model.starts_with("MacPro") ||
             model.starts_with("MacStudio"))
        s.chassis = "Desktop";
    timeval boot{};
    size_t bytes = sizeof(boot);
    if (!sysctlbyname("kern.boottime", &boot, &bytes, nullptr, 0))
        s.uptime = time(nullptr) - boot.tv_sec;
    else {
        mach_timebase_info_data_t scale{};
        if (mach_timebase_info(&scale) == KERN_SUCCESS)
            s.uptime = static_cast<int64_t>(mach_continuous_time() * 1e-9 * scale.numer / scale.denom);
    }
    auto host = mach_host_self();
    natural_t count = 0;
    processor_info_array_t data = nullptr;
    mach_msg_type_number_t length = 0;
    if (host_processor_info(host, PROCESSOR_CPU_LOAD_INFO, &count, &data, &length) == KERN_SUCCESS) {
        std::vector<Tick> ticks;
        for (unsigned i = 0; i < count; ++i) {
            auto *t = reinterpret_cast<processor_cpu_load_info_t>(data)[i].cpu_ticks;
            Bytes busy = Bytes(t[CPU_STATE_USER]) + t[CPU_STATE_SYSTEM] + t[CPU_STATE_NICE];
            ticks.push_back({busy, busy + t[CPU_STATE_IDLE]});
        }
        s.cores = cpuPercent(ticks);
        vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(data), length * sizeof(integer_t));
    }
    bytes = sizeof(s.ram);
    sysctlbyname("hw.memsize", &s.ram, &bytes, nullptr, 0);
    vm_statistics64_data_t vm{};
    length = HOST_VM_INFO64_COUNT;
    if (host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &length) ==
        KERN_SUCCESS)
        s.used = std::min(s.ram, Bytes(vm.active_count + vm.wire_count + vm.compressor_page_count) *
                                     vm_kernel_page_size);
    mach_port_deallocate(mach_task_self(), host);
    xsw_usage swap{};
    bytes = sizeof(swap);
    if (!sysctlbyname("vm.swapusage", &swap, &bytes, nullptr, 0)) {
        s.swapKnown = true;
        s.swap = swap.xsu_total;
        s.swapUsed = swap.xsu_used;
    }
    int n = proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0) / int(sizeof(int));
    std::vector<int> ids(n + 128);
    n = proc_listpids(PROC_ALL_PIDS, 0, ids.data(), int(ids.size() * sizeof(int))) / int(sizeof(int));
    static thread_local std::unordered_map<int, std::string> restrictedNames;
    static thread_local std::string power;
    static thread_local std::chrono::steady_clock::time_point nextRefresh;
    auto now = std::chrono::steady_clock::now();
    if (now >= nextRefresh) {
        restrictedNames.clear();
        power = powerSource();
        nextRefresh = now + std::chrono::seconds(5);
    }
    s.processes.reserve(std::max(0, n));
    for (int i = 0; i < n; ++i) {
        if (!ids[i])
            continue;
        proc_taskallinfo info{};
        if (proc_pidinfo(ids[i], PROC_PIDTASKALLINFO, 0, &info, sizeof(info)) == sizeof(info))
            s.processes.push_back({ids[i], info.pbsd.pbi_name[0] ? info.pbsd.pbi_name : info.pbsd.pbi_comm,
                                   (info.ptinfo.pti_total_user + info.ptinfo.pti_total_system) * 1e-9, -1,
                                   info.ptinfo.pti_resident_size});
        else {
            auto [it, added] = restrictedNames.try_emplace(ids[i]);
            if (added) {
                char name[256]{};
                proc_name(ids[i], name, sizeof(name));
                it->second = *name ? name : "N/A";
            }
            s.processes.push_back({ids[i], it->second});
        }
    }
    proc_vnodepathinfo vnode{};
    if (pid > 0 && proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &vnode, sizeof(vnode)) == sizeof(vnode))
        s.cwd = vnode.pvi_cdir.vip_path;
    ifaddrs *list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (auto *p = list; p; p = p->ifa_next)
            if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET && (p->ifa_flags & IFF_UP) &&
                !(p->ifa_flags & IFF_LOOPBACK)) {
                char ip[INET_ADDRSTRLEN]{};
                if (inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in *>(p->ifa_addr)->sin_addr, ip,
                              sizeof(ip))) {
                    s.interfaceName = p->ifa_name;
                    s.ip = ip;
                    break;
                }
            }
        for (auto *p = list; p; p = p->ifa_next)
            if (s.interfaceName == p->ifa_name && p->ifa_addr && p->ifa_addr->sa_family == AF_LINK &&
                p->ifa_data) {
                auto *d = static_cast<if_data *>(p->ifa_data);
                s.rx = d->ifi_ibytes;
                s.tx = d->ifi_obytes;
                break;
            }
        freeifaddrs(list);
    }
    s.power = power;
}
} // namespace sci
