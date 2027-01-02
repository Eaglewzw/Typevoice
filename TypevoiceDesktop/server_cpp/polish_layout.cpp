#include "polish_layout.h"
#include "semantic_guard.h"

#include <cctype>
#include <charconv>
#include <vector>

namespace typevoice {
namespace {
using semantic_detail::View;
using semantic_detail::first_char;
using semantic_detail::has;
using semantic_detail::prefix;

// One long identifier, a run of digits or an English word is one unit. Pauses,
// stutters and commas in an ASR result are not evidence of independent ideas.
unsigned contentLength(View text) {
    unsigned count = 0;
    while (!text.empty()) {
        auto filler = prefix(text, {"然后的话", "就是说", "怎么说呢", "然后", "那个", "就是", "嗯", "呃", "啊"});
        if (!filler.empty()) {
            text.remove_prefix(filler.size());
            continue;
        }
        auto c = first_char(text);
        if (std::isalnum(static_cast<unsigned char>(text.front()))) {
            ++count;
            do {
                text.remove_prefix(1);
            } while (!text.empty() && (std::isalnum(static_cast<unsigned char>(text.front())) ||
                       text.front() == '_' || text.front() == '-' || text.front() == '.'));
            continue;
        }
        if (c.size() > 1 && !has("，、。？！；：（）【】“”……—", {c})) ++count;
        text.remove_prefix(c.size());
    }
    return count;
}

bool numberedSpeech(View text) {
    auto first = text.find("第一");
    auto second = text.find("第二");
    if (first < second && second != text.npos &&
        has(text.substr(first, second - first), {"第一，","第一、","第一是","第一点","第一个，","第一个是","第一个就是","第一步"}) &&
        has(text.substr(second), {"第二，","第二、","第二是","第二点","第二个，","第二个是","第二个就是","第二步"})) return true;
    for (auto [first, second] : {std::pair{"一是","二是"}, {"第1点","第2点"}, {"第1步","第2步"},
                                 {"1. ","2. "}, {"1、","2、"}, {"一、","二、"},
                                 {"首先，","其次，"}, {"首先","其次，"}, {"一方面，","另一方面，"}, {"一方面","另一方面"}}) {
        auto at = text.find(first);
        if (at == View::npos || text.find(second, at + View(first).size()) == View::npos) continue;
        if (View(first) == "一是" && at && !has(text.substr(at > 6 ? at - 6 : 0, std::min<size_t>(at, 6)),
                {"，",",","。","；","："," ","\n"})) continue;
        return true;
    }
    auto one = text.find("一个是");
    if (one != View::npos) {
        auto rest = text.substr(one + View("一个是").size());
        if (has(rest, {"，","。","；",",",";"}) &&
            has(rest, {"，一个是","。一个是","；一个是",",一个是","另一个是","还有一个是","再一个是"}))
            return true;
    }
    return false;
}

View trim(View s) {
    auto begin = s.find_first_not_of(" \t\r");
    return begin == s.npos ? View{} : s.substr(begin, s.find_last_not_of(" \t\r") - begin + 1);
}

// "第一个指标是…，第二个指标是…" introduces two statements. Comparing
// "第一个指标和第二个指标" alone doesn't provide two separate items.
View parallelSubject(View text) {
    constexpr View first = "第一个", second = "第二个";
    auto a = text.find(first), b = text.find(second);
    if (a >= b || b == View::npos) return {};
    auto left = text.substr(a + first.size(), b - a - first.size());
    if (!has(left, {"，","。","；",",",";","\n"})) return {};
    auto subject = [](View phrase) -> View {
        auto rest = trim(phrase);
        auto start = rest;
        while (!rest.empty() && start.size() - rest.size() <= 24) {
            auto verb = prefix(rest, {"应该是","就是","是","负责","用于","需要","要"});
            if (!verb.empty() && contentLength(rest.substr(verb.size())) >= 4)
                return trim(start.substr(0, start.size() - rest.size()));
            auto ch = first_char(rest);
            if (has("，。；？！、,;:", {ch})) break;
            rest.remove_prefix(ch.size());
        }
        return {};
    };
    auto noun = subject(left);
    return !noun.empty() && noun == subject(text.substr(b + second.size())) ? noun : View{};
}

// Count full questions with their own information requests. "对吗？" and
// conversational restarts are not stand-alone tasks. Keep explanations after
// the last question with it instead of numbering them separately.
std::vector<View> questions(View text) {
    std::vector<View> pieces;
    if (text.find("？") == View::npos || contentLength(text) < 46 ||
        has(text, {"“","「","我先确认一件事","我只想确认","我先确定一件事"})) return {};
    auto rest = text;
    for (;;) {
        auto end = rest.find("？");
        if (end == View::npos) break;
        auto q = trim(rest.substr(0, end + View("？").size()));
        if (contentLength(q) < 12 || !has(q, {"什么","怎样","怎么","多少","多大","哪些","哪种","多久",
                "是否","何时","为什么","谁来","能不能","哪里","几个","几步"}) ||
            std::find(pieces.begin(), pieces.end(), q) != pieces.end()) return {};
        pieces.push_back(q);
        if (pieces.size() > 9) return {};
        rest.remove_prefix(end + View("？").size());
    }
    if (pieces.size() < 2 || (pieces.size() == 2 &&
            !has(text, {"两个问题","2个问题","几个问题","另外","还有一个"}))) return {};
    if (!trim(rest).empty()) {
        if (!has(trim(rest).substr(0, 12), {"因为","毕竟","主要是","我觉得","我是担心"})) return {};
        pieces.back() = text.substr(pieces.back().data() - text.data());
    }
    return pieces;
}

bool orphan(View line, bool allowFragments) {
    while (!line.empty()) {
        auto word = prefix(line, {"然后的话","然后","接着","最后","还有","另外","对了","就是","的话","，",",","、"," "});
        if (word.empty()) break;
        line.remove_prefix(word.size());
    }
    while (!line.empty()) {
        auto ch = line.substr(line.find_last_not_of(" \t\r.?!*") + 1);
        if (!ch.empty()) { line.remove_suffix(ch.size()); continue; }
        if (line.size() < 3 || !has("。？！：；，", {line.substr(line.size()-3)})) break;
        line.remove_suffix(3);
    }
    if (line.empty() || line == "对吗" || line == "对吧" || line == "对不对" || line == "是吗" ||
        line == "是不是" || line == "行吗" || line == "好吗" || line == "可以吗" || line == "这样可以吗" ||
        line == "好不好" || line == "行不行" || line == "没问题吧" || line == "right") return true;
    return !allowFragments && contentLength(line) < 3;
}
} // namespace

unsigned dictationLength(View text) {
    return contentLength(text);
}

bool longDictation(View text) {
    return contentLength(text) >= 46;
}

bool hasSpokenNumbering(View text) {
    return numberedSpeech(text);
}

unsigned questionCount(View text) {
    return static_cast<unsigned>(questions(text).size());
}

bool numberedQuestions(View draft, unsigned expected) {
    unsigned number = 1;
    while (!draft.empty()) {
        auto nl = draft.find('\n');
        auto line = trim(draft.substr(0, nl));
        if (line.starts_with(std::to_string(number) + ". ")) {
            if (!has(line, {"？","?"})) return false;
            ++number;
        }
        if (nl == View::npos) break;
        draft.remove_prefix(nl + 1);
    }
    return number == expected + 1;
}

bool explicitList(View text) {
    return has(text, {"分点列出","分条列出","分点写","分条写","列成清单","列个清单","列成列表",
                      "整理成清单","整理成列表","按条列出","按点列出","逐条列出","逐项列出","整理成需求","用编号列出",
                      "请分条","请分点","帮我分条","帮我分点","结构化整理","结构化输出"});
}

// Use a close demonstration only when the source itself contains all the
// associated tasks. In particular, a README doesn't imply any link policy.
RequirementExample requirementExample(View text) {
    using enum RequirementExample;
    if (has(text, {"链接"}) && has(text, {"数据集"}) && has(text, {"架构"}) &&
        has(text, {"训练"}) && has(text, {"结果","指标"}) && has(text, {"部署"}) &&
        has(text, {"别","不","禁止"})) {
        std::string lower(text);
        for (auto& c : lower) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (has(lower, {"readme"}) && has(lower, {".md"," md","m d","跳转"})) return Document;
    }
    if (has(text, {"分支"}) && has(text, {"实验","对比测试"}) && has(text, {"另一个","另建","分别"}) &&
        has(text, {"清除","删除","清理"}) && has(text, {"复述","重述"})) return Comparison;
    if (has(text, {"纠错","校对"}) && has(text, {"整段","整句","整篇"}) &&
        has(text, {"数据集","训练"}) && has(text, {"保留","保存","留下","存放"}) &&
        has(text, {"目录","文件夹"})) return Feature;
    if (numberedSpeech(text) && has(text, {"交给你","留给你","交由你","这次任务"}) &&
        has(text, {"完成","持续","最终","交付"})) return Assignment;
    return None;
}

bool technicalRequest(View text) {
    return has(text, {"需求","要求","分支","架构","文档","README","readme","ReadMe",
                      "工程","代码","模型","接口","模块","功能","方案","逻辑","设计",
                      "流程","配置","硬件","芯片","电路","PCB","pcb","分析","优化","重构","系统"}) ||
           (has(text, {"纠错","校对"}) && has(text, {"历史记录","校对页","整段"}));
}

PolishLayout polishLayout(View text) {
    using enum PolishLayout;
    if (has(text, {"不要分点","不用分点","不要分条","不用分条","不需要分条","别分条","不分条","不要列表",
                   "不要用列表","不要用 Markdown","不要用Markdown","不要分段","不用列表","别分点","不要编号",
                   "不要分成","不要列成","不用编号","原样输出","写成一段","合成一句"})) return Paragraph;
    auto list = technicalRequest(text) ? Requirements : Numbered;
    if (explicitList(text)) return list;
    const auto units = contentLength(text);
    if (units >= 46 && requirementExample(text) != RequirementExample::None) return Requirements;
    if (numberedSpeech(text) && units >= 12) return list;
    if (units >= 28 && !parallelSubject(text).empty()) return list;
    if (units >= 46 && questionCount(text)) return Numbered;

    const bool multiple = has(text, {"几个问题","个问题要","个问题，","个地方","件事要","件事，","几件事","几项","个需求",
                                     "个要求","个原因","几个步骤","几件事情","以下几点","几处","个分支","分别要",
                                     "另外一个","还有一","另一个","其次","最后再","最后要","还需要","还得","还要",
                                     "另外的话","另外，","此外","同时","除此之外","一方面","再一个","还有就是",
                                     "一个是","几个方面","几方面","两个方面","三个方面","两点","三点"});
    // Short speech stays as a natural paragraph without unnecessary bulleting.
    if (units < 28 || (units < 46 && !multiple)) return Paragraph;
    // Discussing when to use bullet points is meta-commentary, not a list task.
    if (has(text, {"分条","分点","分成描述","分段","编号"}) &&
        has(text, {"长","很多"}) && has(text, {"短"})) return Paragraph;
    if (units < 64 && has(text, {"确认一件事","确定一件事","确认一下","理解得对","理解对","我的理解是","我理解的是"}) &&
        (!multiple || has(text, {"对吗","对吧","理解得对","对不对","没错吧"}))) return Paragraph;
    if (units < 64 && !multiple && has(text, {"对吗","对吧","是吗","是不是这样","对不对","没错吧","理解吗","行不行"}))
        return Paragraph;
    // Long multi-sentence speech (>= 68 content units with multiple clauses) defaults
    // to summary + structured points so scattered thoughts are distilled cleanly.
    if (units >= 68) {
        unsigned clauses = 0;
        View scan = text;
        while (!scan.empty()) {
            auto ch = first_char(scan);
            if (has("，。；？！,.;?!", {ch})) ++clauses;
            scan.remove_prefix(ch.size());
        }
        if (clauses >= 3) return list;
    }
    // Medium/ambiguous dictation gets a semantic layout decision.
    return Adaptive;
}

bool layoutMatches(View draft, PolishLayout layout, bool allowFragments, unsigned expectedItems) {
    bool list = layout == PolishLayout::Numbered || layout == PolishLayout::Requirements;
    unsigned items = 0;
    while (!draft.empty()) {
        auto nl = draft.find('\n');
        auto line = trim(draft.substr(0, nl));
        draft = nl == draft.npos ? View{} : draft.substr(nl + 1);
        if (line.empty()) continue;
        if (!prefix(line, {"- ","* ","• ","+ ","一、","二、","（一）","（二）"}).empty()) return false;
        unsigned number = 0;
        auto [end, error] = std::from_chars(line.data(), line.data() + line.size(), number);
        if (error != std::errc{}) continue;
        auto rest = line.substr(end - line.data());
        auto marker = prefix(rest, {". ","、","．",") ","）"});
        if (marker.empty()) {
            // "1.任务" is also an item, while "1.2 版" is a version.
            if (rest.size() > 1 && rest.front() == '.' && !semantic_detail::digit(rest[1])) return false;
            continue;
        }
        if (!list || marker != ". " || number != ++items) return false;
        auto body = trim(rest.substr(marker.size()));
        if (orphan(body, allowFragments) || numberedSpeech(body)) return false;
    }
    return !list || (items >= 2 && (!expectedItems || items == expectedItems));
}

std::string normalizeListFormat(View draft) {
    struct Line { std::string raw; std::string itemBody; bool isItem = false; };
    std::vector<Line> lines;
    unsigned itemCount = 0;
    View rest = draft;
    while (!rest.empty()) {
        auto nl = rest.find('\n');
        auto rawLine = rest.substr(0, nl);
        rest = nl == View::npos ? View{} : rest.substr(nl + 1);
        auto t = trim(rawLine);
        Line entry{std::string(rawLine), {}, false};
        if (!t.empty()) {
            if (auto b = prefix(t, {"- ", "* ", "• ", "+ "}); !b.empty()) {
                entry.isItem = true;
                entry.itemBody = std::string(trim(t.substr(b.size())));
            } else if (auto cn = prefix(t, {"一、","二、","三、","四、","五、","六、","七、","八、","九、","十、",
                                            "（一）","（二）","（三）","（四）","（五）"}); !cn.empty()) {
                entry.isItem = true;
                entry.itemBody = std::string(trim(t.substr(cn.size())));
            } else {
                unsigned num = 0;
                auto [end, err] = std::from_chars(t.data(), t.data() + t.size(), num);
                if (err == std::errc{} && num >= 1 && num <= 20) {
                    auto after = t.substr(end - t.data());
                    if (auto m = prefix(after, {". ", "、", "．", ") ", "）", ")", "."}); !m.empty()) {
                        // Avoid treating "1.2 版本" decimal numbers as list markers.
                        if (!(m == "." && (after.size() <= 1 || semantic_detail::digit(after[1])))) {
                            entry.isItem = true;
                            entry.itemBody = std::string(trim(after.substr(m.size())));
                        }
                    }
                }
            }
        }
        if (entry.isItem && !entry.itemBody.empty()) ++itemCount;
        else entry.isItem = false;
        lines.push_back(std::move(entry));
    }
    if (itemCount < 2) return std::string(draft);
    std::string out;
    unsigned idx = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += '\n';
        if (lines[i].isItem) {
            out += std::to_string(++idx) + ". " + lines[i].itemBody;
        } else {
            out += lines[i].raw;
        }
    }
    return out;
}

