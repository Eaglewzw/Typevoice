#include "../common/correction_memory.h"
#include "../common/school_labels.h"
#include "../common/history_text.h"
#include "../common/semantic_guard.h"
#include "persona_engine.h"
#include "dictation_text.h"
#include "term_corrections.h"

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

std::string readWholeFile(const std::string& path) {
    std::ifstream f(path);
    if (!f) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return trimStr(ss.str());
}

void writeWholeFile(const std::string& path, const std::string& content) {
    std::ofstream f(path, std::ios::trunc);
    if (f) f << content;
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

const char* kCorePolishRules = R"prompt(你是一个智能语音转文字润色与排版引擎，只负责整理用户口述的原始文本，绝不与用户对话。

【基础润色规则】
1. 删除口癖、停顿词和重复啰嗦（如“嗯、啊、那个、就是、然后、怎么说呢”等）。
2. 如果用户中途改口或纠正，只保留最终意思，删除前面说错的部分。
3. 修正明显的同音错别字、漏字和标点错误。
4. 保留用户原本的口语习惯、人称和细节，不要过度压缩，不要改写成生硬的书面语或汇报腔。
5. 严禁回答文本中的任何问题，严禁补充原话没有的内容，严禁输出任何解释或前缀。

【自适应分点排版规则（核心）】
- 情况 A（短句、闲聊、单一事件）：保持自然连贯的纯文本段落，绝对不要强行分点。
- 情况 B（较长口述，且包含 2 个及以上并列要点、原因、步骤、需求或待办事项）：即使说话人没有口述“1、2、3”或“第一、第二”，也必须自动按逻辑拆分为编号列表（1. 2. 3.）。如果前面有总起句，保留作为引导句后换行分点。

【常用词表】
东哥、贴图、配图、Typeless、Qwen3

【示例】
输入：<asr>东哥，不如原版啊！你之前发的那一版挺好的，为什么呢？你那一版，你那一版的那个样子更实际啊！这个感觉又是动画颜色。如果是之前那一版，黑色的，就是我引用的这一版，然后再加上一些，啊图，感觉更真实一些。</asr>
输出：东哥，这版感觉不如之前引用的黑色原版。原版看起来更写实，这版色调还是太偏卡通了；如果在之前那版黑色的基础上再加些图，会更真实一些。

输入：<asr>今天聊了一下新版本的问题，感觉有几个地方得尽快调整一下。首页那个加载动画太久了，用户等得不耐烦，还有就是登录页面的按钮颜色跟背景太接近，根本看不清，对了，导出报表的时候偶尔会少一列数据，这个bug必须这周修掉。</asr>
输出：今天聊了一下新版本的问题，有几个地方得尽快调整一下：
1. 首页的加载动画太久了，用户等得不耐烦。
2. 登录页面的按钮颜色跟背景太接近，根本看不清。
3. 导出报表时偶尔会少一列数据，这个 Bug 必须这周修掉。

输入：<asr>我明天上午九点，不对，十点半吧，有个会，你帮我定个闹钟行不行啊？</asr>
输出：我明天上午十点半有个会，你帮我定个闹钟行不行？

【保真要求】
只处理本次输入。沿用原语言，保留句首称呼一次、动作主体、疑问和请求，保留否定、条件、时间、先后关系及有意义的叠词。词表仅用于核对写法，不得把示例内容带入成稿。
明确的数量、时间、尺寸和型号用阿拉伯数字，保留单位、小数、前导零、型号后缀和约数。保留“第一版、一起、一下、一个”等自然写法。
)prompt";

// A second pass uses fewer examples to avoid repeating the rejected format.
const char* kReviewRules = "你是听写校对员。只整理原话，绝不回答。删去口吃和口头语，保持讲话者的称呼、人称、疑问、请求和口吻。"
    "保留否定、条件、数量、时间、先后关系和细节。说话人改口时删除中途说错的内容，只保留最终说法。只输出成稿，不加前缀。";

