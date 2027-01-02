#include "wav.h"
#include "typevoice_core.h"

#include <algorithm>
#include <sys/stat.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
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

namespace {
constexpr size_t kHeader = 44;
constexpr size_t kBytesPerSecond = kSampleRate * sizeof(int16_t);
std::mutex training_mutex;

std::filesystem::path recording_path(const std::string& id) {
    if (!std::getenv("HOME") || id.empty() || id.size() > 20 ||
        id.find_first_not_of("0123456789") != std::string::npos) return {};
    return data_directory() / "recordings" / (id + ".wav");
}

bool private_directory(const std::filesystem::path& dir) {
    struct stat st{};
    return lstat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid() &&
           (st.st_mode & 0077) == 0;
}

bool same_file(const std::filesystem::path& a, const std::filesystem::path& b) {
    struct stat src{}, dst{};
    return lstat(a.c_str(), &src) == 0 && lstat(b.c_str(), &dst) == 0 &&
           S_ISREG(src.st_mode) && src.st_dev == dst.st_dev && src.st_ino == dst.st_ino;
}

// Stage all exports before replacing any file. Readers always see
// complete JSON lines, even when a sync fails midway through the history.
class TrainingFile {
    std::filesystem::path path_;
    std::string temp_;
    FILE* file_ = nullptr;

public:
    explicit TrainingFile(const std::filesystem::path& path) : path_(path) {
        struct stat st{};
        if (lstat(path.c_str(), &st) == 0 ? !S_ISREG(st.st_mode) : errno != ENOENT) return;
        auto tmp = path.string() + ".XXXXXX";
        int fd = mkstemp(tmp.data());  // 0600
        if (fd < 0) return;
        temp_ = std::move(tmp);
        file_ = fdopen(fd, "w");
        if (!file_) close(fd);
    }
    TrainingFile(const TrainingFile&) = delete;
    TrainingFile& operator=(const TrainingFile&) = delete;
    ~TrainingFile() {
        if (file_) fclose(file_);
        if (!temp_.empty()) unlink(temp_.c_str());
    }
    bool append(const std::string& line) {
        return file_ && fwrite(line.data(), 1, line.size(), file_) == line.size();
    }
    bool finish() {
        if (!file_ || fflush(file_) || fsync(fileno(file_))) return false;
        int result = fclose(file_);
        file_ = nullptr;
        return result == 0;
    }
    bool publish() {
        // Opening history refreshes the training index. A read-only comparison
        // must not replace an already identical user file.
        struct stat old{}, staged{};
        if (lstat(path_.c_str(), &old) == 0 && S_ISREG(old.st_mode) &&
            lstat(temp_.c_str(), &staged) == 0 && old.st_size == staged.st_size &&
            old.st_uid == geteuid() && (old.st_mode & 0777) == 0600) {
            std::ifstream before(path_, std::ios::binary), after(temp_, std::ios::binary);
            using Iter = std::istreambuf_iterator<char>;
            if (before && after && std::equal(Iter(before), Iter{}, Iter(after), Iter{}))
                return true; // destructor removes the unused staging file
        }
        if (rename(temp_.c_str(), path_.c_str()) != 0) return false;
        temp_.clear();
        return true;
    }
};
} // namespace

std::filesystem::path training_directory() {
    const auto* configured = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
    const std::filesystem::path home = g_get_home_dir();
    std::filesystem::path documents = configured ? configured : "";
    if (!documents.is_absolute() || documents == home || documents == home / "")
        documents = home / "Documents";
    return documents / "Typevoice" / "训练数据";
}

bool save_recording(const std::string& id, const std::vector<int16_t>& pcm) {
    auto path = recording_path(id);
    if (path.empty() || pcm.empty() || pcm.size() > kSampleRate * kMaxRecordSec) return false;
    auto dir = path.parent_path();
    if (g_mkdir_with_parents(dir.c_str(), 0700) != 0 || !private_directory(dir)) return false;
    auto temp = path.string() + ".XXXXXX";
    int fd = mkstemp(temp.data()); // 0600
    if (fd < 0) return false;
    auto* f = fdopen(fd, "wb");
    bool ok = false;
    if (f) {
        // The desktop build targets little-endian Linux. Match the 16 kHz
        // mono PCM sent to ASR, including pauses before VAD segmentation.
        char header[kHeader] = {'R','I','F','F'};
        const uint32_t bytes = pcm.size() * sizeof(int16_t);
        auto put = [&](size_t i, uint32_t v) { std::memcpy(header+i, &v, 4); };
        put(4, 36+bytes);
        std::memcpy(header+8, "WAVEfmt ", 8);
        put(16, 16);
        header[20] = header[22] = 1;
        put(24, kSampleRate);
        put(28, kBytesPerSecond);
        header[32] = 2;
        header[34] = 16;
        std::memcpy(header+36, "data", 4);
        put(40, bytes);
        ok = fwrite(header, 1, sizeof(header), f) == sizeof(header) && fwrite(pcm.data(), 1, bytes, f) == bytes;
        ok = fclose(f) == 0 && ok;
    } else close(fd);
    // Publish only complete files and never overwrite a previous recording.
    ok = ok && link(temp.c_str(), path.c_str()) == 0;
    unlink(temp.c_str());
    return ok;
}

int recording_seconds(const std::string& id) {
    auto path = recording_path(id);
    struct stat st{};
    if (path.empty() || !private_directory(path.parent_path()) || lstat(path.c_str(), &st) ||
        !S_ISREG(st.st_mode) || st.st_size <= static_cast<off_t>(kHeader) ||
        st.st_size > static_cast<off_t>(kHeader + kBytesPerSecond * kMaxRecordSec)) return 0;
    return (st.st_size - kHeader + kBytesPerSecond - 1) / kBytesPerSecond;
}

