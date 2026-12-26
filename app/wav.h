#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace typevoice {

bool read_wav(const std::filesystem::path& path, std::vector<int16_t>& pcm, std::string& error);

// One private WAV per history ID. Never accept paths from the web view.
bool save_recording(const std::string& id, const std::vector<int16_t>& pcm);
bool remove_recording(const std::string& id);
int recording_seconds(const std::string& id);
bool play_recording(const std::string& id, const std::atomic<unsigned>& generation, unsigned token);

} // namespace typevoice
