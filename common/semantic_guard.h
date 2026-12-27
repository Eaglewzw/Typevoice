#pragma once

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace typevoice::semantic_detail {

using View = std::string_view;
using Words = std::initializer_list<View>;

inline View prefix(View text, Words words) {
    for (auto word : words)
        if (text.starts_with(word)) return word;
    return {};
}

inline bool has(View text, Words words) {
    for (auto word : words)
        if (text.find(word) != View::npos) return true;
    return false;
}

inline View first_char(View text) {
    size_t n = 1;
    while (n < text.size() && (text[n] & 0xc0) == 0x80) ++n;
    return text.substr(0, n);
}

inline View skip_fillers(View text) {
    while (!text.empty()) {
        auto word = prefix(text, {"嗯","呃","啊","哎","诶","那个","，",",","、","。","！","!"," ","\n","\t"});
        if (word.empty()) break;
        text.remove_prefix(word.size());
    }
    return text;
}

// Match the opening address, never an unrelated mention later in the message.
inline View address(View text) {
    text = skip_fillers(text);
    auto title = prefix(text, {"老师","师傅","老板","经理","主任","领导","同学","同事们","朋友们","大家好"});
    if (!title.empty()) return title;
    const auto first = first_char(text);
    if (first.size() != 3 || has("我你您他她这那先把就请能是要在和给", {first})) return {};
    auto rest = text.substr(first.size());
    const auto second = first_char(rest);
    if (second.size() != 3) return {};
    if (first == "周" && has("一二三四五六日天", {second})) return {};
    constexpr View surnames = "赵钱孙李周吴郑王冯陈蒋沈韩杨朱秦许何吕张孔曹严华金魏陶姜谢邹苏潘范彭鲁马方任袁柳唐薛雷贺罗郝安于傅齐康伍余顾孟黄萧肖尹姚汪毛米戴宋熊董梁杜阮蓝贾江郭林钟徐邱高夏蔡田胡霍程陆丁邓曾叶白龙廖石崔段卢赖谭";
    if ((first == "老" || first == "小" || first == "阿") && surnames.find(second) != View::npos)
        return text.substr(0, first.size() + second.size());
    for (int i = 0; i < 2; ++i) {
        title = prefix(rest, {"经理","总监","老师","主任","教授","医生","同学","师傅","师兄","师姐","先生","女士","总","哥","姐","叔"});
        if (!title.empty()) return text.substr(0, text.size() - rest.size() + title.size());
        auto ch = first_char(rest);
        if (ch.size() != 3 || !prefix(rest, {"，","。","！","、"}).empty()) break;
        rest.remove_prefix(ch.size());
        auto name = text.substr(0, text.size() - rest.size());
        if (surnames.find(first) != View::npos &&
            (!prefix(rest, {"，",",","！","!","、"}).empty() || rest.starts_with(name))) return name;
    }
    return {};
}

inline View after_calls(View text, View name) {
    while (!name.empty()) {
        auto next = skip_fillers(text);
        if (!next.starts_with(name)) break;
        text = next.substr(name.size());
    }
    return text;
}

inline bool request_lost(View raw, View edited) {
    // Group common paraphrases. A question alone can lose the requested action.
    // A group decision must not be turned into a promise by one speaker.
    for (auto who : {"咱们", "咱俩", "咱几个", "我们", "你们", "他们", "她们", "大家"})
        if (raw.find(who) != View::npos && edited.find(who) == View::npos) return true;
    if (has(raw, {"先别", "先不要", "暂时不", "暂时先不", "暂不", "暂时先别"}) &&
        !has(edited, {"先", "暂", "稍后", "等到", "以后再", "之后再"})) return true;
    // The homophones 再 (next) and 在 (in progress / at) change a timed request.
    if (has(raw, {"后再"}) && !has(raw, {"后在"}) && has(edited, {"后在"}) &&
        !has(edited, {"后再"})) return true;
    // Asking how much was spent and asking how much remains are different.
    auto usage = [](View s) { return has(s, {"用了","用掉","用去","已用","消耗","花了","花掉","支出","使用了","用量"}); };
    auto remaining = [](View s) { return has(s, {"剩余","还剩","剩下","剩多少","还余","还剩下"}); };
    if ((usage(raw) && !usage(edited) && remaining(edited)) ||
        (remaining(raw) && !remaining(edited) && usage(edited))) return true;
    if (has(raw, {"多少","几个","几份","多少钱"}) &&
        !has(edited, {"多少","几","多大","多长","多高","多远"})) return true;
    static const Words groups[] = {
        {"展示","展现","显示","给我看","给大家看","演示","亮一下","秀一下","让我看","复述"},
        {"发送","发给","发我","发一下","发下","传给","传我","发过来"},
        {"核实","确认","核对","检查"},
        {"解释","说明","说一下","说说","讲一下","讲讲"},
        {"删除","删掉","移除","删一下","清除"},
        {"复述","重述","重复一遍","复述一遍","再说一遍"}
    };
    for (auto group : groups) {
        if (!has(raw, group) || has(edited, group)) continue;
        // 发一下报价单 -> 发报价单 keeps the action. Require its object too,
        // so an unrelated word starting with 发 cannot satisfy this check.
        const auto send = raw.find("发一下");
        if (*group.begin() == "发送" && send != View::npos) {
            auto object = raw.substr(send + View("发一下").size());
            if (object.size() >= 6 && first_char(object).size() == 3 && first_char(object.substr(3)).size() == 3 &&
                edited.find("发" + std::string(object.substr(0, 6))) != View::npos) continue;
        }
        return true;
    }
    return false;
}

inline bool reversed_steps(View raw, View edited) {
    const size_t start = raw.find("先");
    if (start == View::npos) return false;
    raw = raw.substr(start + View("先").size());
    auto split = raw.find("再");
    if (split == View::npos) split = raw.find("然后");
    if (split == View::npos) return false;
    const bool ordered = has(edited, {"先","再","然后","之后","以后","后","之前","接着","随后","最后"});
    if (!ordered) return true;
    // Check only actions we can identify in both steps.
    auto action = [](View step) {
        step = skip_fillers(step);
        if (!step.empty() && step.front() >= 'a' && step.front() <= 'z')
            return step.substr(0, step.find_first_not_of("abcdefghijklmnopqrstuvwxyz"));
        if (step.size() < 6 || first_char(step).size() != 3 || first_char(step.substr(3)).size() != 3)
            return View{};
        return step.substr(0,6);
    };
    const auto a = action(raw.substr(0, split));
    const auto b = action(raw.substr(split + prefix(raw.substr(split), {"再","然后"}).size()));
    if (a.empty() || b.empty() || a == b || has(edited, {"之前","以前"})) return false;
    auto first = edited.find(a), second = edited.find(b);
    return first != View::npos && second < first && edited.rfind(a) == first && edited.rfind(b) == second;
}

inline bool digit(char c) { return c >= '0' && c <= '9'; }
inline bool letter(char c) { return c >= 'a' && c <= 'z'; }

// “两三天” and “七八十元” name ranges. “一千五” is shorthand, not 1005.
// Preserve the original token in both the formatter and the fact check.
inline bool ambiguous_number(View raw) {
    auto nonzero = [](View ch) {
        return ch.size() == 3 && View("一二两三四五六七八九").find(ch) != View::npos;
    };
    if (raw.size() < 6) return false;
    if (raw.size() >= 9 && !prefix(raw.substr(raw.size() - 6), {"百","千","万"}).empty() &&
        nonzero(raw.substr(raw.size() - 3))) return true;
    return nonzero(raw.substr(0, 3)) && nonzero(raw.substr(3, 3)) &&
           (raw.size() == 6 || has(raw, {"十","百","千","万","两"}));
}

// Read digit strings (including phone numbers) without a fixed numeric limit.
// Only place-value notation uses arithmetic, bounded to ordinary Chinese counts.
inline std::string number(View& s) {
    std::string digits;
    unsigned long long group = 0, total = 0;
    while (!s.empty()) {
        auto ch = first_char(s);
        constexpr View numerals = "零一二三四五六七八九";
        auto p = numerals.find(ch);
        if (digit(s.front())) digits += s.front();
        else if (ch == "幺") digits += '1';
        else if (ch == "两") digits += '2';
        else if (ch == "〇") digits += '0';
        else if (p != View::npos) digits += char('0' + p / 3);
        else {
            if (s.starts_with("千克") || s.starts_with("千米") || s.starts_with("千瓦")) break;
            unsigned unit = ch == "十" ? 10u : ch == "百" ? 100u : ch == "千" ? 1000u : ch == "万" ? 10000u : 0u;
            if (!unit || (unit > 10 && digits.empty() && !group) || digits.size() > 8) break;
            unsigned long long n = digits.empty() && !group ? 1 : 0;
            for (char d : digits) n = n * 10 + static_cast<unsigned>(d - '0');
            if (unit == 10000) {
                total += (group + n) * unit;
                group = 0;
            } else group += n * unit;
            digits.clear();
        }
        s.remove_prefix(ch.size());
    }
    if (!group && !total) return digits;
    if (digits.size() > 8) return std::to_string(total + group) + digits;
    unsigned n = 0;
    for (char d : digits) n = n * 10 + static_cast<unsigned>(d - '0');
    return std::to_string(total + group + n);
}

inline int english_number(View word) {
    constexpr View names[] = {"zero","one","two","three","four","five","six","seven","eight","nine",
                              "ten","eleven","twelve","thirteen","fourteen","fifteen","sixteen",
                              "seventeen","eighteen","nineteen","twenty","thirty","forty","fifty",
                              "sixty","seventy","eighty","ninety"};
    int i = 0;
    for (auto name : names) {
        if (word == name) return i < 20 ? i : (i - 18) * 10;
        ++i;
    }
    return -1;
}

// Never use a successful numeric comparison as permission to translate.
inline bool language_changed(View original, View output) {
    struct Counts { size_t han = 0, latin = 0, kana = 0, hangul = 0; };
    auto count = [](View s) {
        Counts c;
        while (!s.empty()) {
            auto ch = first_char(s);
            if (ch.size() == 3) {
                if (ch >= "一" && ch <= "鿿") ++c.han;
                if (ch >= "ぁ" && ch <= "ヿ") ++c.kana;
                if (ch >= "가" && ch <= "힣") ++c.hangul;
            } else if (letter(s[0]) || (s[0] >= 'A' && s[0] <= 'Z')) ++c.latin;
            s.remove_prefix(ch.size());
        }
        return c;
    };
    auto a = count(original), b = count(output);
    if (a.kana >= 3) return !b.kana && b.han + b.latin >= 3;
    if (a.hangul >= 3) return !b.hangul && b.han + b.latin >= 3;
    if (a.han >= 2 && !a.kana && !a.hangul)
        return (!b.han && b.latin + b.kana + b.hangul >= 2) ||
               (a.han >= 8 && b.han * 5 < a.han && b.latin > a.latin + 12);
    return a.latin >= 3 && !a.han && !a.kana && !a.hangul &&
           (b.han + b.kana + b.hangul >= 2 && b.latin * 2 < a.latin);
}

// Keep the letters as well as the digits in part numbers. Whitespace between
// a prefix and the number is common in dictated text.
inline std::vector<std::string> model_ids(View s) {
    std::vector<std::string> ids;
    while (!s.empty()) {
        if (!letter(s.front())) { s.remove_prefix(1); continue; }
        size_t n = 1;
        while (n < s.size() && letter(s[n])) ++n;
        View name = s.substr(0, n);
        s.remove_prefix(n);
        if (name.size() != 1 && name != "esp" && name != "rk" && name != "stm" && name != "gpio") continue;
        if (name.size() == 1 && View("sxhtmrva").find(name) == View::npos) continue;
        while (s.starts_with(' ')) s.remove_prefix(1);
        if (s.empty() || !digit(s.front())) continue;
        auto end = s.find_first_not_of("0123456789");
        ids.push_back(std::string(name) + std::string(s.substr(0, end)));
        s.remove_prefix(std::min(end, s.size()));
    }
    return ids;
}

struct Facts {
    std::vector<std::string> values;
    bool negative = false, conditional = false, exception = false, percent = false;
    bool deferred = false, cancelled = false;
    bool operator==(const Facts&) const = default;
};

inline View unit_after(View s) {
    while (s.starts_with(' ')) s.remove_prefix(1);
    // Keep engineering values tied to their units. A short ASCII abbreviation
    // must end at a word boundary ("5 versions" is not a voltage).
    if (auto unit = prefix(s, {"mah","ma","kw","gb","mb","tb","kb","mm","cm","hz","v","w","a"});
        !unit.empty() && (unit.size() == s.size() || !letter(s[unit.size()]))) return unit;
    if (s.starts_with("毫安时")) return "mah";
    if (s.starts_with("毫安")) return "ma";
    if (s.starts_with("千瓦")) return "kw";
    if (s.starts_with("伏")) return "v";
    if (s.starts_with("瓦")) return "w";
    if (s.starts_with("安培") || s.starts_with("安")) return "a";
    if (s.starts_with("毫米")) return "mm";
    if (s.starts_with("厘米")) return "cm";
    if (s.starts_with("赫兹")) return "hz";
    if (!prefix(s, {"小时","个小时","hours","hour"}).empty()) return "h";
    if (!prefix(s, {"分钟","minutes","minute"}).empty()) return "min";
    if (!prefix(s, {"毫秒","milliseconds"}).empty()) return "ms";
    if (!prefix(s, {"秒","seconds","second"}).empty()) return "s";
    if (!prefix(s, {"公斤","千克","kg"}).empty()) return "kg";
    if (!prefix(s, {"公里","千米","km"}).empty()) return "km";
    if (!prefix(s, {"美元","dollars","usd"}).empty()) return "usd";
    if (!prefix(s, {"块钱","元","人民币","块"}).empty()) return "元";
    return prefix(s, {"克","米","斤","毫升","升","英寸"});
}

// Spoken list markers can become Markdown numbering. Keep quantities and
// ordinal facts such as “第二次实验”, “第一天” and “第三个版本” intact.
inline View list_marker(View s, bool enumerated) {
    auto mark = prefix(s, {"第一","第二","第三","第四","第五","第六","第七","第八","第九","第十"});
    if (mark.empty()) return prefix(s, {"一是","二是","三是","四是","五是","一的话","二的话","三的话"});
    auto rest = s.substr(mark.size());
    if (rest.starts_with("个")) {
        mark = s.substr(0, mark.size() + View("个").size());
        rest = s.substr(mark.size());
        if (enumerated || !prefix(rest, {"就是","是","要","请","需要"}).empty()) return mark;
    }
    return prefix(rest, {"，",",","、","：",":"," ","的话"}).empty() ? View{} : mark;
}

inline Facts facts(View s, bool structured = false) {
    Facts result;
    auto& values = result.values;
    const bool enumerated = structured && has(s, {"第一个"}) && has(s, {"第二个"}) && has(s, {"第三个"});
    bool line_start = true;
    bool after_colon = false;
    while (!s.empty()) {
        if (structured) {
            auto skip = list_marker(s, enumerated);
            if (skip.empty()) skip = prefix(s, {"一个个","一个","同一段","一段话","一段文字","一遍","一把"});
            if (!skip.empty() && !s.starts_with("一个小时") && !s.starts_with("一个月")) {
                s.remove_prefix(skip.size());
                continue;
            }
        }
        auto start = s;
        auto token = first_char(s);
        if (letter(s.front())) {
            size_t n = 1;
            while (n < s.size() && (letter(s[n]) || s[n] == '\'')) ++n;
            token = s.substr(0, n);
        } else if (s.starts_with("十分") && !prefix(s.substr(View("十分").size()),
                   {"满意","重要","明显","感谢","有用","喜欢","清楚","方便","困难","必要","抱歉","高兴","期待"}).empty()) {
            token = "十分";  // Degree adverb, not a score or clock reading.
        } else if (auto w = prefix(s, {"百分之","未达","未能","这一版","那一版","上一版","前一版","一方面","一下","一起","一直","一点儿","一样","一定","一会","一些","一致","一般","统一","唯一",
                                        "禁止","无需","不错","不过","不但","不仅","不管","不论","不好意思","差不多","特别","区别","分别","个别","识别","级别","类别","告别",
                                        "如果","要是","假如","只要","只有","除非","否则","暂缓","推迟","延期","暂停","稍后","取消",
                                        "今天","昨天","明天","后天","前天","上午","早上","下午","晚上","今晚","明早","明晚","中午",
                                        "下周","本周","这周","上周","星期","礼拜","下月","本月","下个月","小时","分钟","公斤","千克"});
                   !w.empty()) token = w;
        else if (auto n = number(s); !n.empty()) {
            auto spoken = start.substr(0, start.size() - s.size());
            if (ambiguous_number(spoken)) n = spoken;
            // Markdown list indices are formatting, not dictated quantities.
            if (line_start && n != "985" && n != "211" && !prefix(s, {". ",") ","、"}).empty()) {
                line_start = false;
                continue;
            }
            line_start = false;
            if (n == "00" && after_colon) { after_colon = false; continue; }
            // Only clock/calendar fields can safely lose a leading zero.
            if (n.size() == 2 && n.front() == '0' &&
                (after_colon || !prefix(s, {"点",":","：","时","分","秒","月","日","号"}).empty()))
                n.erase(0, 1);
            if (!values.empty() && (values.back() == "pm" || values.back() == "am") &&
                n.size() <= 2 && !prefix(s, {"点",":","：","时"}).empty()) {
                auto hour = std::stoi(n);
                if (hour >= 1 && hour <= 12) {
                    if (values.back() == "pm" && hour < 12) n = std::to_string(hour + 12);
                    values.pop_back();
                }
            }
            n += unit_after(s);
            values.push_back(n);
            after_colon = s.starts_with(":") || s.starts_with("：");
            if (s.starts_with("点半")) values.emplace_back("30");
            continue;
        }
        s.remove_prefix(token.size());
        after_colon = after_colon && (token == ":" || token == "：");
        if (token == "\n") line_start = true;
        else if (token != " " && token != "\t") line_start = false;

        if (token == "未达" || token == "未能" || token == "不" || token == "没" || token == "别" || token == "勿" || token == "禁止" || token == "无需" ||
            token == "never" || token == "not" || token == "no" || token == "cannot" || token.ends_with("n't"))
            result.negative = true;
        if (token == "如果" || token == "若" || token == "假如" || token == "要是" || token == "只要" ||
            token == "只有" || token == "if") result.conditional = true;
        if (token == "除非" || token == "否则" || token == "unless") result.exception = true;
        if (token == "百分之" || token == "%" || token == "％" || token == "percent") result.percent = true;
        if (token == "暂缓" || token == "推迟" || token == "延期" || token == "暂停" || token == "稍后" ||
            token == "delay" || token == "postpone") result.deferred = true;
        if (token == "取消" || token == "cancel") result.cancelled = true;

        if (token == "今晚" || token == "明晚" || token == "明早") {
            values.emplace_back(token == "今晚" ? "今天" : "明天");
            values.emplace_back(token == "明早" ? "am" : "pm");
        } else if (token == "上午" || token == "早上" || token == "am") values.emplace_back("am");
        else if (token == "下午" || token == "晚上" || token == "pm") values.emplace_back("pm");
        else if (token == "星期" || token == "礼拜" || token == "周") {
            values.emplace_back("周");
            if (s.starts_with("天") || s.starts_with("日")) values.emplace_back("7");
        }
        else if (token == "这周") values.emplace_back("本周");
        else if (token == "下个月") values.emplace_back("下月");
        else if (token == "today") values.emplace_back("今天");
        else if (token == "tomorrow") values.emplace_back("明天");
        else if (token == "昨天" || token == "今天" || token == "明天" || token == "后天" || token == "前天" ||
                 token == "中午" || token == "下周" || token == "本周" || token == "上周" ||
                 token == "下月" || token == "本月") values.emplace_back(token);
        else if (int n = english_number(token); n >= 0) {
            if (n >= 20 && !s.empty() && (s[0] == ' ' || s[0] == '-')) {
                size_t end = 1;
                while (end < s.size() && letter(s[end])) ++end;
                if (auto d = english_number(s.substr(1,end-1)); d > 0 && d < 10) {
                    n += d;
                    s.remove_prefix(end);
                }
            }
            values.emplace_back(std::to_string(n) + std::string(unit_after(s)));
        }
    }
    return result;
}

// Keep facts in earlier clauses. In "明天上午九点，不对，下午三点"
// the hour is withdrawn, but the day still applies.
inline void apply_correction(std::string& source) {
    View text = source;
    for (View marker : {"不对","说错了","我改口","哦不","不是，","改成","i mean "}) {
        auto pos = text.rfind(marker);
        if (!pos || pos == View::npos) continue;
        auto next = skip_fillers(text.substr(pos + marker.size()));
        if (next.empty()) continue;
        auto before = text.substr(0, pos);
        auto trim = [](View& s) {
            for (View p : {"，",",","。"," ","、","呃","嗯"})
                if (s.ends_with(p)) { s.remove_suffix(p.size()); return true; }
            return false;
        };
        while (trim(before)) {}
        size_t begin = 0;
        for (View p : {"，",",","。","；",";","\n"}) {
            auto at = before.rfind(p);
            if (at != View::npos && at + p.size() > begin) begin = at + p.size();
        }
        auto old = before.substr(begin);
        if (old.empty()) continue;
        // Don't mistake a statement such as "这个结果不对" for a retraction.
        if (marker == "不对" && before.size() == pos && facts(old).values.empty()) continue;
        if (marker == "改成" && (before.size() == pos || facts(old).values.empty())) continue;
        // A bare replacement hour inherits the speaker's date and time of day,
        // even when the clause starts with a subject, e.g. 我明天上午9点，不对，10点半.
        auto clock = [](View s) {
            const auto hour = number(s);
            return !hour.empty() && hour.size() <= 2 && !prefix(s, {"点","时",":","："}).empty();
        };
        auto replacement = next;
        replacement.remove_prefix(prefix(next, {"应该是","是","改成","改到"}).size());
        const auto period = prefix(replacement, {"上午","下午","早上","中午","晚上"});
        bool replaced_hour = false;
        if (clock(replacement.substr(period.size()))) {
            for (View part : {"上午","下午","早上","中午","晚上"}) {
                auto at = old.rfind(part);
                if (at == View::npos || !clock(old.substr(at + part.size()))) continue;
                begin += at + (period.empty() ? part.size() : 0);
                replaced_hour = true;
                break;
            }
        }
        if (!replaced_hour) {
            for (View day : {"今天","明天","后天","昨天","前天"}) {
                if (old.starts_with(day) && !has(next, {"今天","明天","后天","昨天","前天","明早","明晚","今晚","周","星期"}))
                    begin += day.size();
            }
        }
        source.erase(begin, source.size() - next.size() - begin);
        break;
    }
}

}  // namespace typevoice::semantic_detail

