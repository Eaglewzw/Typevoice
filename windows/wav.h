#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace typevoice {

bool read_wav(const std::filesystem::path& path, std::vector<int16_t>& pcm, std::wstring& error);

}  // namespace typevoice
