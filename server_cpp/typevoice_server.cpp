#include "persona_engine.h"
#include "../common/json_string.h"
#include "qwen3_asr.h"
#include "ggml-backend.h"
#include "httplib.h"
#ifdef _WIN32
#include "../windows/server_ready.h"
#include "../windows/correction_memory.h"
#include "../windows/semantic_guard.h"
#include <iphlpapi.h>
#include <future>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

httplib::Server* g_server = nullptr;

void handle_signal(int) {
    if (g_server) g_server->stop();
}

using typevoice::json_escape;
using typevoice::extract_json_string_field;

bool extract_json_bool_field(const std::string& json, const std::string& key, bool default_val) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return default_val;
    pos += needle.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == ':' || json[pos] == '\t')) ++pos;
    if (json.compare(pos, 4, "true") == 0) return true;
    if (json.compare(pos, 5, "false") == 0) return false;
    return default_val;
}

std::string extract_openai_content(const std::string& json) {
    size_t msg_pos = json.find("\"message\"");
    size_t search_from = (msg_pos != std::string::npos) ? msg_pos : 0;
    return extract_json_string_field(json, "content", search_from);
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string strip_think_tags(const std::string& s) {
    size_t end_tag = s.find("</think>");
    if (end_tag != std::string::npos) {
        return trim(s.substr(end_tag + 8));
    }
    return trim(s);
}

#ifdef _WIN32
// Never send a transcript to a different service that reused the dynamic port.
DWORD polish_pid = 0;
std::string polish_key;

int loopback_listener(DWORD pid) {
    DWORD size = 0;
    GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
    if (!size) return 0;
    std::vector<unsigned char> buffer(size);
    if (GetExtendedTcpTable(buffer.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR)
        return 0;
    auto rows = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.data());
    for (DWORD i = 0; i < rows->dwNumEntries; ++i) {
        const auto& row = rows->table[i];
        if (row.dwOwningPid == pid && row.dwLocalAddr == htonl(INADDR_LOOPBACK))
            return ntohs(static_cast<u_short>(row.dwLocalPort));
    }
    return 0;
}

bool polish_ready(int port) {
    if (port <= 0 || (polish_pid && loopback_listener(polish_pid) != port)) return false;
    httplib::Client cli("127.0.0.1", port);
    cli.set_connection_timeout(0, 300000);
    cli.set_read_timeout(0, 500000);
    if (!polish_key.empty()) cli.set_bearer_token_auth(polish_key);
    auto res = cli.Get("/v1/models");
    return res && res->status == 200;
}

int wait_for_polisher() {
    HANDLE child = OpenProcess(SYNCHRONIZE, FALSE, polish_pid);
    if (!child) return 0;
    auto deadline = GetTickCount64() + 30000;
    int port = 0;
    do {
        int candidate = loopback_listener(polish_pid);
        if (candidate && polish_ready(candidate)) {
            port = candidate;
            break;
        }
    } while (GetTickCount64() < deadline && WaitForSingleObject(child, 150) == WAIT_TIMEOUT);
    CloseHandle(child);
    return port;
}
#endif

std::string call_local_llm(const std::string& polish_host, int polish_port,
                           const std::string& sys_prompt,
                           const std::string& user_prompt,
                           int max_tokens = 512, bool structured = false) {
    if (polish_host.empty() || polish_port <= 0) {
        return "";
    }

    httplib::Client cli(polish_host, polish_port);
#ifdef _WIN32
    if (polish_pid && loopback_listener(polish_pid) != polish_port) return "";
    if (!polish_key.empty()) cli.set_bearer_token_auth(polish_key);
#endif
    cli.set_connection_timeout(1, 0);
    cli.set_read_timeout(12, 0);

    std::string payload =
#ifdef _WIN32
        std::string(polish_pid ? "{\"model\":\"qwen3-4b\"," : "{\"model\":\"qwen3-1.7b\",") +
#else
        std::string("{\"model\":\"qwen3-1.7b\",") +
#endif
        (structured ? "\"temperature\":0," : "\"temperature\":0.1,") +
        "\"top_p\":0.8,"
        "\"max_tokens\":" + std::to_string(max_tokens) + ","
        "\"chat_template_kwargs\":{\"enable_thinking\":false},"
        "\"messages\":["
        "{\"role\":\"system\",\"content\":\"" + json_escape(sys_prompt) + "\"},"
        "{\"role\":\"user\",\"content\":\"" + json_escape(user_prompt) + "\"}"
        "]}";

    auto res = cli.Post("/v1/chat/completions", payload, "application/json");
    if (!res || res->status != 200) {
        return "";
    }
    // Do not paste a partial list if the model ran out of tokens.
    if (extract_json_string_field(res->body, "finish_reason") == "length") return "";
    return strip_think_tags(extract_openai_content(res->body));
}

enum class Polish { Failed, Applied, Reviewed, Protected };

const char* polish_status(Polish result) {
    switch (result) {
        case Polish::Applied: return "applied";
        case Polish::Reviewed: return "reviewed";
        case Polish::Protected: return "protected";
        default: return "failed";
    }
}

std::string polish_with_local_llm(const std::string& polish_host, int polish_port,
                                  const typevoice::PersonaEngine& persona,
                                  const std::string& raw_text,
                                  const std::string& active_app, Polish& status) {
    status = Polish::Failed;
    if (polish_host.empty() || polish_port <= 0 || raw_text.size() < 4) {
        return raw_text;
    }

    const bool structured = typevoice::isStructuredRequest(raw_text);
    std::string sys_prompt = persona.buildSystemPrompt(raw_text, active_app);
#ifdef _WIN32
    // A repeated salutation is meaningful even when the speaker stutters.
    const auto source = typevoice::prepare_dictation(raw_text);
    std::string input = source;
    sys_prompt += "\n本次听写的内容高于历史习惯和示例。保留句首称呼一次，不得省略请求的动作或改动事实。";
#else
    std::string input = raw_text;
#endif
    if (structured) {
        // Only disambiguate this ASR homophone in a UI correction request.
        if (input.find("纠错") != std::string::npos && input.find("点击") != std::string::npos) {
            size_t pos = 0;
            while ((pos = input.find("历史记录员", pos)) != std::string::npos) {
                input.replace(pos, sizeof("历史记录员") - 1, "历史记录页");
                pos += sizeof("历史记录页") - 1;
            }
        }
        input = "原文：" + input + "\n改写：";
    }
#ifdef _WIN32
    const int limit = std::clamp(static_cast<int>(raw_text.size()), 512, 2048);
#else
    const int limit = 512;
#endif
    auto acceptable = [&](const std::string& text) {
        return !text.empty() && text.size() <= raw_text.size() * 2 + 64;
    };
    auto cleaned = call_local_llm(polish_host, polish_port, sys_prompt, input + " /no_think", limit, structured);
    if (!acceptable(cleaned)) return raw_text;
#ifdef _WIN32
    cleaned = typevoice::collapse_address(cleaned);
    if (typevoice::semantic_risk(source, cleaned)) {
        // Retry from the source, without the rejected draft or historical examples.
        // Never allow a second unsafe draft through to SendInput.
        const std::string review = "你是听写校对员。严格保留原意，只做最少的口语整理。"
            "保留开头的称呼一次、请求的动作、疑问和语气。不要改换人称，保留原有的咱们、我们、你们等主语。保留时间、数字、条件、否定、暂缓和先后关系。"
            "去除无意义的填充词和结巴，若明确改口只采用最后的内容。"
            "禁止回答、扩写或概括。仅输出原语言成稿。";
        auto retry = typevoice::collapse_address(
            call_local_llm(polish_host, polish_port, review, source + " /no_think", limit, true));
        if (!acceptable(retry) || typevoice::semantic_risk(source, retry)) {
            status = Polish::Protected;
            return source;
        }
        status = Polish::Reviewed;
        return retry;
    }
#endif
    status = Polish::Applied;
    return cleaned;
}

struct AudioChunk {
    size_t start;
    size_t length;
};

// Energy-based VAD silence splitter for long audio (> 28s).
// Splits at natural silence valleys between 15s and 26s (hard cap 28s) and skips dead-silent spans.
std::vector<AudioChunk> split_audio_vad(const std::vector<float>& samples, int sample_rate) {
    const size_t sr = static_cast<size_t>(sample_rate > 0 ? sample_rate : 16000);
    const size_t n = samples.size();
    const size_t max_single = sr * 28;
    if (n <= max_single) {
        return {{0, n}};
    }

    const size_t frame_len = std::max<size_t>(1, sr / 50);  // 20ms frames
    const size_t n_frames = (n + frame_len - 1) / frame_len;
    std::vector<float> rms(n_frames, 0.0f);
    for (size_t f = 0; f < n_frames; ++f) {
        size_t s0 = f * frame_len;
        size_t s1 = std::min(n, s0 + frame_len);
        double acc = 0.0;
        for (size_t i = s0; i < s1; ++i) {
            double v = samples[i];
            acc += v * v;
        }
        rms[f] = static_cast<float>(std::sqrt(acc / static_cast<double>(std::max<size_t>(1, s1 - s0))));
    }

    // Adaptive silence threshold from 15th percentile noise floor
    std::vector<float> sorted_rms = rms;
    std::sort(sorted_rms.begin(), sorted_rms.end());
    float floor_rms = sorted_rms[sorted_rms.size() * 15 / 100];
    float sil_thresh = std::max(0.008f, std::min(0.045f, floor_rms * 2.5f));

    const size_t min_chunk_f = 15 * 50;  // 15s
    const size_t max_chunk_f = 26 * 50;  // 26s
    const size_t min_sil_f = 11;         // 220ms silence valley

    std::vector<AudioChunk> chunks;
    size_t cur_f = 0;
    while (cur_f < n_frames) {
        if (n_frames - cur_f <= max_chunk_f + 100) {
            size_t s0 = cur_f * frame_len;
            chunks.push_back({s0, n - s0});
            break;
        }

        size_t search_lo = cur_f + min_chunk_f;
        size_t search_hi = std::min(n_frames, cur_f + max_chunk_f);

        // Prefer the middle of the first clear silence valley >= 220ms in [15s, 26s]
        size_t split_f = search_hi;
        size_t best_valley_mid = 0;
        size_t sil_run = 0;
        for (size_t f = search_lo; f < search_hi; ++f) {
            if (rms[f] <= sil_thresh) {
                ++sil_run;
                if (sil_run >= min_sil_f) {
                    best_valley_mid = f - sil_run / 2;
                    break;
                }
            } else {
                sil_run = 0;
            }
        }

        if (best_valley_mid > cur_f) {
            split_f = best_valley_mid;
        } else {
            // Fallback: pick the minimum-energy 200ms window in [15s, 26s]
            double best_e = 1e9;
            size_t win = 10;
            for (size_t f = search_lo; f + win <= search_hi; ++f) {
                double e = 0.0;
                for (size_t k = 0; k < win; ++k) e += rms[f + k];
                if (e < best_e) {
                    best_e = e;
                    split_f = f + win / 2;
                }
            }
        }

        size_t s0 = cur_f * frame_len;
        size_t s1 = std::min(n, split_f * frame_len);
        if (s1 > s0) {
            chunks.push_back({s0, s1 - s0});
        }
        cur_f = split_f;
    }

    // Filter out pure-silence chunks (peak RMS < 0.006)
    std::vector<AudioChunk> non_silent;
    for (const auto& c : chunks) {
        size_t f0 = c.start / frame_len;
        size_t f1 = std::min(n_frames, (c.start + c.length + frame_len - 1) / frame_len);
        float peak = 0.0f;
        for (size_t f = f0; f < f1; ++f) peak = std::max(peak, rms[f]);
        if (peak >= 0.006f) non_silent.push_back(c);
    }
    return non_silent.empty() ? std::vector<AudioChunk>{{0, std::min(n, max_single)}} : non_silent;
}

void append_chunk_text(std::string& dst, const std::string& piece) {
    if (piece.empty()) return;
    if (dst.empty()) {
        dst = piece;
        return;
    }
    unsigned char last = static_cast<unsigned char>(dst.back());
    unsigned char first = static_cast<unsigned char>(piece.front());
    if (std::isalnum(last) && std::isalnum(first)) {
        dst.push_back(' ');
    }
    dst += piece;
}

std::string persona_to_json(const typevoice::PersonaSnapshot& snap) {
    return std::string("{\"auto_learn\":") + (snap.auto_learn ? "true" : "false")
        + ",\"keywords\":\"" + json_escape(snap.keywords)
        + "\",\"auto_keywords\":\"" + json_escape(snap.auto_keywords)
        + "\",\"style_profile\":\"" + json_escape(snap.style_profile)
        + "\",\"app_rules\":\"" + json_escape(snap.app_rules)
        + "\",\"history_count\":" + std::to_string(snap.history_count) + "}";
}

void print_usage(const char* prog) {
    std::cout << "Typevoice Pure C++ Inference Server (qwen3-asr.cpp + Qwen3 Personal Polisher)\n\n"
              << "Usage: " << prog << " [options]\n"
              << "  -m, --model <path>     Path to Qwen3-ASR GGUF model\n"
              << "  --host <host>          Bind host (default: 127.0.0.1)\n"
              << "  --port <port>          Bind port (default: 8000)\n"
              << "  --polish-host <host>   Local llama-server host (default: 127.0.0.1)\n"
              << "  --polish-port <port>   Local llama-server port (default: 8001, 0=disable)\n"
              << "  -t, --threads <n>      Inference threads (default: 4)\n"
              << "  --max-tokens <n>       Max generated tokens (default: 512)\n";
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    std::string model_path = "models/qwen3-asr-1.7b-f16.gguf";
#else
    std::string model_path = "/home/verser/Python/Qwen3-ASR/models/qwen3-asr-1.7b-f16.gguf";
#endif
    std::string host = "127.0.0.1";
    int port = 8000;
#ifdef _WIN32
    HWND notify = nullptr;
#endif
    std::string polish_host = "127.0.0.1";
    int polish_port = 8001;
    int n_threads = std::min<int>(8, std::max<int>(1, static_cast<int>(std::thread::hardware_concurrency()) / 2));
    int max_tokens = 512;

    if (const char* env_pp = std::getenv("TYPEVOICE_POLISH_PORT")) {
        polish_port = std::atoi(env_pp);
    }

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
        } else if (arg == "-m" || arg == "--model") {
            model_path = need_val(arg);
        } else if (arg == "--host") {
            host = need_val(arg);
        } else if (arg == "--port") {
            port = std::stoi(need_val(arg));
#ifdef _WIN32
        } else if (arg == "--polish-pid") {
            polish_pid = std::stoul(need_val(arg));
        } else if (arg == "--polish-key") {
            polish_key = need_val(arg);
        } else if (arg == "--notify-window") {
            notify = reinterpret_cast<HWND>(std::stoull(need_val(arg)));
#endif
        } else if (arg == "--polish-host") {
            polish_host = need_val(arg);
        } else if (arg == "--polish-port") {
            polish_port = std::stoi(need_val(arg));
        } else if (arg == "-t" || arg == "--threads") {
            n_threads = std::stoi(need_val(arg));
        } else if (arg == "--max-tokens") {
            max_tokens = std::stoi(need_val(arg));
        } else {
            std::cerr << "Unknown option: " << arg << std::endl;
            print_usage(argv[0]);
            return 1;
        }
    }

    if (!std::getenv("QWEN_USE_VRAM")) {
#ifdef _WIN32
        _putenv_s("QWEN_USE_VRAM", "1");
#else
        setenv("QWEN_USE_VRAM", "1", 0);
#endif
    }

    qwen3_asr::Qwen3ASR asr;
    std::cout << "[Typevoice C++ Server] Loading GGUF model: " << model_path << std::endl;
    auto t_load0 = std::chrono::steady_clock::now();
    if (!asr.load_model(model_path)) {
        std::cerr << "[Typevoice C++ Server] Failed to load model: " << asr.get_error() << std::endl;
        return 1;
    }
    double load_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_load0).count();

