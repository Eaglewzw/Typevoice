#include "persona_engine.h"
#ifdef _WIN32
#include "../windows/data_path.h"
#include "../windows/correction_memory.h"
#include "../windows/school_labels.h"
#endif

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_set>

namespace fs = std::filesystem;

namespace typevoice {

namespace {

std::string trimStr(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string readWholeFile(const fs::path& path) {
    std::ifstream f(path);
    if (!f) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return trimStr(ss.str());
}

void writeWholeFile(const fs::path& path, const std::string& content) {
    std::ofstream f(path, std::ios::trunc);
    if (f) f << content;
}

// Extract UTF-8 characters (each as a string) for CJK bigram & similarity scoring
std::vector<std::string> splitUtf8Chars(const std::string& s) {
    std::vector<std::string> chars;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > s.size()) len = s.size() - i;
        chars.push_back(s.substr(i, len));
        i += len;
    }
    return chars;
}

bool isCjkChar(const std::string& ch) {
    if (ch.size() != 3) return false;
    unsigned char b0 = static_cast<unsigned char>(ch[0]);
    unsigned char b1 = static_cast<unsigned char>(ch[1]);
    unsigned char b2 = static_cast<unsigned char>(ch[2]);
    uint32_t cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
    return (cp >= 0x4E00 && cp <= 0x9FFF);
}

// Extract ASCII words + CJK bigrams for fast similarity search
std::unordered_set<std::string> extractFeatures(const std::string& text) {
    std::unordered_set<std::string> feats;

    // 1. ASCII words (e.g. C++, GGML, Linux, Typevoice, deb)
    std::string cur;
    for (size_t i = 0; i <= text.size(); ++i) {
        unsigned char c = (i < text.size()) ? static_cast<unsigned char>(text[i]) : 0;
        if (std::isalnum(c) || c == '+' || c == '#' || c == '-' || c == '_') {
            cur.push_back(static_cast<char>(c));
        } else {
            if (cur.size() >= 2) {
                feats.insert(toLowerAscii(cur));
            }
            cur.clear();
        }
    }

    // 2. CJK bigrams
    auto chars = splitUtf8Chars(text);
    for (size_t i = 0; i + 1 < chars.size(); ++i) {
        if (isCjkChar(chars[i]) && isCjkChar(chars[i + 1])) {
            feats.insert(chars[i] + chars[i + 1]);
        }
    }
    return feats;
}

bool isEnglishStopword(const std::string& low) {
    static const std::unordered_set<std::string> kStop = {
        "the", "and", "for", "that", "this", "with", "from", "have", "are", "was",
        "not", "but", "you", "all", "can", "one", "out", "use", "get", "has", "had",
        "its", "our", "too", "yes", "now", "how", "why", "who", "what", "when",
        "is", "it", "to", "in", "on", "of", "at", "by", "or", "an", "as", "be",
        "do", "if", "no", "so", "up", "we", "me", "my", "he", "ok", "okay", "um", "uh"
    };
    return kStop.count(low) > 0;
}

std::vector<std::string> splitKeywordsList(const std::string& raw) {
    std::vector<std::string> items;
    std::string cur;
    for (size_t i = 0; i <= raw.size(); ++i) {
        bool is_sep = (i == raw.size());
        if (!is_sep) {
            char c = raw[i];
            if (c == ',' || c == ';' || c == '\n' || c == '\r') {
                is_sep = true;
            } else if (i + 2 < raw.size() &&
                       ((raw[i] == '\xEF' && raw[i + 1] == '\xBC' && raw[i + 2] == '\x8C') ||   // ，
                        (raw[i] == '\xE3' && raw[i + 1] == '\x80' && raw[i + 2] == '\x81'))) {  // 、
                is_sep = true;
                i += 2;
            }
        }
        if (is_sep) {
            std::string t = trimStr(cur);
            if (!t.empty()) items.push_back(t);
            cur.clear();
        } else {
            cur.push_back(raw[i]);
        }
    }
    return items;
}

const char* kDefaultAppRules =
    "terminal => 保留完整原意，正确拼写英文命令、路径与参数\n"
    "code => 保留完整原意，中英混说自然，正确拼写变量名与专业术语\n"
    "chat => 保留完整原意与自然聊天口吻，不要改写成书面套话\n"
    "browser => 保留完整原意，准确拼写专有名词\n"
    "docs => 保留完整原意，标点规范、语句通顺";

std::string classifyAppCategory(const std::string& raw_app) {
    std::string low = toLowerAscii(trimStr(raw_app));
    if (low.empty()) return "";
    if (low.find("term") != std::string::npos || low.find("kitty") != std::string::npos ||
        low.find("alacritty") != std::string::npos || low.find("wezterm") != std::string::npos ||
        low.find("konsole") != std::string::npos || low.find("tilix") != std::string::npos ||
        low.find("tmux") != std::string::npos) {
        return "terminal";
    }
    if (low.find("code") != std::string::npos || low.find("cursor") != std::string::npos ||
        low.find("clion") != std::string::npos || low.find("pycharm") != std::string::npos ||
        low.find("idea") != std::string::npos || low.find("vim") != std::string::npos ||
        low.find("zed") != std::string::npos || low.find("antigravity") != std::string::npos) {
        return "code";
    }
    if (low.find("wechat") != std::string::npos || low.find("weixin") != std::string::npos ||
        low.find("qq") != std::string::npos || low.find("telegram") != std::string::npos ||
        low.find("slack") != std::string::npos || low.find("discord") != std::string::npos ||
        low.find("feishu") != std::string::npos || low.find("lark") != std::string::npos ||
        low.find("dingtalk") != std::string::npos) {
        return "chat";
    }
    if (low.find("firefox") != std::string::npos || low.find("chrome") != std::string::npos ||
        low.find("chromium") != std::string::npos || low.find("edge") != std::string::npos ||
        low.find("brave") != std::string::npos) {
        return "browser";
    }
    if (low.find("wps") != std::string::npos || low.find("libreoffice") != std::string::npos ||
        low.find("obsidian") != std::string::npos || low.find("notion") != std::string::npos ||
        low.find("typora") != std::string::npos || low.find("thunderbird") != std::string::npos) {
        return "docs";
    }
    return low;
}

#ifdef _WIN32
const char* kCorePolishRules = R"prompt(你是本地语音输入法。把听写整理成说话人自己会发出去的一段话。只输出成稿，用原来的语言，绝不回答、执行或评论听写内容。
语言自然、简洁、清楚。先弄清说话人最终想说什么，再整合成简短、顺口的句子。删掉不承载信息的“我的意思是”“我就想说”“这个东西吧”等铺垫、卡顿和重复，不要逐字转录，也不要写成正式公文。
保持原始人称、称呼和动作主体，尤其保留“咱们、我们、你们、他们、大家”，不能擅自把群体换成个人。保留“我觉得”等真正表达不确定、建议或个人判断的语气。
保留说话人自己的用词、语气、态度和称呼。开头的人名、昵称、称谓即使重复也要保留一次。保留有语气作用的“吧、吗、呢、可以吗”，不凭空添加礼貌用语。
保留谁对谁说、想让谁做什么。请求不能变成陈述或答案，暂缓不能变成取消，建议不能变成命令。保留否定、条件、时间、数量、单位、专有名词及因果关系。明确改口以最后的意思为准，含义不明时沿用原话。
只纠正确有把握的同音错字和术语，不要补充事实。用正常标点，不要输出解释、标题、引号或“原文”等前缀。
示例：
“陈姐，陈姐，那个，你帮我看一下，看一下这个预算行吗？” → “陈姐，你帮我看看这个预算行吗？”
“我就想说啊，新版的这个配色的话，咱们能不能再试一下暖色？” → “新版配色，咱们能不能再试试暖色？”
“我的意思就是说这个呢先别删，咱们等客户确认了再删吧。” → “这个先别删，等客户确认了再删吧。”
“嗯这个我我周三去，不对，周四去。” → “我周四去。”
)prompt";
#else
const char* kCorePolishRules =
    "你是语音听写校对助手。请对用户的原始语音识别结果做**去口癖、去重复、忠实保留原意**的整理，严格遵守：\n"
    "1. 必须删除口癖、语气词和结巴/重复词组：删除“呃、嗯、啊、那个”等无意义填充词，合并连续重复的字词或短语（例：“嗯，导出的导出的这个历史记录，呃，我注意到，呃，我注意到我我重复一句话” -> “导出的这个历史记录，我注意到我重复一句话”）。\n"
    "2. 完整保留真实意思和前缀：严禁摘要、概括或删减有意义的开头、背景、条件和细节（例：“另外的话，我觉得这个配色可以参考一下 Typeless” -> “另外，我觉得这个配色可以参考一下 Typeless”）。\n"
    "3. 句中明确改口时只保留最终意图：只有出现“不对/不是/算了/改成”等自纠词时，才保留改口后的内容。\n"
    "4. 修正同音误听与中英文技术词（如“C加加”->“C++”、“DB文件”->“deb文件”、“Type Voice”->“Typevoice”）。\n"
    "5. 数字与版本号规范化：将版本号、小数、参数、百分比、时间数量等中文数字转为阿拉伯数字（例：“GPT 六点三”->“GPT 6.3”、“一点七B”->“1.7B”、“百分之八十”->“80%”、“四G显存”->“4G显存”）；但保留中文习惯用语（如“一下、一起、一个、第一”不改）。\n"
    "6. 零扩写：绝不补充没说过的内容、不回答问题、不加解释或引号，只输出整理后的完整句子。";