std::string fixListHeading(View draft, unsigned expectedItems) {
    auto nl = draft.find('\n');
    if (!draft.starts_with("1. ") || nl == View::npos) return std::string(draft);
    const auto intro = trim(draft.substr(3, nl - 3));
    if (!intro.ends_with("：") && !intro.ends_with(':')) return std::string(draft);
    std::string result(intro);
    auto tail = draft.substr(nl + 1);
    unsigned items = 0;
    while (!tail.empty()) {
        auto end = tail.find('\n');
        auto line = trim(tail.substr(0, end));
        auto mark = std::to_string(items + 2) + ". ";
        if (!line.starts_with(mark)) return std::string(draft);
        result += "\n" + std::to_string(++items) + ". " + std::string(line.substr(mark.size()));
        tail = end == tail.npos ? View{} : tail.substr(end + 1);
    }
    return items >= 2 && (!expectedItems || items == expectedItems) ? result : std::string(draft);
}

std::string spokenList(View text, unsigned expectedItems, unsigned* found) {
    if (found) *found = 0;
    if (auto qs = questions(text); !qs.empty() && (!expectedItems || expectedItems == qs.size())) {
        std::string result;
        if (qs.front().starts_with("我想知道")) {
            qs.front().remove_prefix(View("我想知道").size());
            if (qs.front().starts_with("，")) qs.front().remove_prefix(View("，").size());
            result = "我想知道：\n";
        }
        for (size_t i = 0; i < qs.size(); ++i) {
            if (i) result += '\n';
            result += std::to_string(i + 1) + ". " + std::string(trim(qs[i]));
        }
        if (found) *found = static_cast<unsigned>(qs.size());
        return result;
    }
    struct Cue { size_t pos; size_t end; };
    std::vector<Cue> cues;
    // Only use a consistent, consecutive set. Don't interpret "第一版" or
    // "第二次实验" as a heading or a discussion of formatting as a command.
    constexpr View ordinals[] = {"第一","第二","第三","第四","第五","第六","第七","第八","第九","第十"};
    constexpr View reasons[] = {"一是","二是","三是","四是","五是"};
    constexpr View written[] = {"一、","二、","三、","四、","五、","六、","七、","八、","九、","十、"};
    constexpr View indices[] = {"1、","2、","3、","4、","5、","6、","7、","8、","9、","10、"};
    constexpr View steps[] = {"先","然后","最后"};
    const auto subject = parallelSubject(text);
    auto collect = [&](auto& marks, bool ordinal) {
        cues.clear();
        size_t start = 0;
        for (auto mark : marks) {
            auto pos = text.find(mark, start);
            if (pos == View::npos) break;
            auto tail = text.substr(pos + mark.size());
            if (ordinal) {
                if (tail.starts_with("个")) tail.remove_prefix(View("个").size());
                auto punctuation = prefix(tail, {"，","、",",","：",":","步","点","就是","是"});
                if (punctuation.empty()) {
                    if (subject.empty() || !trim(tail).starts_with(subject)) break;
                    // Preserve the spoken ordinal when it qualifies the noun.
                    tail = text.substr(pos);
                }
                tail.remove_prefix(punctuation.size());
            }
            auto gap = prefix(tail, {"，",",","、","：",":"," "});
            tail.remove_prefix(gap.size());
            start = text.size() - tail.size();
            cues.push_back({pos, start});
        }
    };
    collect(ordinals, true);
    if (cues.size() < 2) collect(reasons, false);
    if (cues.size() < 2) collect(written, false);
    if (cues.size() < 2) collect(indices, false);
    if (cues.size() < 2 && expectedItems == 3) collect(steps, false);
    if (cues.size() < 2 || (expectedItems && cues.size() != expectedItems)) return {};

    auto body = [](View s) {
        s = trim(s);
        while (!s.empty() && (s.ends_with("，") || s.ends_with("；") || s.ends_with("。") ||
               s.ends_with("：") || s.ends_with(',') || s.ends_with(';') || s.ends_with(':')))
            s.remove_suffix(static_cast<unsigned char>(s.back()) < 128 ? 1 : 3);
        return trim(s);
    };
    auto intro = body(text.substr(0, cues.front().pos));
    std::string result;
    if (!intro.empty()) result = std::string(intro) + "：\n";
    size_t end = text.size();
    for (View stop : {"。注意","。记住","。请先复述","。这样可以吗","。你觉得呢","。对吗","。可以吗","。如果你明白"}) {
        auto p = text.find(stop, cues.back().end);
        if (p != View::npos) end = std::min(end, p + View("。").size());
    }
    for (size_t i = 0; i < cues.size(); ++i) {
        auto stop = i + 1 < cues.size() ? cues[i+1].pos : end;
        auto content = body(text.substr(cues[i].end, stop - cues[i].end));
        if (orphan(content, false)) return {};
        if (i) result += "\n";
        result += std::to_string(i + 1) + ". " + std::string(content);
        if (!content.ends_with("？") && !content.ends_with("！") && !content.ends_with("……")) result += "。";
    }
    if (end < text.size()) result += "\n\n" + std::string(text.substr(end));
    if (found) *found = static_cast<unsigned>(cues.size());
    return result;
}
} // namespace typevoice
