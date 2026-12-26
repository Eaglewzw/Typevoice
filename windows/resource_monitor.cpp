#include "resource_monitor.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <string_view>
#include <vector>

namespace typevoice {
namespace {
void working_set(ProcessUsage& usage) {
    if (!usage.pid) return;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, usage.pid);
    if (!process) return;
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(process, &counters, sizeof(counters)))
        usage.working_set = counters.WorkingSetSize;
    CloseHandle(process);
}

using Metric = std::optional<ULONGLONG> ProcessUsage::*;

// An engine can have several adapter instances. Match the whole PID field,
// sum its adapters, and leave unavailable counters null rather than reporting 0.
void read_gpu(PDH_HCOUNTER counter, ModelUsage& models, Metric metric) {
    if (!counter) return;
    DWORD bytes = 0, count = 0;
    constexpr DWORD format = PDH_FMT_LARGE | PDH_FMT_NOSCALE;
    if (PdhGetFormattedCounterArrayW(counter, format, &bytes, &count, nullptr) != PDH_MORE_DATA) return;
    std::vector<PDH_FMT_COUNTERVALUE_ITEM_W> items((bytes + sizeof(PDH_FMT_COUNTERVALUE_ITEM_W) - 1)
                                                / sizeof(PDH_FMT_COUNTERVALUE_ITEM_W));
    if (PdhGetFormattedCounterArrayW(counter, format, &bytes, &count, items.data()) != ERROR_SUCCESS) return;
    for (auto* target : {&models.asr, &models.polish}) {
        if (!target->pid) continue;
        auto prefix = L"pid_" + std::to_wstring(target->pid) + L"_";
        for (DWORD i = 0; i < count; ++i) {
            const auto& item = items[i];
            const auto& value = item.FmtValue;
            if (!item.szName || !std::wstring_view(item.szName).starts_with(prefix)) continue;
            if (value.CStatus != PDH_CSTATUS_VALID_DATA && value.CStatus != PDH_CSTATUS_NEW_DATA) continue;
            if (value.largeValue < 0) continue;
            auto& total = target->*metric;
            total = total.value_or(0) + value.largeValue;
        }
    }
}

struct Query {
    PDH_HQUERY handle = nullptr;
    ~Query() { if (handle) PdhCloseQuery(handle); }
};
} // namespace

ModelUsage sample_models(DWORD asr, DWORD polish) {
    ModelUsage models{{asr}, {polish}};
    working_set(models.asr);
    working_set(models.polish);
    Query query;
    if ((!asr && !polish) || PdhOpenQueryW(nullptr, 0, &query.handle) != ERROR_SUCCESS) return models;
    PDH_HCOUNTER dedicated = nullptr, shared = nullptr;
    PdhAddEnglishCounterW(query.handle, L"\\GPU Process Memory(*)\\Dedicated Usage", 0, &dedicated);
    PdhAddEnglishCounterW(query.handle, L"\\GPU Process Memory(*)\\Shared Usage", 0, &shared);
    if (PdhCollectQueryData(query.handle) == ERROR_SUCCESS) {
        read_gpu(dedicated, models, &ProcessUsage::dedicated);
        read_gpu(shared, models, &ProcessUsage::shared);
    }
    return models;
}

std::wstring ModelUsage::json() const {
    auto row = [](const ProcessUsage& p) {
        auto number = [](auto value) { return value ? std::to_wstring(*value) : L"null"; };
        return L"{\"pid\":" + std::to_wstring(p.pid) + L",\"ram\":" + number(p.working_set)
             + L",\"vram\":" + number(p.dedicated) + L",\"shared\":" + number(p.shared) + L"}";
    };
    return L"{\"resources\":[" + row(asr) + L"," + row(polish) + L"]}";
}
} // namespace typevoice