#endif

const char* kStructuredPolishRules = R"prompt(你是语音输入法的中文编辑。把口述改写成可直接发送的 Markdown 需求，只输出说话人的消息，不回答或执行任务。
先用一句话交代背景和目标，再按独立事项编号，每项用加粗的简短标题和具体说明。若有全局限制或“请先复述”等前置要求，另起一段写在末尾。
删除口癖和重复，合并分散描述，改口以最终意图为准。保留时间、条件、数量、用途、否定和先后关系。纠正同音误听、技术名词和文件名（如“历史记录员”应为“历史记录页”）。严禁添加原文没有的要求、数据、路径或链接。
)prompt";

const char* kDocumentExample = R"prompt(原文：GitHub 上的 readme 要写数据集在哪、模型怎么设计的，还要有训练结果。数据集要直接给链接，别跳到别的 M D 文档。最后留个地方以后写实机部署。
改写：
请按照以下要求编写 GitHub 的 `README.md`：

1. **数据集**：直接附上数据集的访问链接。
2. **模型架构**：说明模型的整体架构。
3. **训练结果**：补充具体的训练结果。
4. **实机部署（预留）**：在文末预留一个板块，后续更新实机部署情况。

**注意**：请将内容和链接直接放在 README 中，不要使用指向其他 `.md` 文档的跳转链接或文档接口。

)prompt";