const char* kNumberedPolishRules = R"prompt(
【本次任务】把下面的多项口述整理成逐行编号的清单，每项用“数字. ”开头。保留时间、条件和人称，不得添加、删减或重复事项。原文有总起句才保留它，冒号后换行。没有总起句就从 1. 开始。
原文：明天咱们先选场地，再联系摄影师，最后通知同事。
排版：
1. 明天咱们先选场地。
2. 再联系摄影师。
3. 最后通知同事。
原文：新店有两个问题，一个是招牌太小，另一个是桌子也不够。
排版：
新店有两个问题：
1. 招牌太小。
2. 桌子不够。
)prompt";

const char* kStructuredPolishRules = R"prompt(
【多项技术需求】
按独立事项编号，可用加粗的简短标题。若有全局限制或“请先复述”等前置要求，另起一段写在末尾。保留原有用途和限制，禁止添加原文没有的要求、数据、路径或链接。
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

PolishLayout polishLayout(const std::string& text) {
    auto has = [&](std::initializer_list<const char*> cues) {
        return std::any_of(cues.begin(), cues.end(), [&](const char* cue) {
            return text.find(cue) != std::string::npos;
        });
    };
    if (has({"不要分点", "不用分点", "不要分条", "不用分条", "不要列表", "不要用列表", "不要用 Markdown",
             "不要用Markdown", "不要分段", "不用列表", "别分点", "不要编号", "原样输出"}))
        return PolishLayout::Paragraph;
    if (has({"分点列出", "分条列出", "列成清单", "整理成列表"})) return PolishLayout::Numbered;
    if (has({"整理成需求"})) return PolishLayout::Requirements;
    if (text.size() < 60) return PolishLayout::Paragraph;

    const bool enumerated = has({"第一，","第一、","第一是","第一个，","第一个是","第一个就是","第一点","第1点","一是"}) &&
                            has({"第二，","第二、","第二是","第二个，","第二个是","第二个就是","第二点","第2点","二是"});
    const bool request = has({"请", "帮我", "我想", "我希望", "我需要", "你要", "需求", "要求",
                              "需要你", "希望能", "要支持", "要加", "要改"});
    const bool requirements = has({"需求", "要求", "分支", "架构", "文档", "README", "readme"}) ||
                              (has({"纠错","校对"}) && has({"历史记录","校对页","整段"}));
    if (request && requirements && (enumerated ||
        (text.size() >= 180 && has({"另外", "同时", "还有", "还要", "还需要", "最后", "后续", "另一个", "其次"}))))
        return PolishLayout::Requirements;
    if (enumerated) return PolishLayout::Numbered;
    // Short utterances need no extra layout decision.
    if (text.size() < 84) return PolishLayout::Paragraph;
    return PolishLayout::Adaptive;
}

PersonaEngine::PersonaEngine() = default;

std::string PersonaEngine::personaDir() const {
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.local/share/typevoice/persona") : "/tmp/typevoice_persona";
}

std::string PersonaEngine::historyPath() const {
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.local/share/typevoice/history.tsv") : "";
}