namespace typevoice {

inline std::string collapse_address(const std::string& text) {
    using namespace semantic_detail;
    auto name = address(text);
    if (name.empty()) return text;
    auto rest = after_calls(text, name);
    auto once = skip_fillers(text).substr(name.size());
    if (rest.size() == once.size()) return text;
    return std::string(name) + std::string(rest);
}

// Remove a stand-alone introductory filler clause only when a full message
// follows it. Keep opinions ("我觉得"), conditionals and quoted speech intact.
inline std::string prepare_dictation(const std::string& raw) {
    using namespace semantic_detail;
    const auto text = collapse_address(raw);
    auto clause = skip_fillers(text);
    if (clause.starts_with("就是")) clause.remove_prefix(View("就是").size());
    if (clause.starts_with("我我")) clause.remove_prefix(View("我").size());
    auto lead = prefix(clause, {"我的意思就是说", "我的意思是", "我就是想说", "我想说的是", "我就想说", "我想说"});
    if (lead.empty()) return text;
    auto rest = clause.substr(lead.size());
    auto tail = prefix(rest, {"啊", "呢", "嘛", "呀"});
    rest.remove_prefix(tail.size());
    if (prefix(rest, {"，", ",", "、"}).empty()) return text;
    rest.remove_prefix(first_char(rest).size());
    if (rest.size() < 18 || !prefix(rest, {"但", "可是", "却", "如果", "“", "不是"}).empty()) return text;
    return std::string(rest);
}

// This is a reason to ask for a second review, not a text replacement rule.
inline bool semantic_risk(const std::string& raw, const std::string& polished, bool structured = false) {
    using namespace semantic_detail;
    if (raw == polished) return false;
    if (polished.empty() || language_changed(raw, polished)) return true;
    auto lower = [](std::string s) {
        for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        return s;
    };
    auto source = lower(raw), target = lower(polished);
    apply_correction(source);
    if (structured) {
        // A speaker may restart an identical noun phrase after a pause.
        // Match the explicit comparison when the draft names both versions.
        if (!has(target, {"不一样","不同"}) && has(target, {"原架构","原仓库","旧架构","旧版本"}) &&
            has(target, {"新架构","新版本"})) {
            auto pos = source.find("不一样");
            if (pos != View::npos) source.replace(pos, View("不一样").size(), "有区别");
        }
        // Collapse a false start only if the latter phrase repeats it verbatim.
        for (View phrase : {"一组","一套","一份"}) {
            auto first = source.find(phrase), last = source.rfind(phrase);
            if (first >= last || last - first > 72) continue;
            auto stop = std::min(source.find("。", first), source.find("，", first));
            if (stop < last && stop > first + phrase.size() &&
                source.compare(first, stop - first, source, last, stop - first) == 0 &&
                has(View(source).substr(stop, last - stop), {"我我","我后我","就是说","我想说"}))
                source.erase(first, phrase.size());
        }
    }
    auto name = address(source);
    if (!name.empty() && !skip_fillers(target).starts_with(name)) return true;
    auto a = after_calls(source, name);
    auto b = after_calls(target, name);
    if (!skip_fillers(a).empty() && skip_fillers(b).empty()) return true;
    for (View name : {"freecad","kicad","solidworks","cuda","fpc","esp32"})
        if (a.find(name) != View::npos && b.find(name) == View::npos) return true;
    return model_ids(a) != model_ids(b) || facts(a, structured) != facts(b, structured) ||
           reversed_steps(a, b) || request_lost(a, b);
}

}  // namespace typevoice
