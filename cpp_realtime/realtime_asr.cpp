#include <alsa/asoundlib.h>
#include <curl/curl.h>
#include <pulse/error.h>
#include <pulse/simple.h>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kSampleRate = 16000;
constexpr int kFrameMs = 50;
constexpr int kFrameSamples = kSampleRate * kFrameMs / 1000;  // 800 samples

std::atomic<bool> g_running{true};

void handle_sigint(int) {
    g_running.store(false);
}

struct Config {
    std::string backend = "pulse";  // "pulse" or "alsa"
    std::string device = "";        // pulse source or ALSA device (e.g. plughw:2,0)
    std::string server_url = "http://127.0.0.1:8000/transcribe";
    std::string language = "";      // empty = auto-detect
    std::string test_wav = "";      // optional: send a 16kHz 16-bit mono WAV file and exit
    float vad_threshold = 0.015f;   // RMS threshold in [0, 1]
    int silence_ms = 700;           // silence duration to end utterance
    int min_speech_ms = 300;        // ignore very short clicks/pops
    int max_utterance_ms = 15000;   // force flush long utterances
    int pre_roll_ms = 300;          // keep audio before speech onset
    bool show_meter = false;        // show live RMS level bar
};

struct Job {
    std::vector<int16_t> pcm;
    int utterance_id = 0;
};

size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

// Simple JSON string field extractor (sufficient for our local server's flat JSON)
std::string extract_json_string(const std::string& json, const std::string& key) {
    const std::string pattern = "\"" + key + "\":\"";
    size_t pos = json.find(pattern);
    if (pos == std::string::npos) return "";
    pos += pattern.size();
    std::string result;
    for (size_t i = pos; i < json.size(); ++i) {
        char c = json[i];
        if (c == '\\' && i + 1 < json.size()) {
            char next = json[++i];
            if (next == 'n') result.push_back('\n');
            else if (next == 't') result.push_back('\t');
            else result.push_back(next);
        } else if (c == '"') {
            break;
        } else {
            result.push_back(c);
        }
    }
    return result;
}

std::string extract_json_number(const std::string& json, const std::string& key) {
    const std::string pattern = "\"" + key + "\":";
    size_t pos = json.find(pattern);
    if (pos == std::string::npos) return "";
    pos += pattern.size();
    size_t end = json.find_first_of(",}", pos);
    if (end == std::string::npos) return "";
    return json.substr(pos, end - pos);
}

bool post_pcm(CURL* curl, const Config& cfg, const std::vector<int16_t>& pcm, std::string& response) {
    response.clear();
    std::string url = cfg.server_url + "?sample_rate=" + std::to_string(kSampleRate);
    if (!cfg.language.empty()) {
        url += "&language=" + cfg.language;
    }

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, pcm.data());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(pcm.size() * sizeof(int16_t)));
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");  // never proxy localhost requests
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);

    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/octet-stream");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_slist_free_all(headers);

    if (res != CURLE_OK) {
        std::cerr << "\n[HTTP Error] " << curl_easy_strerror(res) << std::endl;
        return false;
    }
    if (http_code != 200) {
        std::cerr << "\n[HTTP " << http_code << "] " << response << std::endl;
        return false;
    }
    return true;
}

float compute_rms(const int16_t* samples, size_t count) {
    double sum_sq = 0.0;
    for (size_t i = 0; i < count; ++i) {
        double v = static_cast<double>(samples[i]) / 32768.0;
        sum_sq += v * v;
    }
    return static_cast<float>(std::sqrt(sum_sq / static_cast<double>(count)));
}

class AudioCapture {
public:
    virtual ~AudioCapture() = default;
    virtual bool open(const std::string& device) = 0;
    virtual bool read_frame(int16_t* dst, size_t samples) = 0;
    virtual void close() = 0;
};

class PulseCapture : public AudioCapture {
public:
    ~PulseCapture() override { close(); }

    bool open(const std::string& device) override {
        pa_sample_spec ss{};
        ss.format = PA_SAMPLE_S16LE;
        ss.rate = kSampleRate;
        ss.channels = 1;

        pa_buffer_attr attr{};
        attr.maxlength = static_cast<uint32_t>(-1);
        attr.fragsize = kFrameSamples * sizeof(int16_t);

        int err = 0;
        const char* dev = device.empty() ? nullptr : device.c_str();
        pa_ = pa_simple_new(
            nullptr, "qwen3-asr-realtime", PA_STREAM_RECORD, dev,
            "microphone", &ss, nullptr, &attr, &err);
        if (!pa_) {
            std::cerr << "[PulseAudio] Failed to open capture stream: " << pa_strerror(err) << std::endl;
            return false;
        }
        return true;
    }

    bool read_frame(int16_t* dst, size_t samples) override {
        int err = 0;
        if (pa_simple_read(pa_, dst, samples * sizeof(int16_t), &err) < 0) {
            std::cerr << "\n[PulseAudio] Read error: " << pa_strerror(err) << std::endl;
            return false;
        }
        return true;
    }