#ifdef _WIN32
    // Compile the two sets of GPU pipelines concurrently. Keep the warm-up
    // synthetic, out of history and independent of the user's persona.
    std::future<int> polisher;
    if (polish_pid) {
        polisher = std::async(std::launch::async, [notify] {
            int port = wait_for_polisher();
            if (notify && port && ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU)) {
                typevoice::PersonaEngine defaults;
                call_local_llm("127.0.0.1", port, defaults.buildSystemPrompt("你好。", ""),
                               "你好。 /no_think", 8);
            }
            return port;
        });
    }
    // Pay the driver's first-use pipeline compilation cost before accepting dictation.
    // This direct call never goes through history or persona learning.
    if (notify && ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU)) {
        PostMessageW(notify, typevoice::kServerWarming, GetCurrentProcessId(), 0);
        std::vector<float> silence(4 * 16000);
        qwen3_asr::transcribe_params warm;
        warm.n_threads = n_threads;
        warm.max_tokens = 4;
        warm.print_timing = false;
        if (!asr.transcribe(silence.data(), static_cast<int>(silence.size()), warm).success) return 1;
    }
    if (polisher.valid()) polish_port = polisher.get();
#endif

    typevoice::PersonaEngine persona;
    persona.load();

    auto llm_caller = [polish_host, polish_port](const std::string& sys_p,
                                                 const std::string& usr_p,
                                                 int mt) -> std::string {
        return call_local_llm(polish_host, polish_port, sys_p, usr_p, mt);
    };
    persona.maybeInitialLearnAsync(llm_caller);

    std::cout << "[Typevoice C++ Server] Loaded in " << load_s
              << "s. Listening on http://" << host << ":" << port
              << " (Polisher: " << polish_host << ":" << polish_port << ")" << std::endl;

    std::mutex infer_mtx;
    httplib::Server svr;
    svr.set_payload_max_length(64 * 1024 * 1024);
    g_server = &svr;
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    auto gpu = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
    std::string backend = gpu ? ggml_backend_dev_name(gpu) : "CPU";
    std::string device = gpu ? ggml_backend_dev_description(gpu) : "";
    std::cout << "[Typevoice] Backend: " << backend << " " << device << std::endl;
    svr.Get("/health", [polish_port, backend, device](const httplib::Request&, httplib::Response& res) {
        std::string body = std::string("{\"status\":\"ok\",\"model_loaded\":true,\"engine\":\"qwen3-asr.cpp\",\"polish_enabled\":")
                         + (polish_port > 0 ? "true" : "false") + ",\"persona_enabled\":true"
                         + ",\"backend\":\"" + json_escape(backend) + "\",\"device\":\"" + json_escape(device) + "\"";
#ifdef _WIN32
        body += std::string(",\"polish_ready\":") + (polish_ready(polish_port) ? "true" : "false");
#endif
        body += "}";
        res.set_content(body, "application/json");
    });

    svr.Get("/persona", [&](const httplib::Request&, httplib::Response& res) {
        res.set_content(persona_to_json(persona.getSnapshot()), "application/json");
    });

    svr.Post("/persona", [&](const httplib::Request& req, httplib::Response& res) {
        auto cur = persona.getSnapshot();
        bool auto_learn = extract_json_bool_field(req.body, "auto_learn", cur.auto_learn);
        std::string keywords = (req.body.find("\"keywords\"") != std::string::npos)
            ? extract_json_string_field(req.body, "keywords")
            : cur.keywords;
        std::string style = (req.body.find("\"style_profile\"") != std::string::npos)
            ? extract_json_string_field(req.body, "style_profile")
            : cur.style_profile;
        bool has_rules = (req.body.find("\"app_rules\"") != std::string::npos);
        std::string app_rules = has_rules ? extract_json_string_field(req.body, "app_rules") : cur.app_rules;
        bool manual_style = (req.body.find("\"style_profile\"") != std::string::npos) && (style != cur.style_profile);
        persona.updateUserSettings(auto_learn, keywords, style, manual_style, app_rules, has_rules);
        res.set_content(persona_to_json(persona.getSnapshot()), "application/json");
    });

    svr.Post("/persona/learn", [&](const httplib::Request&, httplib::Response& res) {
        // Explicit user request to re-learn style from history: unlock style first
        auto cur = persona.getSnapshot();
        persona.updateUserSettings(cur.auto_learn, cur.keywords, "", false);
        std::string summary;
        bool ok = persona.learnFromHistory(llm_caller, summary);
        auto snap = persona.getSnapshot();
        std::string body = std::string("{\"ok\":") + (ok ? "true" : "false")
                         + ",\"persona\":" + persona_to_json(snap) + "}";
        res.set_content(body, "application/json");
    });

    svr.Post("/repolish", [&](const httplib::Request& req, httplib::Response& res) {
        std::string input = trim(extract_json_string_field(req.body, "text"));
        std::string active_app = trim(extract_json_string_field(req.body, "app"));
        if (input.empty()) {
            res.set_content("{\"text\":\"\"}", "application/json");
            return;
        }
        std::string pre = persona.applyUserReplacements(input);
        Polish outcome{};
        std::string polished = polish_with_local_llm(polish_host, polish_port, persona, pre, active_app, outcome);
        bool applied = outcome == Polish::Applied || outcome == Polish::Reviewed;
        polished = persona.applyUserReplacements(polished);
        res.set_content("{\"text\":\"" + json_escape(polished) + "\",\"polish_applied\":" +
                        (applied ? "true" : "false") + ",\"polish_status\":\"" + polish_status(outcome) + "\"}",
                        "application/json");
    });

    svr.Post("/transcribe", [&](const httplib::Request& req, httplib::Response& res) {
        if (req.body.size() < 2) {
            res.set_content(
                "{\"language\":\"\",\"text\":\"\",\"raw_text\":\"\",\"audio_sec\":0.0,\"elapsed_ms\":0.0}",
                "application/json");
            return;
        }

        int sample_rate = 16000;
        if (req.has_param("sample_rate")) {
            try {
                sample_rate = std::stoi(req.get_param_value("sample_rate"));
            } catch (...) {
                sample_rate = 16000;
            }
        }
        std::string language;
        if (req.has_param("language")) {
            language = req.get_param_value("language");
        }
        std::string active_app;
        if (req.has_param("app")) {
            active_app = req.get_param_value("app");
        }
        bool do_polish = true;
        if (req.has_param("polish")) {
            std::string pv = req.get_param_value("polish");
            do_polish = (pv != "false" && pv != "0");
        }

        const size_t n_samples = req.body.size() / sizeof(int16_t);
        const auto* pcm16 = reinterpret_cast<const int16_t*>(req.body.data());
        std::vector<float> samples(n_samples);
        for (size_t i = 0; i < n_samples; ++i) {
            samples[i] = static_cast<float>(pcm16[i]) / 32768.0f;
        }
        double audio_sec = static_cast<double>(n_samples) / static_cast<double>(sample_rate > 0 ? sample_rate : 16000);

        qwen3_asr::transcribe_params params;
        params.max_tokens = max_tokens;
        params.language = language;
        params.n_threads = n_threads;
        params.print_progress = false;
        params.print_timing = false;

        auto t0 = std::chrono::steady_clock::now();
        auto chunks = split_audio_vad(samples, sample_rate);
        if (chunks.size() > 1) {
            std::cout << "[Typevoice VAD] Split " << audio_sec << "s audio into "
                      << chunks.size() << " chunks" << std::endl;
        }

        std::string raw_text;
        std::vector<std::string> pieces;
        std::string lang;

        for (const auto& ch : chunks) {
            qwen3_asr::transcribe_result result;
            {
                std::lock_guard<std::mutex> lk(infer_mtx);
                result = asr.transcribe(samples.data() + ch.start, static_cast<int>(ch.length), params);
            }
            if (!result.success) {
                if (chunks.size() == 1) {
                    res.status = 500;
                    res.set_content("{\"error\":\"" + json_escape(result.error_msg) + "\"}", "application/json");
                    return;
                }
                continue;
            }
            if (lang.empty()) lang = trim(result.language);

            std::string chunk_raw = trim(result.text);
            if (chunk_raw.empty()) continue;
            append_chunk_text(raw_text, chunk_raw);

            pieces.push_back(std::move(chunk_raw));
        }

#ifdef _WIN32
        // Only replay a user-approved edit on a full transcript match, never
        // on one matching fragment of a different, longer utterance.
        std::string remembered;
        if (do_polish && polish_port > 0 && !raw_text.empty()) {
            remembered = typevoice::exact_correction(raw_text);
            if (!remembered.empty()) pieces.clear();
            else if (pieces.size() > 1 && raw_text.size() <= 3600) pieces = {raw_text};
        }
#else
        // VAD boundaries often separate an instruction from its correction.
        // Keep ordinary dictation and texts too long for a 512-token reply chunked.
        constexpr size_t kMaxJoinedBytes = 1350;
        if (do_polish && pieces.size() > 1 && raw_text.size() <= kMaxJoinedBytes &&
            typevoice::isStructuredRequest(raw_text)) {
            pieces = {raw_text};
        }
#endif
        std::string final_text;
        size_t polished = 0, attempted = 0, guarded = 0, reviewed = 0;
        for (const auto& piece : pieces) {
            std::string text = persona.applyUserReplacements(piece);
            if (do_polish && polish_port > 0 && text.size() >= 4) {
                ++attempted;
                Polish outcome{};
                text = polish_with_local_llm(polish_host, polish_port, persona, text, active_app, outcome);
                if (outcome == Polish::Protected) ++guarded;
                if (outcome == Polish::Reviewed) ++reviewed;
                if (outcome == Polish::Applied || outcome == Polish::Reviewed) ++polished;
            }
            append_chunk_text(final_text, persona.applyUserReplacements(text));
        }

        const char* status = !attempted ? "skipped" : guarded == attempted ? "protected"
                           : !polished ? "failed" : polished < attempted ? "partial"
                           : reviewed ? "reviewed" : "applied";
#ifdef _WIN32
        if (!remembered.empty()) {
            final_text = std::move(remembered);
            status = "memory";
        }
#endif

        // Continuously learn from user's utterances in the background
        if (!final_text.empty()) {
            persona.recordUtterance(final_text, llm_caller);
        }

        double elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();

        char num_buf[128];
        std::snprintf(num_buf, sizeof(num_buf), ",\"audio_sec\":%.2f,\"elapsed_ms\":%.1f}", audio_sec, elapsed_ms);
        std::string body = "{\"language\":\"" + json_escape(lang)
                         + "\",\"text\":\"" + json_escape(final_text)
                         + "\",\"raw_text\":\"" + json_escape(raw_text) + "\""
                         + ",\"polish_status\":\"" + status + "\""
                         + num_buf;
        res.set_content(body, "application/json");
    });

    bool ok;
#ifdef _WIN32
    // The desktop app owns this process. Avoid collisions with other local servers.
    if (notify) {
        port = svr.bind_to_any_port("127.0.0.1");
        ok = port > 0 && PostMessageW(notify, typevoice::kServerReady, GetCurrentProcessId(), port)
             && svr.listen_after_bind();
    } else
#endif
    {
        ok = svr.listen(host, port);
    }
    g_server = nullptr;
    if (!ok) std::cerr << "Cannot listen on " << host << ":" << port << std::endl;
    return ok ? 0 : 1;
}