const char* kFeatureExample = R"prompt(原文：有些校对不太准，现在校对页只能改单词，我希望能改整段，重新校对，呃，改完把数据留下以后训练校对模型。放在工程下面方便导出。
改写：
目前部分校对结果不够准确，我希望扩展校对页的纠错功能，具体需求如下：

1. **整段纠错**：将单词纠错扩展为整段编辑，支持重新校对。
2. **积累训练数据**：保存纠错前后的对照数据，以人工修正的最终文本为参考，供后续训练校对模型使用。
3. **本地存储**：将数据集保存在工程目录下的独立子目录中，方便后续导出。)prompt";

const char* kLearnSystemPrompt =
    "你是用户语言风格分析助手。请根据用户的多条真实语音听写历史，提炼用户的个人语言习惯和高频关键词。\n"
    "注意：严禁把口癖、语气词、感叹词、结巴或重复表达当作用户的个人风格。\n"
    "请严格按以下两行格式输出，不要输出任何多余解释：\n"
    "STYLE: <用不超过60个中文字概括用户的语气、表达节奏和中英混用习惯，例如：直白干脆、技术口吻、中英混说、自然清晰、不用客套公文腔>\n"
    "KEYWORDS: <用英文逗号分隔的8~15个用户常提到的专有名词、技术词或高频核心词，如 Typevoice, Typeless, Linux, C++, GPU, GUI>";

}  // namespace

bool isStructuredRequest(const std::string& text) {
    auto has = [&](std::initializer_list<const char*> cues) {
        return std::any_of(cues.begin(), cues.end(), [&](const char* cue) {
            return text.find(cue) != std::string::npos;
        });
    };
    if (text.size() < 60 || has({"不要分点", "不用分点", "不要分条", "不要列表", "不要用列表", "不要用 Markdown", "原样输出"})) {
        return false;
    }
    const bool request = has({"请", "帮我", "我想", "我希望", "我需要", "你要", "需求", "要求",
                              "需要你", "希望能", "要支持", "要加", "要改"});
    if (!request) return false;
    if (has({"第一", "第1", "一是"}) && has({"第二", "第2", "二是"})) return true;

#ifdef _WIN32
    // Conversation length alone should not turn a casual request into a specification.
    return has({"分点列出", "分条列出", "列成清单", "整理成列表", "整理成需求"});
#else
    // Unnumbered requests need both a task and a follow-up, not just a long utterance.
    return text.size() >= 180 &&
           has({"功能", "支持", "需求", "要求", "修改", "增加", "添加", "实现", "创建", "优化", "改一下", "改几个", "再加"}) &&
           has({"然后", "另外", "同时", "还有", "还要", "还需要", "最后", "后续", "另一个", "其次"});
#endif
}

PersonaEngine::PersonaEngine() = default;

fs::path PersonaEngine::personaDir() const {
#ifdef _WIN32
    return data_directory() / "persona";
#else
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.local/share/typevoice/persona") : "/tmp/typevoice_persona";
#endif
}

fs::path PersonaEngine::historyPath() const {
#ifdef _WIN32
    return data_directory() / "history.tsv";
#else
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.local/share/typevoice/history.tsv") : "";
#endif
}