bool remove_recording(const std::string& id) {
    std::lock_guard lock(training_mutex);
    auto path = recording_path(id);
    if (path.empty()) return true; // Older entries have no associated recording.
    if (access(path.parent_path().c_str(), F_OK) && errno == ENOENT) return true;
    if (!private_directory(path.parent_path())) return false;
    auto root = training_directory();
    auto clip = root / "audio" / path.filename();
    bool removed = true;
    if (private_directory(root) && private_directory(clip.parent_path()) && same_file(path, clip))
        removed = unlink(clip.c_str()) == 0 || errno == ENOENT;
    return (unlink(path.c_str()) == 0 || errno == ENOENT) && removed;
}

// Keep both model outputs immutable. Only the user can supply training targets.
bool write_training_data(const std::vector<HistoryEntry>& entries) {
    std::lock_guard lock(training_mutex);
    if (!std::getenv("HOME")) return false;
    const auto root = training_directory(), audio = root / "audio";
    for (const auto& dir : {root, audio})
        if (g_mkdir_with_parents(dir.c_str(), 0700) != 0 || !private_directory(dir)) return false;

    std::vector<Correction> edits;
    if (!correction_detail::load(edits)) return false;
    std::map<std::string, const Correction*> by_id;
    for (const auto& edit : edits) by_id.emplace(edit.id, &edit);

    TrainingFile manifest(root / "manifest.jsonl"), asr(root / "asr_sft.jsonl"), polish(root / "polish_sft.jsonl");
    std::set<std::string> seen;
    for (const auto& entry : entries) {
        if (entry.id.empty() || entry.raw_text.empty() || !seen.insert(entry.id).second) continue;
        const auto it = by_id.find(entry.id);
        const Correction* edit = it == by_id.end() ? nullptr : it->second;
        const bool mismatch = edit && edit->raw != entry.raw_text;
        if (mismatch) edit = nullptr;
        const auto& first = edit ? edit->polished : entry.text;
        // The memory checkbox controls retrieval only. Saving an unchanged
        // draft (e.g. to change that checkbox) is not a human correction.
        std::string target = "null";
        if (edit && edit->corrected != first) {
            target = "\"" + json_escape(edit->corrected) + "\"";
            if (!polish.append("{\"messages\":[{\"role\":\"user\",\"content\":\"" + json_escape(entry.raw_text)
                               + "\"},{\"role\":\"assistant\",\"content\":" + target + "}]}\n")) return false;
        }
        // The recording can still be transcribed if polishing failed or was turned off.
        if (!recording_seconds(entry.id)) continue;
        auto src = recording_path(entry.id);
        auto dst = audio / src.filename();
        // A real, portable directory tree without duplicating WAV data.
        // Never overwrite or follow an unrelated file at the target path.
        if (!same_file(src, dst) && link(src.c_str(), dst.c_str()) != 0) return false;
        const auto audio_field = "{\"audio\":\"audio/" + src.filename().string() + "\"";
        const auto& transcript = entry.asr_corrected_text;
        std::string confirmed = "null";
        if (transcript.find_first_not_of(" \r\n\t") != std::string::npos) {
            const auto& lang = entry.language;
            const bool known = !lang.empty() && g_ascii_isalpha(lang.front()) &&
                               std::all_of(lang.begin(), lang.end(), [](char c) { return g_ascii_isalpha(c) || c == ' '; });
            const auto text = "language " + (known ? lang : "None") + "<asr_text>" + transcript;
            if (!asr.append(audio_field + ",\"text\":\"" + json_escape(text) + "\"}\n")) return false;
            confirmed = "\"" + json_escape(transcript) + "\"";
        }
        const bool complete = !mismatch && !first.empty() &&
                              (entry.polish_status == "applied" || entry.polish_status == "reviewed");
        auto line = audio_field + ",\"raw_text\":\"" + json_escape(entry.raw_text) +
                    "\",\"asr_corrected_text\":" + confirmed +
                    ",\"polished_text\":" + (complete ? "\"" + json_escape(first) + "\"" : "null") +
                    ",\"corrected_text\":" + target + "}\n";
        if (!manifest.append(line)) return false;
    }
    return manifest.finish() && asr.finish() && polish.finish() &&
           asr.publish() && polish.publish() && manifest.publish();
}

bool play_recording(const std::string& id, const std::atomic<unsigned>& generation, unsigned token) {
    std::vector<int16_t> pcm;
    std::string error;
    if (!recording_seconds(id) || !read_wav(recording_path(id), pcm, error) || generation != token)
        return false;
    pa_sample_spec spec{PA_SAMPLE_S16LE, kSampleRate, 1};
    pa_buffer_attr attr{UINT32_MAX, kBytesPerSecond/10, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    auto* stream = pa_simple_new(nullptr, "Typevoice", PA_STREAM_PLAYBACK, nullptr, "历史录音",
                                 &spec, nullptr, &attr, nullptr);
    if (!stream) return false;
    bool ok = true;
    for (size_t i = 0; generation == token && i < pcm.size() && ok; i += kFrameSamples) {
        auto count = std::min<size_t>(kFrameSamples, pcm.size() - i);
        ok = pa_simple_write(stream, pcm.data()+i, count*sizeof(int16_t), nullptr) == 0;
    }
    if (generation != token) pa_simple_flush(stream, nullptr);
    else if (ok) ok = pa_simple_drain(stream, nullptr) == 0;
    pa_simple_free(stream);
    return ok;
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
