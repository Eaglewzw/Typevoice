#pragma once

#include <cstdlib>
#include <filesystem>

namespace typevoice {

inline std::filesystem::path data_directory() {
    const wchar_t* base = _wgetenv(L"LOCALAPPDATA");
    return (base && *base ? std::filesystem::path(base) : std::filesystem::temp_directory_path()) / L"Typevoice";
}

}  // namespace typevoice
