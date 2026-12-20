#include "persona_engine.h"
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

std::string extract_json_string_field(const std::string& json, const std::string& key, size_t search_from = 0) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, search_from);
    if (pos == std::string::npos) return "";
    pos += needle.size();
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

std::string call_local_llm(const std::string& polish_host, int polish_port,
                           const std::string& sys_prompt,
                           const std::string& user_prompt,
                           int max_tokens = 512) {
    if (polish_host.empty() || polish_port <= 0) {
        return "";
    }

    httplib::Client cli(polish_host, polish_port);
    cli.set_connection_timeout(1, 0);
    cli.set_read_timeout(12, 0);

    std::string payload =
        "{\"model\":\"qwen3-1.7b\","
        "\"temperature\":0.1,"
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
    return strip_think_tags(extract_openai_content(res->body));
}

std::string polish_with_local_llm(const std::string& polish_host, int polish_port,
                                  const typevoice::PersonaEngine& persona,
                                  const std::string& raw_text,
                                  const std::string& active_app) {
    if (polish_host.empty() || polish_port <= 0 || raw_text.size() < 4) {
        return raw_text;
    }

    std::string sys_prompt = persona.buildSystemPrompt(raw_text, active_app);
    std::string cleaned = call_local_llm(polish_host, polish_port, sys_prompt, raw_text + " /no_think", 512);
    // Safety guard against empty or runaway expansion
    if (cleaned.empty() || cleaned.size() > raw_text.size() * 2 + 64) {
        return raw_text;
    }
    return cleaned;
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
    std::cout << "Typevoice Pure C++ Inference Server (qwen3-asr.cpp + Qwen3-1.7B Personal Polisher)\n\n"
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

    svr.Get("/health", [polish_port](const httplib::Request&, httplib::Response& res) {
        std::string body = std::string("{\"status\":\"ok\",\"model_loaded\":true,\"engine\":\"qwen3-asr.cpp\",\"polish_enabled\":")
                         + (polish_port > 0 ? "true" : "false") + ",\"persona_enabled\":true}";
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
        std::string pre_text = persona.applyUserReplacements(raw_text);
        std::string final_text = do_polish
            ? polish_with_local_llm(polish_host, polish_port, persona, pre_text, active_app)
            : pre_text;
        final_text = persona.applyUserReplacements(final_text);

        // Continuously learn from user's utterances in the background
        if (!final_text.empty()) {
            persona.recordUtterance(final_text, llm_caller);
        }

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