void PersonaEngine::load() {
    std::lock_guard<std::mutex> lk(mtx_);
    auto dir = personaDir();
    std::error_code ec;
    fs::create_directories(dir, ec);

    user_keywords_ = readWholeFile(dir / "keywords.txt");
    style_profile_ = readWholeFile(dir / "style_profile.txt");
    app_rules_ = readWholeFile(dir / "app_rules.txt");
    if (app_rules_.empty()) {
        app_rules_ = kDefaultAppRules;
        writeWholeFile(dir / "app_rules.txt", app_rules_);
    }
    std::string meta = readWholeFile(dir / "meta.conf");
    if (!meta.empty()) {
        std::istringstream iss(meta);
        std::string line;
        while (std::getline(iss, line)) {
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trimStr(line.substr(0, eq));
            std::string v = trimStr(line.substr(eq + 1));
            if (k == "auto_learn") auto_learn_ = (v != "false" && v != "0");
            else if (k == "style_locked") style_locked_by_user_ = (v == "true" || v == "1");
        }
    }

    std::string learned_kw = readWholeFile(dir / "auto_keywords.txt");
    llm_learned_keywords_ = splitKeywordsList(learned_kw);

    loadHistoryLocked();

    std::cout << "[Typevoice Persona] Loaded " << history_texts_.size()
              << " history utterances, " << splitKeywordsList(user_keywords_).size()
              << " custom keywords, style_profile="
              << (style_profile_.empty() ? "(not learned yet)" : "ready") << std::endl;
}

void PersonaEngine::loadHistoryLocked() {
    history_texts_.clear();
    term_counts_.clear();

    auto hpath = historyPath();
    if (hpath.empty()) return;
    std::ifstream f(hpath);
    if (!f) return;

    std::string line;
    while (std::getline(f, line)) {
        if (line.empty()) continue;
        // Format: 7 cols (id\tdate\ttime\tlang\tms\ttext\traw_text), 6 cols, or legacy 4 cols
        std::vector<size_t> tabs;
        size_t pos = 0;
        while (tabs.size() < 6) {
            size_t t = line.find('\t', pos);
            if (t == std::string::npos) break;
            tabs.push_back(t);
            pos = t + 1;
        }
        std::string text;
        if (tabs.size() >= 6) {
            text = trimStr(line.substr(tabs[4] + 1, tabs[5] - tabs[4] - 1));
        } else if (tabs.size() >= 5) {
            text = trimStr(line.substr(tabs[4] + 1));
        } else if (!tabs.empty()) {
            text = trimStr(line.substr(tabs.back() + 1));
        }
        if (text.size() >= 6) {
            history_texts_.push_back(text);
            mineKeywordsFromTextLocked(text);
        }
    }
    // Keep most recent 250 utterances in memory
    if (history_texts_.size() > 250) {
        history_texts_.erase(history_texts_.begin(),
                             history_texts_.begin() + static_cast<std::ptrdiff_t>(history_texts_.size() - 250));
    }
}

void PersonaEngine::mineKeywordsFromTextLocked(const std::string& text) {
    // Mine English / technical words & acronyms (e.g., Typevoice, Typeless, Linux, GPU, C++, GGML, GitHub)
    std::string cur;
    for (size_t i = 0; i <= text.size(); ++i) {
        unsigned char c = (i < text.size()) ? static_cast<unsigned char>(text[i]) : 0;
        if (std::isalnum(c) || c == '+' || c == '#' || c == '-' || c == '.') {
            cur.push_back(static_cast<char>(c));
        } else {
            while (!cur.empty() && (cur.front() == '.' || cur.front() == '-')) cur.erase(cur.begin());
            while (!cur.empty() && (cur.back() == '.' || cur.back() == '-')) cur.pop_back();
            bool has_alpha = std::any_of(cur.begin(), cur.end(), [](unsigned char ch) { return std::isalpha(ch); });
            if (cur.size() >= 2 && cur.size() <= 24 && has_alpha) {
                std::string low = toLowerAscii(cur);
                if (!isEnglishStopword(low)) {
                    term_counts_[cur] += 1;
                }
            }
            cur.clear();
        }
    }
}

std::string PersonaEngine::buildAutoKeywordsStringLocked() const {
    std::vector<std::string> merged;
    std::unordered_set<std::string> seen;

    auto addUnique = [&](const std::string& kw) {
        std::string low = toLowerAscii(trimStr(kw));
        if (low.empty() || seen.count(low)) return;
        seen.insert(low);
        merged.push_back(trimStr(kw));
    };

    // Prioritize LLM-distilled domain keywords first
    for (const auto& kw : llm_learned_keywords_) {
        addUnique(kw);
        if (merged.size() >= 15) break;
    }

    // Add high-frequency technical/English terms appearing >= 2 times in history
    std::vector<std::pair<std::string, int>> freq(term_counts_.begin(), term_counts_.end());
    std::sort(freq.begin(), freq.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });
    for (const auto& kv : freq) {
        if (kv.second < 2) break;
        addUnique(kv.first);
        if (merged.size() >= 24) break;
    }

    std::string out;
    for (size_t i = 0; i < merged.size(); ++i) {
        if (i > 0) out += ", ";
        out += merged[i];
    }
    return out;
}

