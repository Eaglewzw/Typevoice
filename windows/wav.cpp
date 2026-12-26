#include "wav.h"
#include "../app/typevoice_core.h"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace typevoice {

namespace {

// WAV and Windows x64 both use little endian. Chunks need not be aligned.
template <typename T>
T read_le(const char* bytes) {
    T value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

}  // namespace

bool read_wav(const std::filesystem::path& path, std::vector<int16_t>& pcm, std::wstring& error) {
    pcm.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        error = L"无法打开音频文件，请检查路径和读取权限。";
        return false;
    }

    error = L"WAV 文件不完整或格式错误。";
    const auto length = file.tellg();
    char header[12];
    if (!file.seekg(0).read(header, 12) || std::memcmp(header, "RIFF", 4) ||
        std::memcmp(header + 8, "WAVE", 4)) return false;
    const int64_t end = 8LL + read_le<uint32_t>(header + 4);
    if (end > length) return false;

    uint32_t rate = 0, bytes = 0;
    uint16_t channels = 0;
    int64_t offset = 0;
    for (int64_t pos = 12; pos + 8 <= end;) {
        if (!file.seekg(pos).read(header, 8)) return false;
        const auto size = read_le<uint32_t>(header + 4);
        pos += 8;
        if (pos + size > end) return false;
        if (!std::memcmp(header, "fmt ", 4)) {
            char fmt[40]{};
            if (size < 16 || !file.read(fmt, (std::min)(size, 40u))) return false;
            const auto tag = read_le<uint16_t>(fmt);
            channels = read_le<uint16_t>(fmt + 2);
            rate = read_le<uint32_t>(fmt + 4);
            // WAVE_FORMAT_EXTENSIBLE stores the PCM subtype as a GUID.
            constexpr unsigned char pcm_guid[] = {1,0,0,0,0,0,16,0,128,0,0,170,0,56,155,113};
            const bool extended_pcm = tag == 0xfffe && size >= 40 &&
                read_le<uint16_t>(fmt + 16) >= 22 && read_le<uint16_t>(fmt + 18) == 16 &&
                !std::memcmp(fmt + 24, pcm_guid, sizeof(pcm_guid));
            if ((tag != 1 && !extended_pcm) || read_le<uint16_t>(fmt + 14) != 16 ||
                (channels != 1 && channels != 2) || rate < 8000 || rate > 96000) {
                error = L"请选择 16 位 PCM WAV 文件，单声道或双声道，采样率 8–96 kHz。";
                return false;
            }
            if (read_le<uint16_t>(fmt + 12) != 2 * channels) return false;
        } else if (!std::memcmp(header, "data", 4)) {
            offset = pos;
            bytes = size;
        }
        if (offset && rate) break;
        pos += size + int64_t(size & 1);  // RIFF chunks include padding after odd sizes.
    }
    if (!rate || !bytes || bytes % (2 * channels)) return false;
    const size_t frames = bytes / (2 * channels);
    if (frames > rate * kMaxRecordSec) {
        error = L"音频超过 180 秒，请分段后再试。";
        return false;
    }

    std::vector<int16_t> input(bytes / 2);
    if (!file.seekg(offset).read(reinterpret_cast<char*>(input.data()), bytes)) return false;
    auto sum = [&](size_t frame) {
        const size_t i = frame * channels;
        return input[i] + (channels == 2 ? input[i + 1] : 0);
    };
    // Integer phase avoids drift. Clamp the last interpolation pair to the file.
    const size_t count = (frames * kSampleRate + rate / 2) / rate;
    if (!count) return false;
    pcm.resize(count);
    for (size_t i = 0; i < count; ++i) {
        const size_t frame = i * rate / kSampleRate;
        const int w = static_cast<int>(i * rate % kSampleRate);
        const int next = sum((std::min)(frame + 1, frames - 1));
        pcm[i] = static_cast<int16_t>((sum(frame) * (kSampleRate - w) + next * w) /
                                      (channels * kSampleRate));
    }
    error.clear();
    return true;
}

}  // namespace typevoice
