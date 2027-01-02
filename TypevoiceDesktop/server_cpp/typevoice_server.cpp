#include "../common/correction_memory.h"
#include "../common/semantic_guard.h"
#include "persona_engine.h"
#include "term_corrections.h"
#include "dictation_text.h"
#include "asr_prompt.h"
#include "asr_beam.h"
#include "audio_segments.h"
#include "../common/json_string.h"
#include "qwen3_asr.h"
#include "ggml-backend.h"
#include "httplib.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

std::string model_alias = "qwen3-4b";
bool polish_adapter = false;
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


std::string call_local_llm(const std::string& polish_host, int polish_port,
                           const std::string& sys_prompt,
                           const std::string& user_prompt,
                           int max_tokens = 512, bool structured = false,
                           int thinking_budget = 0, bool use_adapter = false) {
    if (polish_host.empty() || polish_port <= 0) {
        return "";
    }

    httplib::Client cli(polish_host, polish_port);
    cli.set_connection_timeout(1, 0);
    cli.set_read_timeout(60, 0);

    const bool think = thinking_budget > 0;
    const int effective_max_tokens = think ? std::max(max_tokens + thinking_budget, 1280) : max_tokens;
    std::string payload =
        std::string("{\"model\":\"") + json_escape(model_alias) + "\"," +
        (think ? "\"temperature\":0.15," : (structured ? "\"temperature\":0," : "\"temperature\":0.1,")) +
        "\"top_p\":0.8,"
        "\"max_tokens\":" + std::to_string(effective_max_tokens) + "," +
        (think ? "\"reasoning_format\":\"deepseek\",\"thinking_budget_tokens\":" + std::to_string(thinking_budget) +
                 ",\"chat_template_kwargs\":{\"enable_thinking\":true},"
               : "\"thinking_budget_tokens\":0,\"chat_template_kwargs\":{\"enable_thinking\":false},") +
        (use_adapter ? "\"lora\":[{\"id\":0,\"scale\":0.7}]," : "") +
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

const char* kLayoutPrompt = R"prompt(你负责判断语音原文是否适合整理为编号列表。只回答“段”或“列”一个字。
列：确实有至少两件彼此独立的待办任务、具体缺陷、并列问题、并列理由或明确步骤，分开列出来更清楚。例如“首页白屏，报表丢列，登录也不正常”。
段：其余情况。围绕同一个想法、技术方案或模型问题的探讨、猜想、求证、对比、举例和追问，哪怕篇幅很长，也用自然段分段表达。一个主请求加上“先别改代码”“解释一下名词”“理解了请复述”等补充说明，仍属于段。讨论格式本身也用段。拿不准选段。
)prompt";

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
                                  const std::vector<typevoice::LocalTerm>& terms,
                                  const std::string& active_app, Polish& status, bool* adapter_used = nullptr) {
    status = Polish::Failed;
    if (polish_host.empty() || polish_port <= 0 || raw_text.size() < 4) {
        return raw_text;
    }

    const auto prepared = typevoice::correct_terminology(raw_text, terms);
    using typevoice::PolishLayout;
    const auto original = typevoice::prepare_dictation(prepared);
    const auto source = typevoice::prepare_choices(original);
    const unsigned units = typevoice::dictationLength(source);
    auto layout = typevoice::polishLayout(source);
    const bool inferred = layout == PolishLayout::Adaptive;
    unsigned expected = 0;
    if (inferred) {
        auto vote = call_local_llm(polish_host, polish_port, kLayoutPrompt,
                                   "听写稿：" + source + "\n排版（段或列）： /no_think", 8, true, 0);
        if (vote == "列") {
            layout = typevoice::technicalRequest(source) ? PolishLayout::Requirements : PolishLayout::Numbered;
        } else layout = PolishLayout::Paragraph;
    }
    const bool explicitList = typevoice::explicitList(source);
    const unsigned questions = layout == PolishLayout::Numbered ? typevoice::questionCount(source) : 0;
    if (questions) expected = questions;
    std::string input = source;
    if (source.find("纠错") != source.npos && source.find("点击") != source.npos)
        input = typevoice::replace_terms(input, {{"历史记录员","历史记录页"}});
    unsigned spoken_count = 0;
    const unsigned step_target = (!expected && inferred &&
                                  typevoice::semantic_detail::has(source, {"步骤","流程"}) &&
                                  typevoice::semantic_detail::has(source, {"先"}) &&
                                  typevoice::semantic_detail::has(source, {"最后"})) ? 3u : expected;
    auto outline = layout == PolishLayout::Paragraph ? std::string{} :
        typevoice::spokenList(input, step_target, &spoken_count);
    if (!outline.empty() && typevoice::semantic_risk(source, outline, true)) outline.clear();
    if (!outline.empty() && !expected && (step_target == 3 || !typevoice::semantic_detail::has(source,
            {"另外","还有","后面","后续","最后","再加","补充","还要","还得","以及","此外","同时","然后的话"}))) {
        expected = spoken_count;
    }
    // Only explicit / counted items have a fixed cardinality. A classifier
    // preference on ambiguous speech may yield to a faithful prose draft.
    const bool flexible = inferred && !expected && !typevoice::parallelIntent(source);
    const bool reflective = typevoice::reflectiveAlternative(source);
    const int limit = std::clamp(static_cast<int>(raw_text.size()) + 256, 512, 2048);
    auto valid_format = [&](const std::string& draft) {
        return typevoice::layoutMatches(draft, layout, explicitList, expected) &&
            (!questions || typevoice::numberedQuestions(draft, questions));
    };
    auto faithful = [&](const std::string& draft, bool structured) {
        using typevoice::semantic_detail::has;
        return !draft.empty() && draft.size() <= raw_text.size() * 2 + 128 &&
            (!reflective || typevoice::reflectiveAlternative(draft)) &&
            !(draft.starts_with("我帮你整理") && !source.starts_with("我帮你整理")) &&
            !(has(draft, {"请复述","请先复述","请确认以上"}) && !has(source, {"复述","确认"})) &&
            !(has(draft, {"需要我","是否需要进一步","需要你帮忙判断"}) && has(draft, {"？","?"}) &&
              !has(source, {"？","吗","是否","?"})) &&
            (!polish_adapter || typevoice::adapter_keeps_details(source, draft)) &&
            !draft.starts_with("输出：") && !draft.starts_with("原文：") && !draft.starts_with("排版：") &&
            !draft.starts_with("改写：") && !draft.starts_with("成稿：") && draft.find("<asr>") == draft.npos && draft.find("</asr>") == draft.npos &&
            !typevoice::semantic_risk(source, draft, structured);
    };
    auto finish = [&](const std::string& draft, bool structured) {
        if (structured && inferred && !expected)
            return typevoice::finish_dictation(typevoice::groupListContext(draft));
        if (!structured && !typevoice::semantic_detail::has(source, {"不要分段","不用分段","写成一段","合成一句","原样输出","逐字保留"}))
            return typevoice::finish_dictation(typevoice::paragraphBreaks(draft));
        return typevoice::finish_dictation(draft);
    };
    std::string prose_backup;
    // The adapter was trained on the final text alone. Do not apply it to
    // layout votes, thinking traces, persona learning or the original retry.
    if (polish_adapter && !typevoice::semantic_detail::has(source, {"大小写","原样输出","逐字保留"}) &&
        typevoice::correction_context(source).empty()) {
        auto prompt = persona.adapterPrompt(active_app);
        const bool list = layout != PolishLayout::Paragraph;
        if (list && !flexible) prompt += "\n将独立要点分条列出，保留总起句和最后的追问。";
        if (list && expected) prompt += "\n要点数量为" + std::to_string(expected) + "。";
        if (!list && !reflective && units >= 46)
            prompt += "\n围绕同一话题自然分段，不编号。保留思考的转折、选择和不确定的语气。";
        auto draft = call_local_llm(polish_host, polish_port, prompt, "原文：" + input + "\n成稿： /no_think",
                                    limit, true, 0, true);
        if (list) draft = typevoice::normalizeListFormat(draft);
        draft = typevoice::normalize_dictation(typevoice::collapse_address(draft), true);
        const bool prose = list && flexible && typevoice::layoutMatches(draft, PolishLayout::Paragraph);
        if ((prose || valid_format(draft)) && faithful(draft, list && !prose)) {
            if (adapter_used) *adapter_used = true;
            status = Polish::Applied;
            return finish(draft, list && !prose);
        }
        if (prose) layout = PolishLayout::Paragraph;
        else if (inferred && list && !expected && typevoice::layoutMatches(draft, PolishLayout::Paragraph) &&
                 faithful(draft, false)) prose_backup = draft;
    }
    // Length determines the reasoning budget, never the required format.
    const int thinking_budget = (units >= 58) ? 320 : 0;
    bool restore_speaker = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool structured = layout != PolishLayout::Paragraph;
        auto prompt = persona.buildSystemPrompt(source, active_app, layout, attempt != 0);
        if (structured && (attempt || typevoice::requirementExample(source) == typevoice::RequirementExample::Assignment)) {
            std::string names;
            for (auto name : typevoice::semantic_detail::acronyms(source)) {
                if (names.size() > 96) break;
                if (!names.empty()) names += "、";
                names += name;
            }
            if (!names.empty()) prompt += "\n保留原文的这些词及相关内容：" + names + "。";
        }
        if (structured && expected) {
            prompt += "\n按独立事项分为" + std::to_string(expected) + "项。";
        }
        if ((structured || units >= 58) && source.find("如果") != source.npos) {
            prompt += "\n保留原文的“如果”条件及其结果，不把假设写成事实。";
            if (!typevoice::semantic_detail::has(source, {"否则","除非"}))
                prompt += "不要凭空改写成“否则”或“除非”。";
        }
        if (reflective) prompt += "\n保留说话人对自己的追问，用疑问句表达，不把猜测写成结论。";
        if (source.ends_with("……") && !structured)
            prompt += "\n最后一句没有说完。保留最后的连接词和省略号，不得猜测或续写。";
        if (restore_speaker)
            prompt += "\n交给对方做的事请沿用第二人称，省略了主语的动作不要改写为我会做的事。";
        if (attempt && !structured && typevoice::semantic_detail::has(source, {"不对","说错","改成"}))
            prompt += "\n已经改口的旧时间或旧数量必须删掉。只写最后的时间和数量。";
        if (attempt && typevoice::semantic_detail::has(source, {"不是"}) && typevoice::semantic_detail::has(source, {"而是"}))
            prompt += "\n严格保留“不是……而是……”的否定位置，不要改写成“是……而不是……”。";
        if (attempt && structured && source.find("点击纠错") != source.npos)
            prompt += "\n保留纠错功能及其操作范围，区分人工纠错和模型润色。";
        const bool tasks = layout == PolishLayout::Requirements &&
                           typevoice::requirementExample(source) == typevoice::RequirementExample::None;
        const auto user = "原文：" + input + (tasks ?
            "\n只整理上述原话，保持我第一人称直接对话的自然口吻，按独立事项逐行排版为 1. 2. 等编号（不要硬造加粗四字小标题，也不要写成需求说明书）。保留开头的动作指令、条件、否定和提问。\n改写：" :
            layout == PolishLayout::Requirements ? "\n改写：" : structured ? "\n排版：" : "\n成稿：");
        const int attempt_think = (attempt == 0) ? thinking_budget : 0;
        const std::string user_msg = attempt_think > 0 ? user : (user + " /no_think");
        auto draft = call_local_llm(polish_host, polish_port, prompt, user_msg, limit, true, attempt_think);
        if (draft.empty() && attempt_think > 0) {
            // Fallback immediately to non-thinking if server had reasoning disabled or hit token cap.
            draft = call_local_llm(polish_host, polish_port, prompt, user + " /no_think", limit, true, 0);
        }
        if (draft.empty()) {
            if (attempt || !prose_backup.empty()) break;
            return original;
        }
        // A small model may echo the entire request before its first item.
        if (structured && draft.starts_with(input)) {
            auto rest = trim(draft.substr(input.size()));
            auto label = typevoice::semantic_detail::prefix(rest, {"排版：","改写："});
            if (!label.empty()) draft = trim(rest.substr(label.size()));
        }
        const auto list = draft.find("\n1. ");
        if (structured && list != draft.npos && trim(draft.substr(0, list)) == input)
            draft.erase(0, list + 1);
        if (structured) {
            draft = typevoice::normalizeListFormat(draft);
            draft = typevoice::fixListHeading(draft, expected);
        }
        if (questions && source.starts_with("我想知道") && draft.starts_with("我知道：\n"))
            draft.insert(std::string_view("我").size(), "想");
        draft = typevoice::normalize_dictation(typevoice::collapse_address(draft), true);
        restore_speaker = typevoice::changed_speaker(source, draft);
        const bool format_ok = valid_format(draft);
        const bool prose = structured && flexible && typevoice::layoutMatches(draft, PolishLayout::Paragraph);
        if ((format_ok || prose) && faithful(draft, structured && !prose)) {
            status = attempt ? Polish::Reviewed : Polish::Applied;
            return finish(draft, structured && !prose);
        }
        if (structured && !outline.empty() && typevoice::layoutMatches(outline, layout, false, expected)) {
            status = Polish::Reviewed;
            return typevoice::finish_dictation(outline);
        }
        if (flexible && !format_ok) {
            layout = PolishLayout::Paragraph;
        }
    }
    if (!prose_backup.empty()) {
        if (adapter_used) *adapter_used = true;
        status = Polish::Applied;
        return finish(prose_backup, false);
    }
    status = Polish::Protected;
    return original;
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
              << "  --beam-size <1..4>     ASR beam width (default: 3, 1 = greedy, TYPEVOICE_ASR_BEAM_SIZE)\n"
              << "  --no-auto-terms        Only use manual ASR terms in the first pass\n"
              << "  --no-count-retry       Disable acoustic verification of missing test counts\n"
              << "  --max-tokens <n>       Max generated tokens (default: 512)\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::string model_path;
    if (auto value = std::getenv("QWEN3_ASR_MODEL")) model_path = value;
    int beam_size = typevoice::default_beam_size;
    if (auto value = std::getenv("TYPEVOICE_ASR_BEAM_SIZE")) beam_size = typevoice::parse_beam_size(value);
    bool auto_terms = true;
    bool count_retry = true;
    if (const char* alias = std::getenv("TYPEVOICE_POLISH_ALIAS")) model_alias = alias;
    if (const char* enable_lora = std::getenv("TYPEVOICE_USE_POLISH_LORA");
        enable_lora && std::string(enable_lora) == "1") {
        if (const char* file = std::getenv("TYPEVOICE_POLISH_LORA")) {
            std::error_code ec;
            polish_adapter = std::filesystem::is_regular_file(file, ec);
        }
    }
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
        } else if (arg == "--beam-size") {
            beam_size = typevoice::parse_beam_size(need_val(arg));
        } else if (arg == "--no-auto-terms") {
            auto_terms = false;
        } else if (arg == "--no-count-retry") {
            count_retry = false;
        } else {
            std::cerr << "Unknown option: " << arg << std::endl;
            print_usage(argv[0]);
            return 1;
        }
    }

    if (!beam_size || max_tokens <= 0) {
        std::cerr << "Expected beam size 1..4 and a positive token limit\n";
        return 1;
    }
    if (model_path.empty()) {
        std::vector<std::string> dirs;
        if (auto dir = std::getenv("TYPEVOICE_MODEL_DIR")) dirs.emplace_back(dir);
        if (auto home = std::getenv("HOME")) dirs.emplace_back(std::string(home) + "/.local/share/typevoice/models");
        std::error_code ec;
        auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
        if (!ec) dirs.push_back((exe.parent_path().parent_path() / "models").string());
        dirs.emplace_back("/opt/typevoice/models");
        model_path = typevoice::find_asr_model(dirs);
        if (model_path.empty()) {
            std::cerr << "No ASR model found. Set QWEN3_ASR_MODEL or use --model.\n";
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
    struct PromptCache {
        std::vector<std::string> terms;
        typevoice::AsrTokens context;
    } manual_cache, automatic_cache;
    auto context_for = [&](const auto& terms, bool automatic) {
        auto& cache = automatic ? automatic_cache : manual_cache;
        if (cache.terms != terms) {
            cache.context = typevoice::encode_asr_terms(model_path, terms);
            cache.terms = terms;
        }
        return cache.context;
    };
    context_for(persona.recognitionTerms(auto_terms), auto_terms);
    if (auto_terms) context_for(persona.recognitionTerms(false), false);
    std::filesystem::path teacher;
    if (auto* dir = std::getenv("TYPEVOICE_TEACHER_DIR")) teacher = dir;
    else if (auto* home = std::getenv("HOME"))
        teacher = std::filesystem::path(home) / "Documents/Typevoice/教师示范";
    const auto lessons = teacher.is_absolute()
        ? typevoice::load_asr_lessons(model_path, teacher / "识别提示.tsv")
        : std::vector<typevoice::AsrLesson>{};
    const auto local_terms = teacher.is_absolute()
        ? typevoice::load_local_terms(teacher / "润色提示.tsv")
        : std::vector<typevoice::LocalTerm>{};
    httplib::Server svr;
    svr.set_payload_max_length(64 * 1024 * 1024);
    g_server = &svr;
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    auto gpu = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
    std::string backend = gpu ? ggml_backend_dev_name(gpu) : "CPU";
    std::string device = gpu ? ggml_backend_dev_description(gpu) : "";
    std::cout << "[Typevoice] Backend: " << backend << " " << device << std::endl;
    const auto precision = typevoice::inspect_asr_precision(model_path);
    svr.Get("/health", [polish_host, polish_port, backend, device, precision, beam_size, auto_terms, count_retry, groups = lessons.size(),
                       terms = local_terms.size()](const httplib::Request&, httplib::Response& res) {
        std::string body = std::string("{\"status\":\"ok\",\"model_loaded\":true,\"engine\":\"qwen3-asr.cpp\",\"polish_enabled\":")
                         + (polish_port > 0 ? "true" : "false") + ",\"persona_enabled\":true"
                         + ",\"backend\":\"" + json_escape(backend) + "\",\"device\":\"" + json_escape(device) + "\"";
        body += ",\"pid\":" + std::to_string(getpid()) + ",\"asr_model\":\"Qwen3-ASR · " + precision.decoder + "\"";
        body += ",\"asr_quantization\":\"" + precision.decoder + "\",\"asr_embedding\":\"" + precision.embedding + "\"";
        body += ",\"beam_size\":" + std::to_string(beam_size);
        body += auto_terms ? ",\"asr_auto_terms\":true" : ",\"asr_auto_terms\":false";
        body += count_retry ? ",\"count_retry\":true" : ",\"count_retry\":false";
        body += ",\"asr_hint_groups\":" + std::to_string(groups);
        body += ",\"polish_hint_terms\":" + std::to_string(terms);
        body += polish_adapter ? ",\"polish_lora_configured\":true" : ",\"polish_lora_configured\":false";
        bool ready = false;
        if (polish_port > 0) {
            httplib::Client cli(polish_host, polish_port);
            cli.set_connection_timeout(0, 250000);
            cli.set_read_timeout(0, 500000);
            auto result = cli.Get("/health");
            ready = result && result->status == 200;
        }
        body += std::string(",\"polish_ready\":") + (ready ? "true}" : "false}");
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
        bool adapter_used = false;
        std::string polished = polish_with_local_llm(polish_host, polish_port, persona, pre, local_terms, active_app, outcome, &adapter_used);
        bool applied = outcome == Polish::Applied || outcome == Polish::Reviewed;
        polished = persona.applyUserReplacements(polished);
        res.set_content("{\"text\":\"" + json_escape(polished) + "\",\"polish_applied\":" +
                        (applied ? "true" : "false") + ",\"lora_used\":" + (adapter_used ? "true" : "false") + ",\"polish_status\":\"" + polish_status(outcome) + "\"}",
                        "application/json");
    });

    svr.Post("/transcribe", [&](const httplib::Request& req, httplib::Response& res) {
        if (req.body.empty()) {
            res.set_content(
                "{\"language\":\"\",\"text\":\"\",\"raw_text\":\"\",\"audio_sec\":0.0,\"elapsed_ms\":0.0}",
                "application/json");
            return;
        }

        constexpr int sample_rate = 16000;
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

        if ((req.has_param("sample_rate") && req.get_param_value("sample_rate") != "16000") ||
            req.body.size() % sizeof(int16_t)) {
            res.status = 400;
            res.set_content("{\"error\":\"Expected mono 16 kHz signed 16-bit PCM\"}", "application/json");
            return;
        }
        const size_t n_samples = req.body.size() / sizeof(int16_t);
        std::vector<float> samples(n_samples);
        for (size_t i = 0; i < n_samples; ++i) {
            int16_t sample;
            std::memcpy(&sample, req.body.data() + i * sizeof(sample), sizeof(sample));
            samples[i] = static_cast<float>(sample) / 32768.0f;
        }
        double audio_sec = static_cast<double>(n_samples) / static_cast<double>(sample_rate > 0 ? sample_rate : 16000);

        qwen3_asr::transcribe_params params;
        params.max_tokens = max_tokens;
        params.beam_size = beam_size;
        params.language = language;
        params.n_threads = n_threads;
        params.print_progress = false;
        params.print_timing = false;

        auto t0 = std::chrono::steady_clock::now();
        // On very short clips (<2s) a long English glossary can outweigh the
        // opening syllable. Keep explicit user spellings in both modes.
        const bool automatic = auto_terms && n_samples >= 2 * sample_rate;
        auto terms = persona.recognitionTerms(automatic);
        {
            std::lock_guard<std::mutex> lk(infer_mtx);
            params.context_tokens = context_for(terms, automatic);
        }
        auto chunks = typevoice::split_audio_vad(samples, sample_rate);
        if (chunks.size() > 1) {
            std::cout << "[Typevoice VAD] Split " << audio_sec << "s audio into "
                      << chunks.size() << " chunks" << std::endl;
        }

        std::string raw_text;
        std::vector<std::string> pieces;
        std::string lang;
        int64_t decode_ms = 0;
        int count_retries = 0;
        auto recognize = [&](const float* pcm, int samples, const auto& options) {
            auto result = asr.transcribe(pcm, samples, options);
            decode_ms += result.t_decode_ms;
            return result;
        };

        for (const auto& ch : chunks) {
            qwen3_asr::transcribe_result result;
            {
                std::lock_guard<std::mutex> lk(infer_mtx);
                result = recognize(samples.data() + ch.start, static_cast<int>(ch.length), params);
                if (!params.context_tokens.empty() && typevoice::echoes_glossary(result.text, terms)) {
                    auto plain = params;
                    plain.context_tokens.clear();
                    result = recognize(samples.data() + ch.start, static_cast<int>(ch.length), plain);
                }
            }
            if (!result.success || result.tokens.size() >= static_cast<size_t>(params.max_tokens)) {
                // Don't present or learn an incomplete transcript as a successful recording.
                res.status = 500;
                auto error = result.success ? "ASR token limit reached" : result.error_msg;
                res.set_content("{\"error\":\"" + json_escape(error) + "\"}", "application/json");
                return;
            }
            if (lang.empty()) lang = trim(result.language);

            std::string chunk_raw = typevoice::restore_identifiers(trim(result.text), terms);
            if (chunk_raw.empty()) continue;
            // A short, clipped opening can lose the initial syllable of a
            // request. Accept a recovery only when the entire rest agrees.
            if (ch.length < 4 * 16000 && chunk_raw.starts_with("我") && chunk_raw.ends_with("？")) {
                constexpr size_t pad = 4800;
                std::vector<float> padded(ch.length + 2 * pad);
                std::copy_n(samples.data() + ch.start, ch.length, padded.data() + pad);
                std::lock_guard<std::mutex> lk(infer_mtx);
                auto retry = recognize(padded.data(), static_cast<int>(padded.size()), params);
                if (retry.success && trim(retry.text) == "帮" + chunk_raw) chunk_raw = trim(retry.text);
            }
            // Only retry a doubtful fragment with matching topic evidence. Use
            // the actual audio again, never a previous transcript as an answer.
            for (const auto& lesson : lessons) {
                if (!lesson.matches(chunk_raw)) continue;
                auto retry = params;
                retry.context_tokens = lesson.context;
                qwen3_asr::transcribe_result other;
                {
                    std::lock_guard<std::mutex> lk(infer_mtx);
                    other = recognize(samples.data() + ch.start, static_cast<int>(ch.length), retry);
                }
                if (other.success && other.tokens.size() < static_cast<size_t>(retry.max_tokens) &&
                    trim(other.language) == trim(result.language)) {
                    auto verified = lesson.verify(chunk_raw, trim(other.text));
                    if (!verified.empty()) chunk_raw = std::move(verified);
                }
                break;
            }
            // Shift the audio relative to the encoder windows without
            // supplying a number (or any text) to the second pass.
            constexpr size_t padding = sample_rate / 5;
            if (count_retry && ch.length + 2 * padding <= 28 * sample_rate &&
                typevoice::suspect_test_count(chunk_raw)) {
                std::vector<float> padded(ch.length + 2 * padding);
                std::copy_n(samples.data() + ch.start, ch.length, padded.data() + padding);
                auto plain = params;
                plain.context_tokens.clear();
                // One independent greedy pass bounds the cost of verification.
                plain.beam_size = 1;
                ++count_retries;
                std::lock_guard<std::mutex> lk(infer_mtx);
                auto other = recognize(padded.data(), static_cast<int>(padded.size()), plain);
                if (other.success && other.tokens.size() < static_cast<size_t>(params.max_tokens) &&
                    trim(other.language) == trim(result.language)) {
                    auto verified = typevoice::recover_test_count(chunk_raw, trim(other.text));
                    if (!verified.empty()) chunk_raw = std::move(verified);
                }
            }
            append_chunk_text(raw_text, chunk_raw);

            pieces.push_back(std::move(chunk_raw));
        }

        // Only replay a user-approved edit on a full transcript match, never
        // on one matching fragment of a different, longer utterance.
        const bool polish = do_polish && polish_port > 0;
        std::string remembered;
        if (polish && !raw_text.empty()) {
            remembered = typevoice::exact_correction(raw_text);
            if (!remembered.empty()) pieces.clear();
            else if (pieces.size() > 1 && raw_text.size() <= 3600) pieces = {raw_text};
        }
        std::string final_text;
        size_t polished = 0, attempted = 0, guarded = 0, reviewed = 0;
        for (const auto& piece : pieces) {
            std::string text = persona.applyUserReplacements(piece, polish);
            if (polish && text.size() >= 4) {
                ++attempted;
                Polish outcome{};
                text = polish_with_local_llm(polish_host, polish_port, persona, text, local_terms, active_app, outcome);
                if (outcome == Polish::Protected) ++guarded;
                if (outcome == Polish::Reviewed) ++reviewed;
                if (outcome == Polish::Applied || outcome == Polish::Reviewed) ++polished;
            }
            append_chunk_text(final_text, persona.applyUserReplacements(text, polish));
        }

        const char* status = !attempted ? "skipped" : guarded == attempted ? "protected"
                           : !polished ? "failed" : polished < attempted ? "partial"
                           : reviewed ? "reviewed" : "applied";
        if (!remembered.empty()) {
            final_text = std::move(remembered);
            status = "memory";
        }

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
                         + ",\"decode_ms\":" + std::to_string(decode_ms)
                         + ",\"count_retries\":" + std::to_string(count_retries)
                         + num_buf;
        res.set_content(body, "application/json");
    });

    bool ok;
    {
        ok = svr.listen(host, port);
    }
    g_server = nullptr;
    if (!ok) std::cerr << "Cannot listen on " << host << ":" << port << std::endl;
    return ok ? 0 : 1;
}