std::vector<std::string> PersonaEngine::retrieveSimilarLocked(const std::string& query, size_t max_k) const {
    if (history_texts_.empty() || query.size() < 6) return {};
    auto q_feats = extractFeatures(query);
    if (q_feats.empty()) return {};

    struct Scored {
        double score;
        size_t idx;
    };
    std::vector<Scored> candidates;
    candidates.reserve(history_texts_.size());

    for (size_t i = 0; i < history_texts_.size(); ++i) {
        const std::string& h = history_texts_[i];
        if (h == query || h.size() < 8 || h.size() > 260) continue;
        auto h_feats = extractFeatures(h);
        if (h_feats.empty()) continue;

        size_t inter = 0;
        for (const auto& f : q_feats) {
            if (h_feats.count(f)) ++inter;
        }
        if (inter == 0) continue;
        double jaccard = static_cast<double>(inter) /
                         static_cast<double>(q_feats.size() + h_feats.size() - inter);
        // Slight recency bonus
        double recency = 0.02 * (static_cast<double>(i) / static_cast<double>(history_texts_.size()));
        if (jaccard >= 0.07) {
            candidates.push_back({jaccard + recency, i});
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const Scored& a, const Scored& b) {
        return a.score > b.score;
    });

    std::vector<std::string> result;
    for (const auto& c : candidates) {
        result.push_back(history_texts_[c.idx]);
        if (result.size() >= max_k) break;
    }
    return result;
}

std::string PersonaEngine::matchAppRuleLocked(const std::string& active_app) const {
    if (active_app.empty() || app_rules_.empty()) return "";
    std::string raw_low = toLowerAscii(trimStr(active_app));
    std::string cat = classifyAppCategory(active_app);

    std::string cat_match;
    std::istringstream iss(app_rules_);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trimStr(line);
        if (t.empty()) continue;
        size_t sep = t.find("=>");
        size_t sep_len = 2;
        if (sep == std::string::npos) {
            sep = t.find(':');
            sep_len = 1;
        }
        if (sep == std::string::npos) continue;
        std::string key = toLowerAscii(trimStr(t.substr(0, sep)));
        std::string val = trimStr(t.substr(sep + sep_len));
        if (key.empty() || val.empty()) continue;
        // Exact app name match takes highest priority
        if (raw_low.find(key) != std::string::npos) {
            return val;
        }
        if (!cat.empty() && key == cat && cat_match.empty()) {
            cat_match = val;
        }
    }
    return cat_match;
}

std::string PersonaEngine::buildSystemPrompt(const std::string& raw_text, const std::string& active_app) const {
    std::lock_guard<std::mutex> lk(mtx_);

    std::ostringstream ss;
    const bool structured = isStructuredRequest(raw_text);
    if (!structured) ss << kCorePolishRules;

    // 1. Combine user-configured keywords & auto-mined keywords
    std::string auto_kw = buildAutoKeywordsStringLocked();
    if (!user_keywords_.empty() || !auto_kw.empty()) {
        ss << "\n\n【用户常用关键词与专属纠错（遇到谐音或拆词请优先对齐为以下写法）】\n";
        if (!user_keywords_.empty()) {
            ss << "用户指定：" << user_keywords_ << "\n";
        }
        if (!auto_kw.empty()) {
            ss << "常用高频词：" << auto_kw << "\n";
        }
    }

    // 2. Per-app scene style adaptation
    std::string app_rule = matchAppRuleLocked(active_app);
    if (!app_rule.empty()) {
        ss << "\n【当前应用输入场景（" << active_app << "）】\n"
           << app_rule << "\n";
    }

    // 3. Personal speaking style profile
    if (!style_profile_.empty()) {
        ss << "\n【用户个人语气偏好（仅用于保持自然语气，仍必须彻底删除所有口癖语气词和结巴重复）】\n"
           << style_profile_ << "\n";
    }

#ifdef _WIN32
    // Do not feed unreviewed near-duplicate transcripts back as example answers.
    ss << correction_style() << correction_context(raw_text);
#endif

    // The structured prompt already contains format examples. More history can
    // crowd out the dictation or leak unrelated details into the list.
    if (structured) {
        ss << kStructuredPolishRules;
        // The link restriction in the document example can otherwise get
        // copied into unrelated feature requests by the small model.
        if (raw_text.find("链接") != std::string::npos &&
            (raw_text.find("文档") != std::string::npos ||
             toLowerAscii(raw_text).find("readme") != std::string::npos)) {
            ss << kDocumentExample;
        }
        ss << kFeatureExample;
        return ss.str();
    }

#ifndef _WIN32
    // 4. Real-time few-shot similar past utterances from the user
    auto examples = retrieveSimilarLocked(raw_text, 2);
    if (!examples.empty()) {
        ss << "\n【用户近期相似表达参考（仅用于对齐措辞与风格，严禁照抄其中未提及的内容）】\n";
        for (const auto& ex : examples) {
            ss << "- " << ex << "\n";
        }
    }

#endif
    return ss.str();
}

