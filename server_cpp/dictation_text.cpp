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
    View ch = first_char(s);
    if (!han(ch) || numeral(ch)) return false;
    View tail = s.substr(ch.size());
    if (tail.starts_with(ch)) {
        while (tail.starts_with(ch)) tail.remove_prefix(ch.size());
        size_t copies = (s.size() - tail.size()) / ch.size();
        bool emphatic = View("哈呵嘿嘻啊哦嗯好对不别快慢谢哇").find(ch) != View::npos;
        if ((copies >= 3 && !emphatic && !tail.empty() && han(first_char(tail))) ||
            (ch == "主" && starts(tail, {"板","控","机","要","题","频"})) ||
            (starts(s, {"我","你","他","她","这","那"}) &&
             starts(tail, {"想","要","希望","建议","觉得","需要","们","个","些","边","可以","能","的"})))
            s.remove_prefix((copies - 1) * ch.size());
        else {
            // Copy the entire run in one pass even for long strings of laughter.
            out += s.substr(0, s.size() - tail.size());
            s = tail;
            return true;
        }
    }
    auto word = prefix(s, {"这个","那个","然后","就是","我们","你们","他们","我想","我觉得","比如说","就是说"});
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
                      "对","枚","款","核","倍","键","口","针","度","分","时","万","亿"});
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
                          "版本","版本号","RK","rk","RP","ESP","STM","GPIO","引脚","端口"});
    // A model suffix is part of an identifier. Do not turn "版本A三天"
    // into a different identifier, or treat an ordinary word ending in s as S.
    if (polish && !left.empty() && value.size() <= 3) {
        size_t pos = left.size();
        while (pos && left[pos-1] == ' ') --pos;
        if (pos && View("SXHTMRVA").find(left[pos-1]) != View::npos &&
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
} // namespace typevoice