    void close() override {
        if (pa_) {
            pa_simple_free(pa_);
            pa_ = nullptr;
        }
    }

private:
    pa_simple* pa_ = nullptr;
};

class AlsaCapture : public AudioCapture {
public:
    ~AlsaCapture() override { close(); }

    bool open(const std::string& device) override {
        const std::string dev = device.empty() ? "default" : device;
        int err = snd_pcm_open(&handle_, dev.c_str(), SND_PCM_STREAM_CAPTURE, 0);
        if (err < 0) {
            std::cerr << "[ALSA] Cannot open device '" << dev << "': " << snd_strerror(err) << std::endl;
            return false;
        }
        err = snd_pcm_set_params(
            handle_, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
            1, kSampleRate, 1, 200000);  // 200ms latency
        if (err < 0) {
            std::cerr << "[ALSA] Cannot set params: " << snd_strerror(err) << std::endl;
            close();
            return false;
        }
        return true;
    }

    bool read_frame(int16_t* dst, size_t samples) override {
        size_t done = 0;
        while (done < samples && g_running.load()) {
            snd_pcm_sframes_t n = snd_pcm_readi(handle_, dst + done, samples - done);
            if (n == -EPIPE) {
                snd_pcm_prepare(handle_);
                continue;
            }
            if (n < 0) {
                std::cerr << "\n[ALSA] Read error: " << snd_strerror(static_cast<int>(n)) << std::endl;
                return false;
            }
            done += static_cast<size_t>(n);
        }
        return done == samples;
    }

    void close() override {
        if (handle_) {
            snd_pcm_close(handle_);
            handle_ = nullptr;
        }
    }

private:
    snd_pcm_t* handle_ = nullptr;
};

bool load_wav_pcm16(const std::string& path, std::vector<int16_t>& out_pcm) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        std::cerr << "[WAV] Cannot open file: " << path << std::endl;
        return false;
    }
    char riff[12];
    f.read(riff, 12);
    if (!f || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) {
        std::cerr << "[WAV] Not a valid RIFF/WAVE file: " << path << std::endl;
        return false;
    }
    while (f) {
        char chunk_id[4];
        uint32_t chunk_size = 0;
        f.read(chunk_id, 4);
        f.read(reinterpret_cast<char*>(&chunk_size), 4);
        if (!f) break;
        if (std::memcmp(chunk_id, "data", 4) == 0) {
            out_pcm.resize(chunk_size / sizeof(int16_t));
            f.read(reinterpret_cast<char*>(out_pcm.data()), chunk_size);
            return true;
        }
        f.seekg(chunk_size + (chunk_size & 1), std::ios::cur);
    }
    std::cerr << "[WAV] No data chunk found in: " << path << std::endl;
    return false;
}

void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --backend <pulse|alsa>   Audio backend (default: pulse)\n"
              << "  --device <name>          Audio device (e.g. plughw:2,0 for ALSA USB mic)\n"
              << "  --server <url>           ASR server URL (default: http://127.0.0.1:8000/transcribe)\n"
              << "  --language <lang>        Force language, e.g. Chinese / English (default: auto)\n"
              << "  --vad-threshold <float>  RMS VAD threshold (default: 0.015)\n"
              << "  --silence-ms <int>       Silence ms to end utterance (default: 700)\n"
              << "  --max-sec <int>          Max utterance seconds (default: 15)\n"
              << "  --meter                  Show real-time microphone volume meter\n"
              << "  --test-wav <path>        Send a 16kHz mono PCM16 WAV file to server and exit\n";
}

}  // namespace

