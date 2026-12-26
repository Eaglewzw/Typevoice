#pragma once
#include <windows.h>
#include <optional>
#include <string>

namespace typevoice {
struct ProcessUsage {
    DWORD pid = 0;
    std::optional<ULONGLONG> working_set, dedicated, shared;
};

struct ModelUsage {
    ProcessUsage asr, polish;
    std::wstring json() const;
};

ModelUsage sample_models(DWORD asr, DWORD polish);
}
