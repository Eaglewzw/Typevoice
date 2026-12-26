#include "wav.h"
#include "typevoice_core.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <gio/gio.h>
#include <pulse/simple.h>
#include "../common/correction_memory.h"

namespace typevoice {

namespace {

// WAV and Linux x64 both use little endian. Chunks need not be aligned.
template <typename T> T read_le(const char* bytes) {
    T value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

} // namespace

static bool decode_wav(std::istream& file, std::vector<int16_t>& pcm, std::string& error,
                       pa_sample_spec* native = nullptr) {
    pcm.clear();
    file.seekg(0, std::ios::end);
    error = "WAV 文件不完整或格式错误。";
    const auto length = file.tellg();
    char header[12];
    if (!file.seekg(0).read(header, 12) || std::memcmp(header, "RIFF", 4) ||
        std::memcmp(header + 8, "WAVE", 4))
        return false;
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
            constexpr unsigned char pcm_guid[] = {1, 0, 0, 0, 0, 0, 16, 0, 128, 0, 0, 170, 0, 56, 155, 113};
            const bool extended_pcm = tag == 0xfffe && size >= 40 && read_le<uint16_t>(fmt + 16) >= 22 &&
                                      read_le<uint16_t>(fmt + 18) == 16 &&
                                      !std::memcmp(fmt + 24, pcm_guid, sizeof(pcm_guid));
            if ((tag != 1 && !extended_pcm) || read_le<uint16_t>(fmt + 14) != 16 ||
                (channels != 1 && channels != 2) || rate < 8000 || rate > 96000) {
                error = "请选择 16 位 PCM WAV 文件，单声道或双声道，采样率 8–96 kHz。";
                return false;
            }
            if (read_le<uint16_t>(fmt + 12) != 2 * channels) return false;
        } else if (!std::memcmp(header, "data", 4)) {
            offset = pos;
            bytes = size;
        }
        if (offset && rate) break;
        pos += size + int64_t(size & 1); // RIFF chunks include padding after odd sizes.
    }
    if (!rate || !bytes || bytes % (2 * channels)) return false;
    const size_t frames = bytes / (2 * channels);
    if (frames > rate * kMaxRecordSec) {
        error = "音频超过 180 秒，请分段后再试。";
        return false;
    }

    std::vector<int16_t> input(bytes / 2);
    if (!file.seekg(offset).read(reinterpret_cast<char*>(input.data()), bytes)) return false;
    if (native) {
        *native = {PA_SAMPLE_S16LE, rate, static_cast<uint8_t>(channels)};
        pcm = std::move(input);
        return true;
    }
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
        pcm[i] = static_cast<int16_t>((sum(frame) * (kSampleRate - w) + next * w) / (channels * kSampleRate));
    }
    error.clear();
    return true;
}

static bool from_resource(const char* path, std::vector<int16_t>& pcm, std::string& error,
                          pa_sample_spec* native = nullptr) {
    auto* bytes = g_resources_lookup_data(path, G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    if (!bytes) return false;
    gsize length = 0;
    auto* data = static_cast<const char*>(g_bytes_get_data(bytes, &length));
    std::istringstream input(std::string(data, length));
    g_bytes_unref(bytes);
    return decode_wav(input, pcm, error, native);
}

bool read_wav(const std::filesystem::path& path, std::vector<int16_t>& pcm, std::string& error) {
    if (path.empty()) return from_resource("/typevoice/samples/asr_zh.wav", pcm, error);
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "无法打开音频文件，请检查路径和读取权限。";
        return false;
    }
    return decode_wav(input, pcm, error);
}

std::vector<std::string> sound_themes() {
    namespace fs = std::filesystem;
    std::vector<std::string> names{""};
    std::error_code ec;
    fs::directory_iterator it(data_directory() / "sounds", ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        auto path = it->path();
        std::error_code err;
        if (fs::is_regular_file(path / "start.wav", err) && fs::is_regular_file(path / "stop.wav", err))
            names.push_back(path.filename().string());
    }
    std::sort(names.begin() + 1, names.end());
    return names;
}

void play_sound_cue(SoundCue cue, const std::string& theme) {
    std::thread([cue, theme] {
        const bool start = cue == SoundCue::Start;
        std::vector<int16_t> pcm;
        pa_sample_spec spec{};
        std::string error;
        if (!theme.empty() && theme.find('/') == std::string::npos && theme != ".." && theme != ".") {
            std::ifstream input(data_directory() / "sounds" / theme / (start ? "start.wav" : "stop.wav"),
                                std::ios::binary);
            if (input) decode_wav(input, pcm, error, &spec);
        }
        if (pcm.empty() &&
            !from_resource(start ? "/typevoice/sounds/start.wav" : "/typevoice/sounds/stop.wav", pcm, error,
                           &spec))
            return;
        auto* audio = pa_simple_new(nullptr, "Typevoice", PA_STREAM_PLAYBACK, nullptr, "cue", &spec, nullptr,
                                    nullptr, nullptr);
        if (!audio) return;
        pa_simple_write(audio, pcm.data(), pcm.size() * sizeof(int16_t), nullptr);
        pa_simple_drain(audio, nullptr);
        pa_simple_free(audio);
    }).detach();
}

} // namespace typevoice
