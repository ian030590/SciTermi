#include "stats.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwchar>
#include <map>

namespace sci {
namespace {
std::string narrow(const wchar_t *value) {
    auto v = std::filesystem::path(value).u8string();
    return {v.begin(), v.end()};
}
double seconds(FILETIME t) { return ((Bytes(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 1e-7; }
struct Counters {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    bool multipleGroups = GetActiveProcessorGroupCount() > 1;
    Counters() {
        auto path = multipleGroups ? L"\\Processor Information(*)\\% Processor Time"
                                   : L"\\Processor(*)\\% Processor Time";
        if (PdhOpenQueryW(nullptr, 0, &query) == ERROR_SUCCESS &&
            PdhAddEnglishCounterW(query, path, 0, &counter) == ERROR_SUCCESS)
            PdhCollectQueryData(query);
    }
    ~Counters() {
        if (query)
            PdhCloseQuery(query);
    }
    std::vector<double> read() {
        std::vector<double> result;
        if (!counter || PdhCollectQueryData(query) != ERROR_SUCCESS)
            return result;
        DWORD size = 0, count = 0;
        if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, nullptr) != PDH_MORE_DATA)
            return result;
        std::vector<BYTE> buf(size);
        auto *items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(buf.data());
        if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, items) != ERROR_SUCCESS)
            return result;
        std::map<std::pair<unsigned long, unsigned long>, double> byInstance;
        for (DWORD i = 0; i < count; ++i) {
            auto &item = items[i];
            wchar_t *end;
            auto core = std::wcstoul(item.szName, &end, 10);
            if (end == item.szName)
                continue;
            unsigned long node = 0;
            if (multipleGroups && *end == L',') {
                node = core;
                auto number = end + 1;
                core = std::wcstoul(number, &end, 10);
                if (end == number)
                    continue;
            }
            if (*end != L'\0')
                continue;
            auto status = item.FmtValue.CStatus;
            byInstance[{node, core}] = status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA
                                           ? item.FmtValue.doubleValue : -1.;
        }
        for (const auto &item : byInstance)
            result.push_back(item.second);
        return result;
    }
};
std::string chassis() {
    // RawSMBIOSData begins with four version bytes and a DWORD table length.
    constexpr DWORD signature = 0x52534d42;
    auto size = GetSystemFirmwareTable(signature, 0, nullptr, 0);
    if (size <= 8 || size > 16 * 1024 * 1024)
        return "N/A";
    std::vector<BYTE> table(size);
    if (GetSystemFirmwareTable(signature, 0, table.data(), size) != size)
        return "N/A";
    for (size_t i = 8; i + 4 <= size;) {
        size_t length = table[i + 1];
        if (length < 4 || length > size - i)
            break;
        if (table[i] == 3 && length > 5)
            return chassisName(table[i + 5] & 127);
        i += length;
        while (i + 1 < size && (table[i] || table[i + 1]))
            ++i;
        i += 2;
    }
    return "N/A";
}
std::string bios(const wchar_t *field) {
    wchar_t data[256]{};
    DWORD size = sizeof(data);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", field, RRF_RT_REG_SZ,
                     nullptr, data, &size) != ERROR_SUCCESS)
        return "N/A";
    return narrow(data);
}
} // namespace
void sampleOS(Snapshot &s, int) {
    s.os = "Windows";
    s.uptime = GetTickCount64() / 1000;
    static const auto vendor = bios(L"SystemManufacturer"), model = bios(L"SystemProductName");
    s.vendor = vendor;
    s.model = model;
    static const auto enclosure = chassis();
    s.chassis = enclosure;
    static thread_local Counters counters;
    s.cores = counters.read();
    FILETIME idle, kernel, user;
    if (s.cores.empty() && !counters.multipleGroups && GetSystemTimes(&idle, &kernel, &user)) {
        auto ticks = [](FILETIME f) { return (Bytes(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
        Bytes total = ticks(kernel) + ticks(user);
        s.cores = cpuPercent({{total - ticks(idle), total}});
    }
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (GlobalMemoryStatusEx(&m)) {
        s.ram = m.ullTotalPhys;
        s.used = s.ram - m.ullAvailPhys;
    }
    s.swapKnown = EnumPageFilesW(
                      [](void *context, PENUM_PAGE_FILE_INFORMATION info, LPCWSTR) -> BOOL {
                          auto &stats = *static_cast<Snapshot *>(context);
                          stats.swap += info->TotalSize;
                          stats.swapUsed += info->TotalInUse;
                          return TRUE;
                      },
                      &s) != FALSE;
    SYSTEM_INFO sys{};
    GetSystemInfo(&sys);
    s.swap *= sys.dwPageSize;
    s.swapUsed *= sys.dwPageSize;
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power)) {
        s.power = power.ACLineStatus == 1 ? "AC" : power.ACLineStatus == 0 ? "Battery" : "N/A";
        if (power.BatteryLifePercent <= 100)
            s.power += " " + std::to_string(power.BatteryLifePercent) + "%";
    }
    auto list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W e{};
        e.dwSize = sizeof(e);
        if (Process32FirstW(list, &e))
            do {
                Process p{int(e.th32ProcessID), narrow(e.szExeFile)};
                if (auto h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE,
                                         e.th32ProcessID)) {
                    FILETIME a, b, k, u;
                    if (GetProcessTimes(h, &a, &b, &k, &u))
                        p.seconds = seconds(k) + seconds(u);
                    PROCESS_MEMORY_COUNTERS memory{};
                    memory.cb = sizeof(memory);
                    if (GetProcessMemoryInfo(h, &memory, sizeof(memory)))
                        p.resident = memory.WorkingSetSize;
                    CloseHandle(h);
                }
                s.processes.push_back(std::move(p));
            } while (Process32NextW(list, &e));
        CloseHandle(list);
    }
    ULONG size = 16384;
    std::vector<BYTE> buf(size);
    auto adapters = [&] { return reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()); };
    ULONG status = GetAdaptersAddresses(AF_INET, 0, nullptr, adapters(), &size);
    if (status == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        status = GetAdaptersAddresses(AF_INET, 0, nullptr, adapters(), &size);
    }
    if (status != NO_ERROR)
        return;
    for (auto *a = adapters(); a; a = a->Next)
        if (a->OperStatus == IfOperStatusUp && a->IfType != IF_TYPE_SOFTWARE_LOOPBACK &&
            a->FirstUnicastAddress) {
            char ip[INET_ADDRSTRLEN]{};
            InetNtopA(
                AF_INET,
                &reinterpret_cast<sockaddr_in *>(a->FirstUnicastAddress->Address.lpSockaddr)->sin_addr, ip,
                sizeof(ip));
            s.interfaceName = narrow(a->FriendlyName);
            s.ip = ip;
            PMIB_IF_TABLE2 table = nullptr;
            if (GetIfTable2(&table) == NO_ERROR) {
                for (ULONG i = 0; i < table->NumEntries; ++i)
                    if (table->Table[i].InterfaceIndex == a->IfIndex) {
                        s.rx = table->Table[i].InOctets;
                        s.tx = table->Table[i].OutOctets;
                        break;
                    }
                FreeMibTable(table);
            }
            break;
        }
}
} // namespace sci