int main(int argc, char** argv) {
    Config cfg;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto need_val = [&](const std::string& name) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << name << std::endl;
                std::exit(1);
            }
            return argv[++i];
        };
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--backend") {
            cfg.backend = need_val(arg);
        } else if (arg == "--device") {
            cfg.device = need_val(arg);
        } else if (arg == "--server") {
            cfg.server_url = need_val(arg);
        } else if (arg == "--language") {
            cfg.language = need_val(arg);
        } else if (arg == "--vad-threshold") {
            cfg.vad_threshold = std::stof(need_val(arg));
        } else if (arg == "--silence-ms") {
            cfg.silence_ms = std::stoi(need_val(arg));
        } else if (arg == "--max-sec") {
            cfg.max_utterance_ms = std::stoi(need_val(arg)) * 1000;
        } else if (arg == "--meter") {
            cfg.show_meter = true;
        } else if (arg == "--test-wav") {
            cfg.test_wav = need_val(arg);
        } else {
            std::cerr << "Unknown option: " << arg << std::endl;
            print_usage(argv[0]);
            return 1;
        }
    }

    curl_global_init(CURL_GLOBAL_DEFAULT);

    // Optional offline/file self-test mode
    if (!cfg.test_wav.empty()) {
        std::vector<int16_t> pcm;
        if (!load_wav_pcm16(cfg.test_wav, pcm)) {
            curl_global_cleanup();
            return 1;
        }
        CURL* curl = curl_easy_init();
        std::string resp;
        bool ok = post_pcm(curl, cfg, pcm, resp);
        curl_easy_cleanup(curl);
        curl_global_cleanup();
        if (!ok) return 1;
        std::cout << "[Test WAV] Language: " << extract_json_string(resp, "language")
                  << " | Audio: " << extract_json_number(resp, "audio_sec") << "s"
                  << " | Latency: " << extract_json_number(resp, "elapsed_ms") << "ms\n"
                  << "Text: " << extract_json_string(resp, "text") << std::endl;
        return 0;
    }

    std::signal(SIGINT, handle_sigint);
    std::signal(SIGTERM, handle_sigint);

    std::unique_ptr<AudioCapture> cap;
    if (cfg.backend == "alsa") {
        cap = std::make_unique<AlsaCapture>();
    } else {
        cap = std::make_unique<PulseCapture>();
    }

    if (!cap->open(cfg.device)) {
        curl_global_cleanup();
        return 1;
    }

    // Background HTTP worker so mic capture never stalls
    std::mutex q_mtx;
    std::condition_variable q_cv;
    std::queue<Job> job_queue;
    bool worker_stop = false;

    std::thread worker([&]() {
        CURL* curl = curl_easy_init();
        std::string resp;
        while (true) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(q_mtx);
                q_cv.wait(lk, [&]() { return worker_stop || !job_queue.empty(); });
                if (worker_stop && job_queue.empty()) break;
                job = std::move(job_queue.front());
                job_queue.pop();
            }
            if (post_pcm(curl, cfg, job.pcm, resp)) {
                std::string lang = extract_json_string(resp, "language");
                std::string text = extract_json_string(resp, "text");
                std::string audio_s = extract_json_number(resp, "audio_sec");
                std::string ms = extract_json_number(resp, "elapsed_ms");
                if (!text.empty()) {
                    std::cout << "\r\033[K[" << job.utterance_id << "] ("
                              << lang << ", " << audio_s << "s -> " << ms << "ms) "
                              << text << std::endl;
                }
            }
        }
        curl_easy_cleanup(curl);
    });

    std::cout << "[C++ Realtime ASR] Backend=" << cfg.backend
              << " Device=" << (cfg.device.empty() ? "default" : cfg.device)
              << " VAD=" << cfg.vad_threshold
              << " Silence=" << cfg.silence_ms << "ms\n"
              << "Listening... Speak into your microphone (Ctrl+C to quit)." << std::endl;

    const size_t pre_roll_frames = static_cast<size_t>(cfg.pre_roll_ms / kFrameMs);
    std::deque<std::vector<int16_t>> pre_roll;
    std::vector<int16_t> frame(kFrameSamples);
    std::vector<int16_t> utterance;

    bool in_speech = false;
    int speech_ms = 0;
    int silence_ms = 0;
    int utterance_id = 0;

    auto flush_utterance = [&]() {
        if (speech_ms >= cfg.min_speech_ms && !utterance.empty()) {
            Job job;
            job.pcm = std::move(utterance);
            job.utterance_id = ++utterance_id;
            {
                std::lock_guard<std::mutex> lk(q_mtx);
                job_queue.push(std::move(job));
            }
            q_cv.notify_one();
        }
        utterance.clear();
        in_speech = false;
        speech_ms = 0;
        silence_ms = 0;
    };

    while (g_running.load()) {
        if (!cap->read_frame(frame.data(), kFrameSamples)) break;
        float rms = compute_rms(frame.data(), kFrameSamples);
        bool voiced = rms >= cfg.vad_threshold;

        if (cfg.show_meter) {
            int bars = std::min(30, static_cast<int>(rms * 400.0f));
            std::cout << "\r[" << (in_speech ? "REC " : "IDLE") << "] "
                      << std::string(bars, '#') << std::string(30 - bars, ' ')
                      << " rms=" << rms << "   " << std::flush;
        }

        if (!in_speech) {
            if (voiced) {
                in_speech = true;
                speech_ms = kFrameMs;
                silence_ms = 0;
                for (const auto& prev : pre_roll) {
                    utterance.insert(utterance.end(), prev.begin(), prev.end());
                }
                pre_roll.clear();
                utterance.insert(utterance.end(), frame.begin(), frame.end());
            } else {
                pre_roll.push_back(frame);
                while (pre_roll.size() > pre_roll_frames) {
                    pre_roll.pop_front();
                }
            }
        } else {
            utterance.insert(utterance.end(), frame.begin(), frame.end());
            speech_ms += kFrameMs;
            if (voiced) {
                silence_ms = 0;
            } else {
                silence_ms += kFrameMs;
            }
            if (silence_ms >= cfg.silence_ms || speech_ms >= cfg.max_utterance_ms) {
                flush_utterance();
            }
        }
    }

    if (in_speech) {
        flush_utterance();
    }

    cap->close();
    {
        std::lock_guard<std::mutex> lk(q_mtx);
        worker_stop = true;
    }
    q_cv.notify_one();
    worker.join();
    curl_global_cleanup();
    std::cout << "\n[C++ Realtime ASR] Stopped." << std::endl;
    return 0;
}
