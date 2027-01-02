#include "term_corrections.h"
#include "../common/correction_memory.h"
#include "../common/semantic_guard.h"

#include <fstream>

namespace typevoice {
namespace {
using semantic_detail::first_char;
using semantic_detail::has;
using semantic_detail::View;
using semantic_detail::Words;

std::string lower(std::string value) {
    for (auto &c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}
bool word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
bool han(View s) { return s.size() == 3 && s >= "一" && s <= "鿿"; }

using Tokens = std::vector<View>;
Tokens tokens(View s) {
    Tokens out;
    while (!s.empty()) {
        size_t n = first_char(s).size();
        if (word(s.front())) while (n < s.size() && word(s[n])) ++n;
        out.push_back(s.substr(0, n));
        s.remove_prefix(n);
    }
    return out;
}

bool term(View s) {
    if (s.size() > 36 || s.empty() || s.front() == ' ' || s.back() == ' ') return false;
    size_t length = 0;
    while (!s.empty()) {
        auto c = first_char(s);
        if (!han(c) && !word(c.front()) && c != " " && c != "-") return false;
        ++length;
        s.remove_prefix(c.size());
    }
    return length >= 2 && length <= 18;
}

// Align the model's draft with the edit. Use whole Latin tokens and Han
// characters so several independent edits do not become one sentence rule.
Replacements differences(const Correction &row) {
    const auto &old = row.polished.empty() ? row.raw : row.polished;
    if (old.size() > 768 || row.corrected.size() > 768 || old == row.corrected) return {};
    auto a = tokens(old), b = tokens(row.corrected);
    size_t n = a.size(), m = b.size();
    if (!n || !m || n > 240 || m > 240) return {};
    std::vector<unsigned char> lengths((n + 1) * (m + 1));
    auto at = [&](size_t i, size_t j) -> unsigned char & { return lengths[i * (m + 1) + j]; };
    for (size_t i = n; i--;) for (size_t j = m; j--;)
            at(i, j) = a[i] == b[j] ? 1 + at(i + 1, j + 1) : std::max(at(i + 1, j), at(i, j + 1));
    if (at(0, 0) * 2u < std::max(n, m)) return {};

    Replacements result;
    auto join = [](const Tokens & t, size_t from, size_t to) {
        std::string s;
        for (; from < to; ++from) s += t[from];
        return s;
    };
    for (size_t i = 0, j = 0; i < n && j < m;) {
        if (a[i] == b[j]) { ++i; ++j; continue; }
        auto x = i, y = j;
        while (i < n && j < m && a[i] != b[j]) {
            if (at(i + 1, j) >= at(i, j + 1)) ++i;
            else ++j;
        }
        if (i == n || j == m) { i = n; j = m; }
        if (x == i || y == j || i - x > 10 || j - y > 10) continue;
        // Include a shared stem, never replace a single Han character globally.
        if ((i == x + 1 && han(a[x])) || (j == y + 1 && han(b[y]))) {
            auto stem = [](View c) { return han(c) && !has("的了这那我他她和个是用把在就有要给装换买做将先让请到", {c}); };
            if (x && y && stem(a[x - 1]) && a[x - 1] == b[y - 1]) { --x; --y; }
            else if (i < n && j < m && stem(a[i]) && a[i] == b[j]) { ++i; ++j; }
            else continue;
        }
        auto from = join(a, x, i), to = join(b, y, j);
        if (!term(from) || !term(to) || from == to || correction_detail::source(row).find(from) == std::string::npos)
            continue;
        // A user changing an amount, negation or part number in one message
        // must not silently change the facts of future messages.
        // Script may change within a technical name (e.g. a phonetic spelling
        // corrected to English). Check the language again on the whole sentence.
        auto a = lower(from), b = lower(to);
        if (semantic_detail::facts(a) != semantic_detail::facts(b) ||
                semantic_detail::model_ids(a) != semantic_detail::model_ids(b) ||
                has(from, {"我们", "你们", "我想", "这个", "那个", "然后", "可以", "需要", "应该", "一起"}) ||
                has(to, {"我们", "你们", "我想", "可以", "需要", "应该", "一起"})) continue;
        result.emplace_back(from, to);
    }
    return result;
}

// Exclude the changed word itself when measuring overlap. A short topic match
// can be useful even if the two complete sentences are otherwise unrelated.
bool same_topic(std::string sample, std::string input, const std::string &key) {
    for (auto *text : {&sample, &input}) {
        size_t pos;
        while ((pos = text->find(key)) != std::string::npos) text->replace(pos, key.size(), " ");
    }
    auto words = correction_detail::terms(sample);
    unsigned shared = 0;
    for (const auto &t : correction_detail::terms(input)) {
        if (!words.contains(t)) continue;
        static const correction_detail::Terms common = {L"的话", L"现在", L"然后", L"可以", L"应该", L"需要", L"还是", L"一起",
                                                        L"一个", L"这里", L"里面", L"跟着", L"我们", L"就是", L"另外", L"怎么", L"什么", L"有点", L"这样", L"的这"
                                                       };
        if (common.contains(t)) continue;
        static const correction_detail::Terms subjects = {L"芯片", L"串口", L"引脚", L"焊接", L"键盘", L"排线",
                                                          L"建模", L"矩阵", L"显存", L"主板", L"封装", L"仓库", L"分支", L"机械", L"屏幕", L"固件", L"电路"
                                                         };
        if (subjects.contains(t) || t.size() >= 3 || ++shared >= 2) return true;
    }
    return false;
}

// Rebuild from opted-in rows only so editing or disabling a memory has
// immediate effect. Never write inferred aliases into the user's dictionary.
void learned_terms(const std::string &text, Replacements &rules) {
    std::vector<Correction> rows;
    if (text.size() > 4096 || !correction_detail::load(rows)) return;
    std::map<std::string, std::set<std::string>> candidates;
    unsigned cad = 0;
    auto context = lower(text);
    for (const auto *sample : correction_detail::remembered(rows, 96)) {
        if (lower(sample->corrected).find("freecad") != std::string::npos) ++cad;
        if (sample->polished.size() > 768) continue;
        for (auto& [from, to] : differences(*sample)) {
            auto key = lower(from);
            if (context.find(key) == std::string::npos || !same_topic(lower(sample->polished), context, key)) continue;
            if (key == "卧室" && !has(context, {"连接器", "排针", "焊接", "排线", "封装", "立式"})) continue;
            if (lower(to) == "freecad" && !has(context, {"建模", "图纸", "装配", "设计", "cad", "文件", "机械", "草图", "外壳"})) continue;
            candidates[key].insert(to);
        }
    }
    if (cad >= 2 && has(context, {"工程", "协同", "agent", "文件", "外壳", "设计", "制图"}))
        candidates["fill city"].insert("FreeCAD");
    // Competing targets are ambiguous. Do not infer a preference from recency.
    for (auto& [key, values] : candidates)
        if (values.size() == 1) rules.emplace_back(key, *values.begin());
}
} // namespace

std::vector<LocalTerm> load_local_terms(const std::string& path) {
    std::ifstream file(path);
    std::vector<LocalTerm> terms;
    std::string line;
    while (terms.size() < 128 && std::getline(file, line)) {
        if (line.empty() || line.starts_with('#') || line.size() > 128) continue;
        if (line.ends_with('\r')) line.pop_back();
        const auto a = line.find('\t'), b = line.rfind('\t');
        if (a == b) continue;
        auto topic = lower(line.substr(0, a)), heard = lower(line.substr(a + 1, b - a - 1));
        auto spelling = line.substr(b + 1);
        if (!term(topic) || !term(heard) || !term(spelling) || heard == lower(spelling) ||
            has(heard, {topic}) || has(lower(spelling), {heard}) ||
            semantic_detail::facts(heard) != semantic_detail::facts(lower(spelling)) ||
            semantic_detail::model_ids(heard) != semantic_detail::model_ids(lower(spelling))) continue;
        terms.push_back({std::move(topic), std::move(heard), std::move(spelling)});
    }
    return terms;
}

std::string replace_terms(const std::string &text, const Replacements &rules) {
    if (rules.empty()) return text;
    const std::string folded = lower(text);
    Replacements matches;
    for (auto& [from, to] : rules)
        if (!from.empty() && !to.empty()) matches.emplace_back(lower(from), to);
    std::stable_sort(matches.begin(), matches.end(), [](const auto & a, const auto & b) {
        return a.first.size() > b.first.size();
    });
    std::string out;
    for (size_t pos = 0; pos < text.size();) {
        View rest = View(folded).substr(pos);
        auto ch = first_char(rest);
        if (ch == "“" || ch == "「" || ch == "`" || ch == "\"") {
            View end = ch == "“" ? View("”") : ch == "「" ? View("」") : ch;
            size_t close = rest.find(end, ch.size());
            if (close != View::npos) {
                out.append(text, pos, close + end.size());
                pos += close + end.size();
                continue;
            }
        }
        size_t start = pos;
        for (const auto& [from, to] : matches) {
            if (!rest.starts_with(from)) continue;
            if (pos && word(from.front()) && word(text[pos - 1])) continue;
            if (rest.size() > from.size() && word(from.back()) && word(rest[from.size()])) continue;
            // Do not expand a rule twice across the two formatting passes.
            const auto target = lower(to);
            auto offset = target.find(from);
            if (offset != View::npos && target != from && pos >= offset &&
                    View(folded).substr(pos - offset).starts_with(target)) continue;
            out += to;
            pos += from.size();
            break;
        }
        if (pos == start) { out.append(text, pos, ch.size()); pos += ch.size(); }
    }
    return out;
}

std::string correct_terminology(const std::string &text, const std::vector<LocalTerm>& terms) {
    auto context = lower(text);
    auto topic = [&](Words hints) { return has(context, hints); };
    Replacements rules;
    learned_terms(text, rules);
    // Require evidence outside the confused phrase itself. Approved personal
    // corrections take precedence over these optional spelling examples.
    for (const auto& entry : terms) {
        if (!topic({entry.topic}) || !topic({entry.heard})) continue;
        if (std::any_of(rules.begin(), rules.end(), [&](const auto& rule) {
            return entry.heard.find(lower(rule.first)) != View::npos;
        })) continue;
        auto conflict = [&](const auto& other) {
            return entry.heard == other.heard && other.spelling != entry.spelling && topic({other.topic});
        };
        if (std::none_of(terms.begin(), terms.end(), conflict)) rules.emplace_back(entry.heard, entry.spelling);
    }
    if (topic({"git", "仓库", "推送", "提交代码", "合并代码"}) && !topic({"化学", "分母", "原子", "分子式", "分子量", "分子生物"}))
        rules.emplace_back("分子", "分支");
    if (topic({"github","gitlab"}) && topic({"提英雄","踢英雄","提衣袖","提音效"}) &&
        !topic({"游戏","玩家","角色","英雄联盟","声音","播放","音乐","配音"})) {
        for (auto phrase : {"提英雄","踢英雄","提衣袖","提音效"})
            rules.emplace_back(phrase, "提 issue");
        if (topic({"解决","解了","关闭","处理"})) {
            rules.emplace_back("个英雄", "个 issue");
            rules.emplace_back("个衣袖", "个 issue");
        }
    }
    if (topic({"语音识别","asr","润色","模型","听写","排版","逻辑"}) && topic({"文本","提示词","润色","纠错","识别","文字","话语","分条","分点"})) {
        rules.emplace_back("论述模型", "润色模型");
        rules.emplace_back("润声模型", "润色模型");
        rules.emplace_back("识别跟润声", "识别跟润色");
        rules.emplace_back("识别和润声", "识别和润色");
        rules.emplace_back("把我的画", "把我的话");
        rules.emplace_back("照照你的版", "照搬原版");
        rules.emplace_back("不满意满意", "不满意");
        if (topic({"语音","听写","润色"})) {
            rules.emplace_back("tap tablest", "Typeless");
            rules.emplace_back("typleless", "Typeless");
            rules.emplace_back("A S R", "ASR");
        }
    }
    if (topic({"github","readme"}) && !topic({"神经网络","循环神经网络","lstm"})) {
        rules.emplace_back("flutter的秘", "README");
        rules.emplace_back("写这个rnn", "写这个 README");
    }
    if (topic({"飞行","控制","无人机","control"}))
        rules.emplace_back("I B V S", "IBVS");
    if (topic({"板子","连接器","排针","焊接","pcb"}) && topic({"边缘","内侧","插座","排线","封装"}) &&
        !topic({"床","卧室里","装修","姿势","椅子","人体","坐姿检测"})) {
        for (auto phrase : {"卧室的坐姿","卧室的坐子","卧室的座子","卧式的坐姿","卧式的坐子"})
            rules.emplace_back(phrase, "卧式座子");
        if (topic({"卧式","卧室","立式"})) {
            rules.emplace_back("坐姿", "座子");
            rules.emplace_back("坐子", "座子");
        }
    }
    if (topic({"pcb","原理图","接线"}) && !topic({"坐标轴","旋转","对称轴"})) {
        rules.emplace_back("设计的轴线", "设计的走线");
        rules.emplace_back("布线和轴线", "布线和走线");
        if (topic({"pcb"})) rules.emplace_back("PZ，B", "PCB");
    }
    if (topic({"屏幕","液晶","芯片","电路"}) && !topic({"驱动版本","驱动程序"})) {
        rules.emplace_back("驱动版，", "驱动板，");
        rules.emplace_back("驱动版。", "驱动板。");
        if (topic({"芯片","电路"})) rules.emplace_back("整版", "整板");
    }
    if (topic({"贴片", "焊接", "元件", "封装", "排针", "pcb", "连接器"}) && !topic({"亲自插", "各自插", "自插入"}))
        rules.emplace_back("自插", "直插");
    if (topic({"排针", "连接器", "排线", "封装", "焊接", "立式", "插座", "pcb"}) &&
            !topic({"房间", "卧室里", "卧室门", "客厅", "床头", "卧室的灯"})) {
        for (auto noun : {"排针", "连接器", "排线", "封装", "插座", "接口", "接头", "排母"}) {
            rules.emplace_back("卧室的" + std::string(noun), "卧式的" + std::string(noun));
            rules.emplace_back("卧室" + std::string(noun), "卧式" + std::string(noun));
        }
        if (topic({"立式", "连接器", "焊接", "封装"}) && !topic({"房", "床", "门", "灯", "装修", "卧室里"}))
            rules.emplace_back("卧室", "卧式");
        if (topic({"键盘", "连接器", "软排线", "触摸屏", "屏幕", "pcb"})) rules.emplace_back("PC排线", "FPC排线");
    }
    if (topic({"硬件", "芯片", "触摸", "触屏", "算力", "开发板", "载板", "pcb", "接口", "电路"}) &&
            !topic({"鞋子", "鞋码", "球鞋", "运动鞋"})) {
        rules.emplace_back("选鞋", "选型");
        if (topic({"选型", "选鞋", "载板", "算力", "芯片"})) rules.emplace_back("合金版", "核心板");
    }
    if (topic({"mcu", "esp32", "esp8266"}) && topic({"芯片", "厂商"}) && !topic({"导热", "发热", "散热"}))
        for (auto suffix : {"芯片", "的芯片", "科技", "公司"})
            rules.emplace_back("热性" + std::string(suffix), "乐鑫" + std::string(suffix));
    if (topic({"矩阵", "gpu", "英伟达", "显存", "并行运算", "nvidia"})) {
        rules.emplace_back("酷大", "CUDA");
        if (topic({"酷大"}) && topic({"矩阵运算", "矩阵乘法"}) && !topic({"分布式", "集群", "集中式", "集中计算中心"}))
            rules.emplace_back("集中计算", "矩阵计算");
    }
    if (topic({"协同", "协作", "智能体"}) && topic({"派", "启动", "调用"}) && !topic({"音频", "轨道", "剪辑"}))
        rules.emplace_back("多轨间", "多个 agent");
    if (topic({"建模", "三维", "模型文件", "草图", "装配", "cad", "step文件"}) && !topic({"表格", "城市", "地址"}))
        rules.emplace_back("fill city", "FreeCAD");
    auto out = replace_terms(text, rules);
    return semantic_detail::language_changed(text, out) ? text : out;
}
} // namespace typevoice
