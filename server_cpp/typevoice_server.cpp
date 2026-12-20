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

void append_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string extract_openai_content(const std::string& json) {
    // Locate "message":{... "content":"..."
    size_t msg_pos = json.find("\"message\"");
    size_t search_from = (msg_pos != std::string::npos) ? msg_pos : 0;
    size_t pos = json.find("\"content\"", search_from);
    if (pos == std::string::npos) return "";
    pos += 9;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == ':' || json[pos] == '\t' || json[pos] == '\n')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return "";
    ++pos;

    std::string out;
    for (size_t i = pos; i < json.size(); ++i) {
        char c = json[i];
        if (c == '\\' && i + 1 < json.size()) {
            char next = json[++i];
            if (next == 'n') out.push_back('\n');
            else if (next == 't') out.push_back('\t');
            else if (next == 'r') out.push_back('\r');
            else if (next == 'u' && i + 4 < json.size()) {
                uint32_t cp = '?';
                try {
                    cp = static_cast<uint32_t>(std::stoul(json.substr(i + 1, 4), nullptr, 16));
                } catch (...) {
                    cp = '?';
                }
                i += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < json.size() &&
                    json[i + 1] == '\\' && json[i + 2] == 'u') {
                    try {
                        uint32_t low = static_cast<uint32_t>(std::stoul(json.substr(i + 3, 4), nullptr, 16));
                        if (low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            i += 6;
                        }
                    } catch (...) {}
                }
                append_utf8(out, cp);
            } else {
                out.push_back(next);
            }
        } else if (c == '"') {
            break;
        } else {
            out.push_back(c);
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

std::string strip_think_tags(const std::string& s) {
    size_t end_tag = s.find("</think>");
    if (end_tag != std::string::npos) {
        return trim(s.substr(end_tag + 8));
    }
    return trim(s);
}

const char* kPolishSystemPrompt =
    "你是专业的语音听写整理助手。请将用户的原始语音识别结果整理为干净、准确、自然的书面文字，严格遵守：\n"
    "1. 删除口癖、语气词和结巴重复字词（如“呃、嗯、啊、那个、这个这个、纯纯、文文文字、优化优化一下、我我现在”）。\n"
    "2. 句中改口只保留最终意图（例：“把那个发给张三，不对，发给李四” -> “发给李四”）。\n"
    "3. 修正同音误听和中英文技术词（例：“C加加”->“C++”、“G G M L”->“GGML”、“千万一点七B”->“Qwen3-1.7B”、“DB文件”->“deb文件”、“Type Voice”->“Typevoice”）。\n"
    "4. 零扩写：绝不补充没说过的内容、不回答问题、不加解释或引号，只输出整理后的最终句子。\n"
    "示例输入：呃，帮我用纯纯C加加和G G M L优化优化一下我我现在文文文字整理的这个DB文件。\n"
    "示例输出：帮我用纯C++和GGML优化一下我现在文字整理的这个deb文件。";

std::string polish_with_local_llm(const std::string& polish_host, int polish_port, const std::string& raw_text) {
    if (polish_host.empty() || polish_port <= 0 || raw_text.size() < 4) {
        return raw_text;
    }

    httplib::Client cli(polish_host, polish_port);
    cli.set_connection_timeout(1, 0);
    cli.set_read_timeout(8, 0);

    std::string payload =
        "{\"model\":\"qwen3-1.7b\","
        "\"temperature\":0.1,"
        "\"top_p\":0.8,"
        "\"max_tokens\":512,"
        "\"chat_template_kwargs\":{\"enable_thinking\":false},"
        "\"messages\":["
        "{\"role\":\"system\",\"content\":\"" + json_escape(kPolishSystemPrompt) + "\"},"
        "{\"role\":\"user\",\"content\":\"" + json_escape(raw_text + " /no_think") + "\"}"
        "]}";

    auto res = cli.Post("/v1/chat/completions", payload, "application/json");
    if (!res || res->status != 200) {
        return raw_text;
    }
    std::string cleaned = strip_think_tags(extract_openai_content(res->body));
    // Safety guard against empty or runaway expansion
    if (cleaned.empty() || cleaned.size() > raw_text.size() * 2 + 64) {
        return raw_text;
    }
    return cleaned;
}

void print_usage(const char* prog) {
    std::cout << "Typevoice Pure C++ Inference Server (qwen3-asr.cpp + Qwen3-1.7B Polisher)\n\n"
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
    std::string model_path = "/home/verser/Python/Qwen3-ASR/models/qwen3-asr-1.7b-f16.gguf";
    std::string host = "127.0.0.1";
    int port = 8000;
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
    std::cout << "[Typevoice C++ Server] Loaded in " << load_s
              << "s. Listening on http://" << host << ":" << port
              << " (Polisher: " << polish_host << ":" << polish_port << ")" << std::endl;

    std::mutex infer_mtx;
    httplib::Server svr;
    svr.set_payload_max_length(64 * 1024 * 1024);
    g_server = &svr;
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    svr.Get("/health", [polish_port](const httplib::Request&, httplib::Response& res) {
        std::string body = std::string("{\"status\":\"ok\",\"model_loaded\":true,\"engine\":\"qwen3-asr.cpp\",\"polish_enabled\":")
                         + (polish_port > 0 ? "true" : "false") + "}";
        res.set_content(body, "application/json");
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
        qwen3_asr::transcribe_result result;
        {
            std::lock_guard<std::mutex> lk(infer_mtx);
            result = asr.transcribe(samples.data(), static_cast<int>(samples.size()), params);
        }

        if (!result.success) {
            res.status = 500;
            res.set_content("{\"error\":\"" + json_escape(result.error_msg) + "\"}", "application/json");
            return;
        }

        std::string raw_text = trim(result.text);
        std::string final_text = do_polish ? polish_with_local_llm(polish_host, polish_port, raw_text) : raw_text;
        double elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();

        std::string lang = trim(result.language);
        char num_buf[128];
        std::snprintf(num_buf, sizeof(num_buf), ",\"audio_sec\":%.2f,\"elapsed_ms\":%.1f}", audio_sec, elapsed_ms);
        std::string body = "{\"language\":\"" + json_escape(lang)
                         + "\",\"text\":\"" + json_escape(final_text)
                         + "\",\"raw_text\":\"" + json_escape(raw_text) + "\""
                         + num_buf;
        res.set_content(body, "application/json");
    });

    svr.listen(host, port);
    g_server = nullptr;
    return 0;
}