namespace {

int cnDigitVal(const std::string& ch) {
    if (ch == "零" || ch == "〇") return 0;
    if (ch == "一") return 1;
    if (ch == "二" || ch == "两") return 2;
    if (ch == "三") return 3;
    if (ch == "四") return 4;
    if (ch == "五") return 5;
    if (ch == "六") return 6;
    if (ch == "七") return 7;
    if (ch == "八") return 8;
    if (ch == "九") return 9;
    return -1;
}

bool isCnNumToken(const std::string& ch) {
    return cnDigitVal(ch) >= 0 || ch == "十" || ch == "百" || ch == "千";
}

// Parse a Chinese integer token sequence (supports both positional "一二"->"12" and compound "十二"->"12", "八十"->"80", "一百二十"->"120")
bool parseCnInt(const std::vector<std::string>& chars, size_t lo, size_t hi, std::string& out) {
    if (lo >= hi) return false;
    bool has_unit = false;
    for (size_t i = lo; i < hi; ++i) {
        if (chars[i] == "十" || chars[i] == "百" || chars[i] == "千") {
            has_unit = true;
            break;
        }
    }
    if (!has_unit) {
        std::string digits;
        for (size_t i = lo; i < hi; ++i) {
            int d = cnDigitVal(chars[i]);
            if (d < 0) return false;
            digits.push_back(static_cast<char>('0' + d));
        }
        out = digits;
        return !out.empty();
    }

    int total = 0;
    int cur = 0;
    for (size_t i = lo; i < hi; ++i) {
        const std::string& c = chars[i];
        int d = cnDigitVal(c);
        if (d >= 0) {
            cur = d;
        } else if (c == "十") {
            total += (cur == 0 ? 1 : cur) * 10;
            cur = 0;
        } else if (c == "百") {
            total += (cur == 0 ? 1 : cur) * 100;
            cur = 0;
        } else if (c == "千") {
            total += (cur == 0 ? 1 : cur) * 1000;
            cur = 0;
        } else {
            return false;
        }
    }
    total += cur;
    out = std::to_string(total);
    return true;
}

bool isAsciiTechUnitStart(const std::vector<std::string>& chars, size_t idx) {
    if (idx >= chars.size()) return false;
    const std::string& c = chars[idx];
    if (c.size() != 1) return false;
    char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(c[0])));
    if (ch == 'G' || ch == 'M' || ch == 'K' || ch == 'B' || ch == 'T' || ch == 'W') return true;
    // Check 2-char lowercase/mixed units: ms, px, hz, fps
    if (idx + 1 < chars.size() && chars[idx + 1].size() == 1) {
        std::string two;
        two.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c[0]))));
        two.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(chars[idx + 1][0]))));
        if (two == "ms" || two == "px" || two == "hz" || two == "fp") return true;
    }
    return false;
}

// Deterministic Chinese-to-Arabic ITN for decimals/versions ("六点三"->"6.3", "二点五点一"->"2.5.1"),
// percentages ("百分之八十"->"80%"), and tech units ("一点七B"->"1.7B", "四G"->"4G").
// Preserves idioms like "一下", "一起", "一个", "第一", "一点儿".
std::string normalizeChineseNumbers(const std::string& text) {
    auto chars = splitUtf8Chars(text);
    const size_t n = chars.size();
    std::string out;
    out.reserve(text.size());

    size_t i = 0;
    while (i < n) {
        // 1. Percentage: "百分之" + Chinese number (optional "点" + digits)
        if (i + 3 < n && chars[i] == "百" && chars[i + 1] == "分" && chars[i + 2] == "之" &&
            isCnNumToken(chars[i + 3])) {
            size_t j = i + 3;
            while (j < n && isCnNumToken(chars[j])) ++j;
            std::string int_part;
            if (parseCnInt(chars, i + 3, j, int_part)) {
                std::string num = int_part;
                size_t end_idx = j;
                if (j + 1 < n && chars[j] == "点" && cnDigitVal(chars[j + 1]) >= 0) {
                    size_t k = j + 1;
                    std::string frac;
                    while (k < n && cnDigitVal(chars[k]) >= 0) {
                        frac.push_back(static_cast<char>('0' + cnDigitVal(chars[k])));
                        ++k;
                    }
                    if (!frac.empty()) {
                        num += "." + frac;
                        end_idx = k;
                    }
                }
                out += num + "%";
                i = end_idx;
                continue;
            }
        }

        // 2. Decimal / version number: <cn_num> "点" <cn_digits> ("点" <cn_digits>)*
        if (isCnNumToken(chars[i])) {
            size_t j = i;
            while (j < n && isCnNumToken(chars[j])) ++j;

            if (j + 1 < n && chars[j] == "点" && cnDigitVal(chars[j + 1]) >= 0) {
                // Parse integer part + one or more ".digits" parts
                std::string int_part;
                if (parseCnInt(chars, i, j, int_part)) {
                    std::string ver = int_part;
                    size_t cur = j;
                    int dots = 0;
                    while (cur + 1 < n && chars[cur] == "点" && cnDigitVal(chars[cur + 1]) >= 0) {
                        size_t k = cur + 1;
                        std::string seg;
                        while (k < n && cnDigitVal(chars[k]) >= 0) {
                            seg.push_back(static_cast<char>('0' + cnDigitVal(chars[k])));
                            ++k;
                        }
                        if (seg.empty()) break;
                        ver += "." + seg;
                        cur = k;
                        ++dots;
                    }
                    // Avoid converting clock times like "六点三十分" / "三点钟" / "六点三十"
                    bool is_clock = (cur < n && (chars[cur] == "分" || chars[cur] == "钟" ||
                                                 chars[cur] == "半" || chars[cur] == "十"));
                    if (dots > 0 && !is_clock) {
                        out += ver;
                        i = cur;
                        continue;
                    }
                }
            }

            // 3. Chinese integer directly before an ASCII tech unit (e.g. "四G", "十六G", "八B", "六十FPS")
            if (j < n && isAsciiTechUnitStart(chars, j)) {
                std::string int_part;
                if (parseCnInt(chars, i, j, int_part)) {
                    out += int_part;
                    i = j;
                    continue;
                }
            }
        }

        out += chars[i];
        ++i;
    }
    return out;
}

}  // namespace