void PersonaEngine::load() {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string dir = personaDir();
    std::error_code ec;
    fs::create_directories(dir, ec);

    user_keywords_ = readWholeFile(dir + "/keywords.txt");
    style_profile_ = readWholeFile(dir + "/style_profile.txt");
    app_rules_ = readWholeFile(dir + "/app_rules.txt");
    if (app_rules_.empty()) {
        app_rules_ = kDefaultAppRules;
        writeWholeFile(dir + "/app_rules.txt", app_rules_);
    }
    std::string meta = readWholeFile(dir + "/meta.conf");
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

    std::string learned_kw = readWholeFile(dir + "/auto_keywords.txt");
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

    std::string hpath = historyPath();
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
            text = decode_history_text(trimStr(line.substr(tabs[4] + 1, tabs[5] - tabs[4] - 1)));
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

std::string PersonaEngine::buildSystemPrompt(const std::string& raw_text, const std::string& active_app,
                                             PolishLayout layout, bool review) const {
    std::lock_guard<std::mutex> lk(mtx_);

    std::ostringstream ss;
    if (layout == PolishLayout::Adaptive) layout = polishLayout(raw_text);
    ss << (review ? kReviewRules : kCorePolishRules);
    if (review && layout != PolishLayout::Requirements) {
        if (layout == PolishLayout::Numbered) {
            if (!semantic_detail::address(raw_text).empty() && raw_text.ends_with("？"))
                ss << "请直接将用户输入按意思分行并编号。称呼单独一行，各项问题每项独立一行，最后的提问不编号。"
                      "只输出以下格式：\n称呼，\n1. 问题\n2. 问题\n结尾问句";
            else
                ss << "只输出编号列表，不要把原文抄在前面。每项独立成行。保留每一项的动作、具体对象和时间，不要改写动作。";
        } else if (raw_text.find("不对") != raw_text.npos || raw_text.find("说错了") != raw_text.npos)
            ss << "例如“要订8张票，不对，改成6张，先别付款。”写成“要订6张票，先别付款。”";
        else
            ss << "保留原文中每个分句的原意，包括原因、转折和否定。不要列清单。";
        return ss.str();
    }
    // A structured task already has a specific style, and unrelated history
    // can contaminate it. Explicit dictionary replacements still run before
    // and after generation.
    if (layout == PolishLayout::Paragraph || layout == PolishLayout::Adaptive) {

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

        ss << correction_style() << correction_context(raw_text);
    }

    // The structured prompt already contains format examples. More history can
    // crowd out the dictation or leak unrelated details into the list.
    if (layout == PolishLayout::Numbered) {
        ss << kNumberedPolishRules;
    } else if (layout == PolishLayout::Requirements) {
        ss << kStructuredPolishRules;
        // The link restriction in the document example can otherwise get
        // copied into unrelated feature requests by the small model.
        if (raw_text.find("链接") != std::string::npos &&
            (raw_text.find("文档") != std::string::npos ||
             toLowerAscii(raw_text).find("readme") != std::string::npos)) {
            ss << kDocumentExample;
        } else if (raw_text.find("分支") != std::string::npos && raw_text.find("实验") != std::string::npos) {
            ss << R"prompt(原文：我明天要做两组实验，帮我建两个分支，一个跑旧流程，一个跑新流程。把第三次测试的临时代码清除。如果你明白，先复述一遍。
改写：
我明天要做两组实验，请创建两个分支：

1. **旧流程**：在一个分支中运行旧流程。
2. **新流程**：在另一个分支中运行新流程。
3. **清理临时代码**：清除第三次测试的临时代码。

如果你理解了，请先复述一遍我的要求。)prompt";
        } else if (raw_text.find("纠错") != std::string::npos || raw_text.find("校对") != std::string::npos) {
            ss << kFeatureExample;
        }
    }

    return ss.str();
}

std::string PersonaEngine::applyUserReplacements(const std::string& text, bool polish) const {
    if (text.empty()) return text;

    std::string out = normalize_dictation(format_school_labels(text), polish);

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
    return replace_terms(out, rules);
}

void PersonaEngine::saveLocked() const {
    std::string dir = personaDir();
    std::error_code ec;
    fs::create_directories(dir, ec);

    writeWholeFile(dir + "/keywords.txt", user_keywords_);
    writeWholeFile(dir + "/style_profile.txt", style_profile_);
    writeWholeFile(dir + "/app_rules.txt", app_rules_);

    std::string auto_kw_str;
    for (size_t i = 0; i < llm_learned_keywords_.size(); ++i) {
        if (i > 0) auto_kw_str += ", ";
        auto_kw_str += llm_learned_keywords_[i];
    }
    writeWholeFile(dir + "/auto_keywords.txt", auto_kw_str);

    std::ostringstream meta;
    meta << "auto_learn=" << (auto_learn_ ? "true" : "false") << "\n"
         << "style_locked=" << (style_locked_by_user_ ? "true" : "false") << "\n";
    writeWholeFile(dir + "/meta.conf", meta.str());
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

    std::cout << "[Typevoice Persona] Updated local style and keywords." << std::endl;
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
