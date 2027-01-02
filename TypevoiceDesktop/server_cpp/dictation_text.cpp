#include "dictation_text.h"
#include <cctype>
#include "../common/semantic_guard.h"

namespace typevoice {
namespace {
using semantic_detail::View;
using semantic_detail::Words;
using semantic_detail::digit;
using semantic_detail::first_char;
using semantic_detail::prefix;

bool starts(View text, Words words) { return !prefix(text, words).empty(); }

bool ends(View text, Words words) {
    while (text.ends_with(' ')) text.remove_suffix(1);
    for (auto word : words) if (text.ends_with(word)) return true;
    return false;
}

bool han(View ch) {
    return ch.size() == 3 && ch >= "一" && ch <= "鿿";
}

bool numeral(View ch) {
    return ch.size() == 3 && View("零〇一二两三四五六七八九幺十百千万").find(ch) != View::npos;
}

// Only drop unpunctuated restarts. A general repeated-substring rule would
// destroy natural reduplication (看看, 想想, 谢谢) and repeated digits in IDs.
bool copy_or_reduce_repeat(std::string& out, View& s) {
    // An accidental restart before a noun, not the distributive 一个一个来.
    if (s.starts_with("一个一个") && starts(s.substr(View("一个一个").size()),
            {"文档","架构","需求","结果","模型","方案","例子","问题","版本"}))
        s.remove_prefix(View("一个").size());
    View ch = first_char(s);
    if (!han(ch) || numeral(ch)) return false;
    View tail = s.substr(ch.size());
    if (tail.starts_with(ch)) {
        while (tail.starts_with(ch)) tail.remove_prefix(ch.size());
        size_t copies = (s.size() - tail.size()) / ch.size();
        bool emphatic = View("哈呵嘿嘻啊哦嗯好对不别快慢谢哇").find(ch) != View::npos;
        if ((copies >= 3 && !emphatic && !tail.empty() && han(first_char(tail))) ||
            (ch == "主" && starts(tail, {"板","控","机","要","题","频"})) ||
            (ch == "原" && starts(tail, {"文","版","来","因","始"})) ||
            (ch == "就" && starts(tail, {"能","可以","要","用","让","在","从","直接","去"})) ||
            (starts(s, {"我","你","他","她","这","那"}) &&
             starts(tail, {"想","要","希望","建议","觉得","需要","们","个","些","边","可以","能","的","订","准备","先","看","有","是","在"})))
            s.remove_prefix((copies - 1) * ch.size());
        else {
            // Copy the entire run in one pass even for long strings of laughter.
            out += s.substr(0, s.size() - tail.size());
            s = tail;
            return true;
        }
    }
    auto word = prefix(s, {"这个","那个","然后","就是","我们","你们","他们","我想","我觉得","比如说","就是说",
                           "已经","其实","现在","一些","开源","如果","可能","还是","是否","我希望","我需要","你帮我","我先"});
    if (!word.empty())
        while (s.substr(word.size()).starts_with(word)) s.remove_prefix(word.size());
    return false;
}

bool ascii_unit(View s) {
    if (s.empty()) return false;
    // Match whole suffixes. For instance “第一GitHub” is not a storage size.
    size_t i = 0;
    while (i < s.size() && ((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= 'a' && s[i] <= 'z'))) ++i;
    if (!i || i > 5) return false;
    std::string unit(s.substr(0, i));
    for (char& c : unit) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return View(" g m k b t w gb mb kb tb mib gib ghz mhz khz hz ms px fps mm cm km kg v a ma mah wh s ")
               .find(" " + unit + " ") != View::npos;
}

bool measure(View s) {
    return starts(s, {"元","块钱","美元","人民币","万元","英寸","寸","厘米","毫米","千米","米","公里",
                      "千克","公斤","克","斤","升","毫升","毫安","安培","安","伏","千瓦","瓦","赫兹","兆赫",
                      "兆","吉","像素","帧","字节","比特","年","月","日","号","小时","分钟","秒","毫秒"});
}

bool classifier(View s) {
    return starts(s, {"个","台","块","片","张","颗","套","组","条","根","支","只","把","辆","本",
                      "份","件","人","位","次","天","周","页","行","列","段","字","种","路","层",
                      "对","枚","款","核","倍","键","口","针","度","分","时","万","亿","步","轮","项"});
}

// Recognize clock minutes before trying a decimal. 六点三十分 and 六点三
// must not share the conversion for the first three characters.
bool clock_minutes(View before, View fraction, View after) {
    return starts(after, {"分","秒","钟","十","半","刻"}) ||
           (ends(before, {"上午","下午","早上","晚上","中午","凌晨","明早","今晚"}) &&
            !measure(after) && !ascii_unit(after) && fraction.size() <= 2);
}

View digits_after_dot(View s, std::string& digits) {
    while (!s.empty()) {
        auto ch = first_char(s);
        if (!numeral(ch) || starts(ch, {"十","百","千","万"})) break;
        digits += semantic_detail::number(ch);
        s.remove_prefix(3);
    }
    return s;
}

View dimension(View s) {
    auto op = prefix(s, {"乘以","乘"});
    s.remove_prefix(op.size());
    if (s.starts_with("一个")) return {};
    if (!s.empty() && (digit(s.front()) || numeral(first_char(s)))) return op;
    return {};
}

// Consume the entire numeral, including ambiguous ones. Reprocessing its
// suffix could turn “两三天” into “两3天”. Only convert with numeric context.
void append_number(std::string& out, View& s, bool polish) {
    bool percent = s.starts_with("百分之");
    auto start = percent ? s.substr(View("百分之").size()) : s;
    auto rest = start;
    auto value = semantic_detail::number(rest);
    if (value.empty()) {
        auto ch = first_char(s);
        out += ch;
        s.remove_prefix(ch.size());
        return;
    }
    auto raw = start.substr(0, start.size() - rest.size());
    s = rest;
    if (!percent && (ends(out, {"第","星期","礼拜","周","双"}) || rest.starts_with("分之") ||
        starts(start, {"三位一体","二次元","一点一滴","三点一线","一起","一下","一样","一定",
                       "一直","一致","一份","一会","一些","一般","一个","一遍","一段","一组"}) ||
        (start.starts_with("十分") && !start.starts_with("十分钟") && !ends(out, {"点","时"})))) {
        out += raw;
        return;
    }
    bool sequence = raw.size() >= 9 && raw.find_first_of("0123456789") == View::npos &&
                    !semantic_detail::has(raw, {"十","百","千","万","两"});
    View left = out;
    if (left.ends_with("是") || left.ends_with("为")) left.remove_suffix(3);
    bool id = ends(left, {"型号","编号","序号","数字","电话","手机号","尾号","验证码","芯片","瑞芯微",
                          "版本","版本号","RK","rk","RP","ESP","STM","GPIO","GPT","Qwen","引脚","端口"});
    // A model suffix is part of an identifier. Do not turn "版本A三天"
    // into a different identifier, or treat an ordinary word ending in s as S.
    if (polish && !left.empty() && value.size() <= 3) {
        size_t pos = left.size();
        while (pos && left[pos-1] == ' ') --pos;
        if (pos && View("SXHTMRVAL").find(left[pos-1]) != View::npos &&
            (pos == 1 || (!std::isalnum(static_cast<unsigned char>(left[pos-2])) && left[pos-2] != '_')) &&
            !starts(s, {"天","周","个月","个人","次","小时","分钟","年","月","日","个","台","块","代"}))
            id = true;
    }
    if (semantic_detail::ambiguous_number(raw) && !(id && raw.size() == 6 && !raw.starts_with("两"))) {
        if (percent) out += "百分之";
        out += raw;
        return;
    }
    bool decimal = false;
    while (s.starts_with("点")) {
        std::string part;
        View after = digits_after_dot(s.substr(View("点").size()), part);
        if (part.empty() || (!percent && !decimal && clock_minutes(out, part, after))) break;
        value += "." + part;
        decimal = true;
        s = after;
        if (percent) break;
    }
    View unit = s;
    while (unit.starts_with(' ')) unit.remove_prefix(1);
    if (percent || decimal || ascii_unit(unit)) {
        out += value;
        if (percent) out += '%';
        return;
    }
    bool pair = !dimension(s).empty() || ends(out, {"×","乘","乘以"});
    bool single = raw == "一";
    bool clock = unit.starts_with("点") && (!single || starts(unit, {"点钟","点半"}) ||
                  ends(out, {"上午","下午","中午","凌晨","晚上","早上","明天","今天","明早","今晚"}));
    bool minute = out.ends_with("点") && out.size() > 3 && digit(out[out.size() - 4]) &&
                  !unit.starts_with("刻") && value.size() <= 2;
    bool count = measure(unit) || (!single && classifier(unit)) || clock || minute ||
                 ends(left, {"预算","价格","数量","总数"});
    if (polish && (id || pair || sequence || count)) out += value;
    else out += raw;
}

bool ascii_alnum_or_under(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

bool upper_letter(char c) { return c >= 'A' && c <= 'Z'; }

// Collapse spoken "C 加加" / "C加加" to "C++" and spaced uppercase acronyms
// such as "F P G A", "N P U", "T X T", "R A" emitted by ASR.
bool copy_spoken_english_symbol(std::string& out, View& text) {
    const bool prev_word = !out.empty() && ascii_alnum_or_under(out.back());
    if (prev_word) return false;
    // "C 加加" / "C加加" -> "C++"
    if (text.size() >= 7 && (text.front() == 'C' || text.front() == 'c')) {
        View tail = text.substr(1);
        if (tail.starts_with(' ')) tail.remove_prefix(1);
        if (tail.starts_with("加加")) {
            out += "C++";
            text = tail.substr(View("加加").size());
            return true;
        }
    }
    // Spaced uppercase letter acronyms: 3-5 letters (F P G A -> FPGA) or
    // whitelisted 2-letter tech acronyms (R A -> RA, M D -> MD, U I -> UI).
    if (upper_letter(text.front()) && text.size() >= 3 && text[1] == ' ' && upper_letter(text[2])) {
        std::string letters;
        letters.push_back(text[0]);
        size_t pos = 1;
        while (pos + 1 < text.size() && text[pos] == ' ' && upper_letter(text[pos + 1])) {
            if (pos + 2 < text.size() && ascii_alnum_or_under(text[pos + 2])) break;
            letters.push_back(text[pos + 1]);
            pos += 2;
            if (letters.size() >= 6) break;
        }
        const bool next_word = pos < text.size() && ascii_alnum_or_under(text[pos]);
        if (!next_word && letters.size() >= 2 && letters.size() <= 5) {
            bool accept = letters.size() >= 3;
            if (letters.size() == 2) {
                accept = View(" RA MD UI AI OS IO CV RL ").find(" " + letters + " ") != View::npos;
            }
            if (accept) {
                out += letters;
                text.remove_prefix(pos);
                return true;
            }
        }
    }
    return false;
}

} // namespace

std::string normalize_dictation(std::string_view text, bool polish) {
    std::string out;
    out.reserve(text.size());
    while (!text.empty()) {
        if (polish && copy_or_reduce_repeat(out, text)) continue;
        auto ch = first_char(text);
        // Protect quoted examples and inline code from automatic editing.
        if (ch == "“" || ch == "「" || ch == "`" || ch == "\"") {
            auto end = ch == "“" ? View("”") : ch == "「" ? View("」") : ch;
            auto pos = text.find(end, ch.size());
            if (pos != View::npos) {
                out += text.substr(0, pos + end.size());
                text.remove_prefix(pos + end.size());
                continue;
            }
        }
        if (polish && copy_spoken_english_symbol(out, text)) continue;
        if (numeral(ch)) {
            append_number(out, text, polish);
            continue;
        }
        if (polish && !out.empty() && digit(out.back())) {
            if (auto op = dimension(text); !op.empty()) {
                out += "×";
                text.remove_prefix(op.size());
                continue;
            }
        }
        out += ch;
        text.remove_prefix(ch.size());
    }
    return out;
}

std::string prepare_choices(View text) {
    using semantic_detail::has;
    std::string out(text);
    // A pause between alternatives can produce "还是说？…，还说…呢？".
    // Require the paired cues. "还说" in reported speech is not an alternative.
    auto pause = text.find("还是说？");
    if (pause == View::npos || has(text, {"他说","她说","你说我","还说过","“","「","转述"})) return out;
    auto alternative = text.find("，还说", pause);
    if (alternative == View::npos || has(text.substr(pause, alternative - pause), {"。","！"})) return out;
    auto end = text.find("呢？", alternative);
    if (end == View::npos || has(text.substr(alternative, end - alternative), {"。","！","？"})) return out;
    auto doubt = text.find("，还说我是", end);
    if (doubt != View::npos && has(text.substr(end, doubt - end), {"我又觉得","我又感觉","我又在想","我不确定"})) {
        auto stop = text.find("。", doubt);
        auto begin = doubt + View("，还说我是").size();
        if (stop != View::npos && stop > begin && !has(text.substr(begin, stop - begin), {"？","！","，"})) {
            out.replace(stop, View("。").size(), "？");
            out.replace(doubt, View("，还说我是").size(), "，还是说，是我自己");
            return out;
        }
    }
    out.replace(alternative, View("，还说").size(), "，还是说");
    out.replace(pause, View("还是说？").size(), "还是说");
    return out;
}

bool adapter_keeps_details(View source, View draft) {
    // Do not turn an option into an exclusive requirement, or take over a
    // task that the speaker attributed to the listener.
    if (!semantic_detail::has(source, {"只能","唯一","必须","只允许","仅能","务必"}) &&
        semantic_detail::has(draft, {"只能","唯一","必须","只允许","仅能","务必"})) return false;
    if ((source.starts_with("你在") || source.starts_with("在你")) &&
        starts(draft, {"我在","在我","我需要","我会"})) return false;
    if (typevoice::delegated_request(source) && !semantic_detail::has(source, {"我需要","我在负责"}) &&
        semantic_detail::has(draft, {"我需要根据","我需要用","我在负责","我来负责"})) return false;
    // A quantity question must not turn into a question about category.
    if (source.find("多少") != View::npos &&
        !semantic_detail::has(draft, {"多少","几次","几个","几条","多大","多长","多高"})) return false;
    // Check after the context-sensitive homophone fixes. Rephrasing these
    // words can erase a distinction, e.g. posture vs a connector socket.
    for (View term : {"坐姿","座子","卧室","卧式","立式","黑色","白色","红色","绿色","蓝色","黄色","紫色","灰色"})
        if (source.find(term) != View::npos && draft.find(term) == View::npos) return false;
    // Preserve spelled-out technical words even when they are not acronyms
    // or code identifiers. Allow standard capitalization and word joining.
    auto lower = [](View text) {
        std::string out(text);
        for (auto& c : out) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        return out;
    };
    const auto target = lower(draft);
    while (!source.empty()) {
        auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
        if (!alpha(source.front())) { source.remove_prefix(1); continue; }
        size_t n = 1;
        while (n < source.size() && alpha(source[n])) ++n;
        if (n >= 4 && target.find(lower(source.substr(0, n))) == std::string::npos) return false;
        source.remove_prefix(n);
    }
    return true;
}

std::string finish_dictation(View text) {
    // Leave paths, URLs, code and file names alone. Only space complete Latin
    // words adjacent to Han text, never numeric suffixes such as 128GB.
    std::string out;
    out.reserve(text.size());
    // In "别分成一二三" digits describe the numbering itself. Keep "123"
    // in a PIN, a count or a version exactly as dictated.
    const bool discussing_layout = semantic_detail::has(text, {"分条","分点","分段","编号","段落"});
    const auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    View prev;
    while (!text.empty()) {
        auto ch = first_char(text);
        if (ch == "“" || ch == "「" || ch == "\"" || ch == "\x60") {
            auto end = ch == "“" ? View("”") : ch == "「" ? View("」") : ch;
            auto pos = text.find(end, ch.size());
            if (pos != View::npos) ch = text.substr(0, pos + end.size());
        } else if (ch == "/" || alpha(text.front()) || digit(text.front())) {
            size_t n = 1;
            while (n < text.size() && (alpha(text[n]) || digit(text[n]) ||
                   View("._-+/:@#").find(text[n]) != View::npos)) ++n;
            ch = text.substr(0, n);
            if (ch.find('/') != View::npos) {
                n = text.find_first_of(" \n\t");
                ch = text.substr(0, n);
            }
        }
        if (discussing_layout && (ch == "123" || ch == "1234") &&
            !classifier(text.substr(ch.size())) && !measure(text.substr(ch.size())) &&
            !starts(text.substr(ch.size()), {"项","组","点","节","段落","号","%","％"}) &&
            ends(out, {"分","分成","分为","列","列成","描述","说出","口述","提到"})) {
            if (out.ends_with("分")) out += "成";
            out += ch == "123" ? " 1、2、3" : " 1、2、3、4";
            text.remove_prefix(ch.size());
            prev = {};
            continue;
        }
        auto word = [&](View v) {
            return v.size() >= 2 && alpha(v.front()) &&
                   v.find_first_of("/:@") == View::npos && (alpha(v.back()) || digit(v.back()) || v.back() == '+');
        };
        // A model may space Chinese counters like English words ("2 个").
        // Keep the boundary after model names, versions and quoted text.
        if (ch == " " && !prev.empty() && prev.find_first_not_of("0123456789") == View::npos &&
            classifier(text.substr(1))) {
            text.remove_prefix(1);
            continue;
        }
        if ((han(prev) && word(ch)) || (word(prev) && han(ch))) out += ' ';
        if (ch == "\n") while (out.ends_with("  ")) out.resize(out.size() - 2);
        out += ch;
        prev = ch;
        text.remove_prefix(ch.size());
    }
    return out;
}

} // namespace typevoice