std::string PersonaEngine::applyUserReplacements(const std::string& text) const {
    if (text.empty()) return text;

    std::string out = normalizeChineseNumbers(text);
#ifdef _WIN32
    out = format_school_labels(out);
#endif

    std::vector<std::pair<std::string, std::string>> rules;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        for (const auto& item : splitKeywordsList(user_keywords_)) {
            size_t sep = item.find("=>");
            size_t sep_len = 2;
            if (sep == std::string::npos) {
                sep = item.find("->");
                sep_len = 2;
            }
            if (sep == std::string::npos) {
                sep = item.find("\xE2\x86\x92");  // UTF-8 "→"
                sep_len = 3;
            }
            if (sep == std::string::npos) continue;
            std::string lhs = trimStr(item.substr(0, sep));
            std::string rhs = trimStr(item.substr(sep + sep_len));
            if (!lhs.empty() && !rhs.empty() && lhs != rhs) {
                rules.emplace_back(std::move(lhs), std::move(rhs));
            }
        }
    }
    if (rules.empty()) return out;

    // Longest-match first so multi-word phrases replace before shorter substrings
    std::sort(rules.begin(), rules.end(), [](const auto& a, const auto& b) {
        return a.first.size() > b.first.size();
    });

    for (const auto& [lhs, rhs] : rules) {
        std::string low_lhs = toLowerAscii(lhs);
        std::string low_out = toLowerAscii(out);
        size_t pos = 0;
        std::string next;
        bool replaced = false;
        while (true) {
            size_t found = low_out.find(low_lhs, pos);
            if (found == std::string::npos) {
                if (replaced) next.append(out, pos, std::string::npos);
                break;
            }
            next.append(out, pos, found - pos);
            next.append(rhs);
            pos = found + lhs.size();
            replaced = true;
        }
        if (replaced) out = std::move(next);
    }
    return out;
}

void PersonaEngine::saveLocked() const {
    auto dir = personaDir();
    std::error_code ec;
    fs::create_directories(dir, ec);

    writeWholeFile(dir / "keywords.txt", user_keywords_);
    writeWholeFile(dir / "style_profile.txt", style_profile_);
    writeWholeFile(dir / "app_rules.txt", app_rules_);

    std::string auto_kw_str;
    for (size_t i = 0; i < llm_learned_keywords_.size(); ++i) {
        if (i > 0) auto_kw_str += ", ";
        auto_kw_str += llm_learned_keywords_[i];
    }
    writeWholeFile(dir / "auto_keywords.txt", auto_kw_str);

    std::ostringstream meta;
    meta << "auto_learn=" << (auto_learn_ ? "true" : "false") << "\n"
         << "style_locked=" << (style_locked_by_user_ ? "true" : "false") << "\n";
    writeWholeFile(dir / "meta.conf", meta.str());
}

