#include "qwen3_asr.h"
#include "httplib.h"

#include <chrono>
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

std::string json_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    for (unsigned char c : input) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

void print_usage(const char* prog) {
    std::cout << "Typevoice Pure C++ Inference Server (qwen3-asr.cpp / GGML CUDA+CPU)\n\n"
              << "Usage: " << prog << " [options]\n"
              << "  -m, --model <path>     Path to Qwen3-ASR GGUF model\n"
              << "  --host <host>          Bind host (default: 127.0.0.1)\n"
              << "  --port <port>          Bind port (default: 8000)\n"
              << "  -t, --threads <n>      Inference threads (default: 4)\n"
              << "  --max-tokens <n>       Max generated tokens (default: 512)\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::string model_path = "/home/verser/Python/Qwen3-ASR/models/qwen3-asr-1.7b-f16.gguf";
    std::string host = "127.0.0.1";
    int port = 8000;
    int n_threads = std::min<int>(8, std::max<int>(1, static_cast<int>(std::thread::hardware_concurrency()) / 2));
    int max_tokens = 512;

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

    // Prefer GPU VRAM when CUDA backend is available (GGML automatically falls back to CPU if no GPU)
    if (!std::getenv("QWEN_USE_VRAM")) {
        setenv("QWEN_USE_VRAM", "1", 0);
    }

    qwen3_asr::Qwen3ASR asr;
    std::cout << "[Typevoice C++ Server] Loading GGUF model: " << model_path << std::endl;
    auto t_load0 = std::chrono::steady_clock::now();
    if (!asr.load_model(model_path)) {
        std::cerr << "[Typevoice C++ Server] Failed to load model: " << asr.get_error() << std::endl;
        return 1;
    }
    double load_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_load0).count();
    std::cout << "[Typevoice C++ Server] Model loaded in " << load_s
              << "s. Listening on http://" << host << ":" << port << std::endl;

    std::mutex infer_mtx;
    httplib::Server svr;
    svr.set_payload_max_length(64 * 1024 * 1024);
    g_server = &svr;
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    svr.Get("/health", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(
            "{\"status\":\"ok\",\"model_loaded\":true,\"engine\":\"qwen3-asr.cpp\"}",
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
        qwen3_asr::transcribe_result result;
        {
            std::lock_guard<std::mutex> lk(infer_mtx);
            result = asr.transcribe(samples.data(), static_cast<int>(samples.size()), params);
        }
        double elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();

        if (!result.success) {
            res.status = 500;
            res.set_content("{\"error\":\"" + json_escape(result.error_msg) + "\"}", "application/json");
            return;
        }

        std::string text = trim(result.text);
        std::string lang = trim(result.language);
        char num_buf[128];
        std::snprintf(num_buf, sizeof(num_buf), ",\"audio_sec\":%.2f,\"elapsed_ms\":%.1f}", audio_sec, elapsed_ms);
        std::string body = "{\"language\":\"" + json_escape(lang)
                         + "\",\"text\":\"" + json_escape(text)
                         + "\",\"raw_text\":\"" + json_escape(text) + "\""
                         + num_buf;
        res.set_content(body, "application/json");
    });

    svr.listen(host, port);
    g_server = nullptr;
    return 0;
}