void PersonaEngine::recordUtterance(const std::string& final_text, const LlmCallFn& llm_fn) {
    bool should_learn = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        std::string t = trimStr(final_text);
        if (t.size() < 6) return;

        history_texts_.push_back(t);
        if (history_texts_.size() > 250) {
            history_texts_.erase(history_texts_.begin());
        }
        mineKeywordsFromTextLocked(t);
        ++new_since_learn_;

        if (auto_learn_ && new_since_learn_ >= 5 && history_texts_.size() >= 5) {
            new_since_learn_ = 0;
            should_learn = true;
        }
    }

    if (should_learn && llm_fn && !learning_in_progress_.exchange(true)) {
        std::thread([this, llm_fn]() {
            std::string summary;
            learnFromHistory(llm_fn, summary);
            learning_in_progress_.store(false);
        }).detach();
    }
}

void PersonaEngine::maybeInitialLearnAsync(const LlmCallFn& llm_fn) {
    bool need_init = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        need_init = auto_learn_ && style_profile_.empty() && history_texts_.size() >= 3;
    }
    if (need_init && llm_fn && !learning_in_progress_.exchange(true)) {
        std::thread([this, llm_fn]() {
            std::string summary;
            learnFromHistory(llm_fn, summary);
            learning_in_progress_.store(false);
        }).detach();
    }
}

bool PersonaEngine::learnFromHistory(const LlmCallFn& llm_fn, std::string& out_summary) {
    if (!llm_fn) return false;

    std::vector<std::string> recent;
    bool style_locked = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        // Reload history.tsv in case the desktop app added/edited entries
        loadHistoryLocked();
        style_locked = style_locked_by_user_;
        if (history_texts_.empty()) return false;
        size_t start = (history_texts_.size() > 25) ? (history_texts_.size() - 25) : 0;
        recent.assign(history_texts_.begin() + static_cast<std::ptrdiff_t>(start), history_texts_.end());
    }

    std::ostringstream user_msg;
    user_msg << "以下是用户最近的语音听写记录（共 " << recent.size() << " 条）：\n";
    for (size_t i = 0; i < recent.size(); ++i) {
        user_msg << (i + 1) << ". " << recent[i] << "\n";
    }
    user_msg << "\n请提炼用户的 STYLE 和 KEYWORDS。 /no_think";

    std::string resp = llm_fn(kLearnSystemPrompt, user_msg.str(), 256);
    if (resp.empty()) return false;

    std::string new_style;
    std::string new_kws;
    std::istringstream iss(resp);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trimStr(line);
        if (t.rfind("STYLE:", 0) == 0 || t.rfind("STYLE：", 0) == 0) {
            size_t pos = t.find(':');
            if (pos == std::string::npos) pos = t.find("：");
            new_style = trimStr(t.substr(pos + (t[pos] == ':' ? 1 : 3)));
        } else if (t.rfind("KEYWORDS:", 0) == 0 || t.rfind("KEYWORDS：", 0) == 0) {
            size_t pos = t.find(':');
            if (pos == std::string::npos) pos = t.find("：");
            new_kws = trimStr(t.substr(pos + (t[pos] == ':' ? 1 : 3)));
        }
    }

    if (new_style.empty() && new_kws.empty()) return false;

    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!new_style.empty() && !style_locked) {
            style_profile_ = new_style;
        }
        if (!new_kws.empty()) {
            auto parsed = splitKeywordsList(new_kws);
            if (!parsed.empty()) {
                llm_learned_keywords_ = std::move(parsed);
            }
        }
        saveLocked();
        out_summary = style_profile_;
    }

    std::cout << "[Typevoice Persona] Updated style profile: " << new_style
              << " | keywords: " << new_kws << std::endl;
    return true;
}

PersonaSnapshot PersonaEngine::getSnapshot() const {
    std::lock_guard<std::mutex> lk(mtx_);
    PersonaSnapshot snap;
    snap.auto_learn = auto_learn_;
    snap.keywords = user_keywords_;
    snap.auto_keywords = buildAutoKeywordsStringLocked();
    snap.style_profile = style_profile_;
    snap.app_rules = app_rules_;
    snap.history_count = static_cast<int>(history_texts_.size());
    return snap;
}

void PersonaEngine::updateUserSettings(bool auto_learn,
                                       const std::string& keywords,
                                       const std::string& style_profile,
                                       bool style_manually_edited,
                                       const std::string& app_rules,
                                       bool update_app_rules) {
    std::lock_guard<std::mutex> lk(mtx_);
    auto_learn_ = auto_learn;
    user_keywords_ = trimStr(keywords);
    if (update_app_rules) {
        std::string trimmed_rules = trimStr(app_rules);
        app_rules_ = trimmed_rules.empty() ? std::string(kDefaultAppRules) : trimmed_rules;
    }
    std::string trimmed_style = trimStr(style_profile);
    if (trimmed_style != style_profile_) {
        style_profile_ = trimmed_style;
        style_locked_by_user_ = style_manually_edited && !style_profile_.empty();
    } else if (style_profile_.empty()) {
        style_locked_by_user_ = false;
    }
    saveLocked();
}

}  // namespace typevoice
