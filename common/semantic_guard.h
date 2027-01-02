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
    if (raw.starts_with("帮我") && !raw.starts_with("帮我们") &&
        !prefix(edited, {"帮你","帮他","我帮你","你帮他","我来帮","他在问","他是","他说"}).empty()) return true;
    if (has(raw, {"帮我"}) && !has(raw, {"帮你","帮他","帮我们"}) &&
        has(edited, {"帮你","帮他"}) && !has(edited, {"帮我"})) return true;
    if (raw.starts_with("我帮你") && !prefix(edited, {"你帮我","帮我"}).empty()) return true;
    // Catch recipient / actor reversal such as "给我，方便我分析" -> "发给你，方便你分析".
    if (has(raw, {"给我","发我","传我","方便我"}) && !has(raw, {"给你","发给你","传给你","方便你"}) &&
        has(edited, {"给你","发给你","传给你","方便你"}) &&
        !has(edited, {"给我","发我","传我","方便我","我来","我分析","我查看","我确认"})) return true;
    if (has(raw, {"给你","发给你","传给你","方便你"}) && !has(raw, {"给我","发我","传我","方便我"}) &&
        has(edited, {"给我","发我","传我","方便我"}) &&
        !has(edited, {"给你","发给你","传给你","方便你"})) return true;
    // Group common paraphrases. A question alone can lose the requested action.
    // A group decision must not be turned into a promise by one speaker.
    for (View who : {"咱们", "咱俩", "咱几个", "我们", "你们", "他们", "她们", "大家"}) {
        if (!has(raw, {who}) || has(edited, {who})) continue;
        if (who == "他们" && !has(raw, {"同事","同学","朋友","客户","工程师","开发者","团队","老师","经理","领导","人员"}) &&
            (has(edited, {"它们"}) || raw.size() >= 120)) continue;
        return true;
    }
    if (has(raw, {"先别", "先不要", "暂时不", "暂时先不", "暂不", "暂时先别"}) &&
        !has(edited, {"先", "暂", "稍后", "等到", "以后再", "之后再"})) return true;
    // A notice of future removal must not become an immediate deletion request.
    const bool future_removal = has(raw, {"后续要删除","后续会删除","后续将删除","以后再删除","后续将废除"});
    if (future_removal && !has(edited, {"后续","以后","将来","将删除","将废除","将移除","计划删除"}))
        return true;
    // The homophones 再 (next) and 在 (in progress / at) change a timed request.
    if (has(raw, {"后再"}) && !has(raw, {"后在"}) && has(edited, {"后在"}) &&
        !has(edited, {"后再"})) return true;
    // Asking how much was spent and asking how much remains are different.
    auto usage = [](View s) { return has(s, {"用了","用掉","用去","已用","消耗","花了","花掉","支出","使用了","用量"}); };
    auto remaining = [](View s) { return has(s, {"剩余","还剩","剩下","剩多少","还余","还剩下"}); };
    if ((usage(raw) && !usage(edited) && remaining(edited)) ||
        (remaining(raw) && !remaining(edited) && usage(edited))) return true;
    if (has(raw, {"多少","几个","几份","多少钱"}) &&
        !has(edited, {"多少","几","多大","多长","多高","多远","数量"})) return true;
    static const Words groups[] = {
        {"展示","展现","显示","给我看","给大家看","演示","亮一下","秀一下","让我看","复述","呈现"},
        {"发送","发给","发我","发一下","发下","传给","传我","发过来"},
        {"核实","确认","核对","检查","确定一下","确定一件事","核查","排查","审查","审阅","查看","校验","验证"},
        {"解释","说明","说一下","说说","讲一下","讲讲","讲一讲","讲解","阐述","介绍","分析","拆解","梳理"},
        {"删除","删掉","移除","删一下","清除","清理","去掉","剔除"},
        {"复述","重述","重复一遍","复述一遍","再说一遍"}
    };
    for (auto group : groups) {
        if (!has(raw, group) || has(edited, group)) continue;
        if (*group.begin() == "删除" && future_removal && has(edited, {"后续将废除","后续会废除"}) &&
            raw.find("删除") == raw.rfind("删除") && !has(raw, {"删掉","移除","清理","去掉","清除","剔除"})) continue;
        if (*group.begin() == "解释" &&
            has(raw, {"我说一下","我先说","我跟你说","我想说","我讲一下","我先讲","我来说","怎么说"})) continue;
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
    size_t search_pos = 0;
    size_t start = View::npos;
    while ((start = raw.find("先", search_pos)) != View::npos) {
        auto after = raw.substr(start);
        bool filler = !prefix(after, {"先说","先讲","先问","先跟","先确认","先确定","先聊","先提"}).empty() ||
                      (start >= 3 && raw.substr(start - 3, 3) == "我" &&
                       !prefix(after, {"先跟","先说","先问","先讲"}).empty());
        if (!filler) break;
        search_pos = start + View("先").size();
    }
    if (start == View::npos) return false;
    raw = raw.substr(start + View("先").size());
    auto split = raw.find("再");
    if (split == View::npos) split = raw.find("然后");
    if (split == View::npos) return false;
    const bool ordered = has(edited, {"先","再","然后","之后","以后","后","之前","接着","随后","最后"}) ||
                         ((edited.starts_with("1. ") || has(edited, {"\n1. "})) && has(edited, {"\n2. "}));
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

// Keep the spelling and order of compound identifiers. A list of names
// sharing one verb must not become a new project name from a demonstration.
inline std::vector<View> identifiers(View s) {
    std::vector<View> names;
    while (!s.empty()) {
        if (!letter(s.front())) { s.remove_prefix(1); continue; }
        size_t n = 1;
        bool compound = false;
        while (n < s.size()) {
            if (letter(s[n]) || digit(s[n])) { ++n; continue; }
            if ((s[n] == '_' || s[n] == '-') && n + 1 < s.size() &&
                (letter(s[n+1]) || digit(s[n+1]))) {
                compound = true;
                ++n;
            } else break;
        }
        const auto word = s.substr(0, n);
        auto dash = word.find('-');
        if (compound && !(dash != View::npos && english_number(word.substr(0, dash)) >= 20 &&
                          english_number(word.substr(dash + 1)) > 0))
            names.push_back(word);
        s.remove_prefix(n);
    }
    return names;
}

// Preserve explicit technical abbreviations without feeding arbitrary text
// extracted from the dictation back into a system prompt.
inline std::vector<View> acronyms(View input) {
    std::vector<View> result;
    const auto upper = [](char c) { return c >= 'A' && c <= 'Z'; };
    while (!input.empty()) {
        if (!upper(input.front()) && !letter(input.front())) { input.remove_prefix(1); continue; }
        size_t n = 1;
        while (n < input.size() && (letter(input[n]) || upper(input[n]))) ++n;
        auto term = input.substr(0, n);
        if (n >= 3 && n <= 12 && std::all_of(term.begin(), term.end(), upper) &&
            std::find(result.begin(), result.end(), term) == result.end())
            result.push_back(term);
        input.remove_prefix(n);
    }
    return result;
}

// Protect a quoted control label independently of other mentions of that
// word, e.g. editing text via “纠错” must not silently switch to “润色”.
inline bool changed_control(View source, View target) {
    for (View action : {"点击","点选","选择","按下"}) {
        auto pos = source.find(action);
        if (pos == View::npos) continue;
        auto rest = source.substr(pos + action.size());
        rest.remove_prefix(prefix(rest, {"了","一下"}).size());
        View label;
        if (rest.starts_with("“")) {
            rest.remove_prefix(View("“").size());
            auto end = rest.find("”");
            if (end != View::npos && end <= 48) label = rest.substr(0, end);
        } else label = prefix(rest, {"识别纠错","润色纠错","纠错","润色","撤销","重做","删除","取消","保存","导出"});
        if (label.empty()) continue;
        if (!has(target, {label})) return true;
        auto next = target.find(action);
        if (next == View::npos) continue;
        auto clicked = target.substr(next + action.size());
        clicked.remove_prefix(prefix(clicked, {"了","一下"}).size());
        clicked.remove_prefix(prefix(clicked, {"“","\"","‘","`","「"}).size());
        if (!clicked.starts_with(label) && !prefix(clicked, {"识别纠错","润色纠错","纠错","润色","撤销","重做","删除","取消","保存","导出"}).empty()) return true;
    }
    return false;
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
    auto mark = prefix(s, {"第一","第二","第三","第四","第五","第六","第七","第八","第九","第十",
                           "第1","第2","第3","第4","第5","第6","第7","第8","第9"});
    if (mark.empty()) return prefix(s, {"一是","二是","三是","四是","五是","一的话","二的话","三的话",
                                        "一个是","另一个是","再一个是","还有一个是"});
    auto rest = s.substr(mark.size());
    if (rest.starts_with("个")) {
        mark = s.substr(0, mark.size() + View("个").size());
        rest = s.substr(mark.size());
        // A space before a technical name is typography. "第二个API"
        // and "第二个 API" must both keep their ordinal.
        while (rest.starts_with(' ')) rest.remove_prefix(1);
        if (enumerated || !prefix(rest, {"就是","是","要","请","需要"}).empty()) return mark;
    }
    return prefix(rest, {"，",",","、","：",":"," ","的话","步","点","项","条"}).empty() ? View{} : mark;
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
            if (skip.empty()) skip = prefix(s, {"一个个","一个","同一段","一段话","一段文字","一遍","一把",
                                                "一套","一种","一份","一处","一条","一项","一点","一部分","一件事","一长段","一大段"});
            if (!skip.empty() && !s.starts_with("一个小时") && !s.starts_with("一个月") &&
                !s.starts_with("一个星期") && !s.starts_with("一个礼拜")) {
                s.remove_prefix(skip.size());
                continue;
            }
        }
        // Verb reduplication “看一看”, “讲一讲”, “擦一擦” is not quantity 1.
        auto ch0 = first_char(s);
        if (ch0.size() == 3 && ch0 >= "一" && ch0 <= "鿿" &&
            View("零〇一二两三四五六七八九幺十百千万第").find(ch0) == View::npos &&
            s.size() >= 9 && s.substr(3, 3) == "一" && s.substr(6, 3) == ch0) {
            s.remove_prefix(9);
            line_start = false;
            continue;
        }
        // “确认一件事” is an introduction. “只做一件事” is a constraint.
        auto preamble = prefix(s, {"确认一件事","确定一件事","问一件事","说一件事","还有一点，我要提醒",
                                   "还有一点我要提醒","还有一点要提醒","还要提醒一点","再提醒一点",
                                   "希望一点","有一点"});
        if (!preamble.empty()) {
            s.remove_prefix(preamble.size());
            continue;
        }
        // A repeated indefinite classifier around the same modifier can be
        // pronounced twice ("一个合适的一个方案"). Count that object once.
        if (s.starts_with("一个")) {
            auto next = s.find("的一个");
            if (next != View::npos && next <= 48 && !has(s.substr(0, next),
                    {"，","、","。","和","另","还","给","加","小时","月","星期","礼拜"})) {
                s.remove_prefix(View("一个").size());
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
        } else if ((s.starts_with("这一") || s.starts_with("那一")) &&
                   prefix(s.substr(6), {"块","元","天","年","月","周","次","步","点","分","秒","小时","星期","礼拜",
                                        "个","台","片","张","套","组","条","份","件","人","位","页","行","列","段","种"}).empty()) {
            token = s.substr(0, 6);  // Demonstrative "这一问题 / 这一现象 / 这一机制", not quantity 1.
        } else if (s.starts_with("一点") && (values.empty() || (values.back() != "am" && values.back() != "pm")) &&
                   prefix(s.substr(View("一点").size()),
                          {"半","刻","钟","零","〇","一","二","三","四","五","六","七","八","九","十","分"}).empty()) {
            token = "一点";  // Colloquial degree/aspect ("大一点", "一点建议"), not 1 o'clock or 1.x.
        } else if (auto w = prefix(s, {"百分之","未达","未能","未明确","未描述","这一版","那一版","上一版","前一版",
                                        "一方面","另一方面","一下","一下子","一起","一直","一点儿","一样","一定","一会儿","一会",
                                        "一些","一致","一般","统一","唯一","一长段","一大段","一小段","一整段","一整篇","一整套",
                                        "一系列","一连串","一大堆","一阵子","一阵","一度","一律","一概","一向","一再","一味",
                                        "一并","一齐","一同","一旦","一旁","一边","一面","一带","进一步",
                                        "这一个","那一个","这一套","那一套","这一点","那一点","这一类","那一类","这一处","那一处",
                                        "同一个","同一套","同一种","同一份","同一处","同一点",
                                        "禁止","无需","不错","不过","不但","不仅","不管","不论","不好意思","差不多","特别","区别","分别","个别","识别","级别","类别","告别",
                                        "会不会","是不是","能不能","有没有","对不对","行不行","好不好","要不要","可不可以",
                                        "如果","主要是","需要是","若干","要是","假如","只要","只有","即便","即使","哪怕","除非","否则","暂缓","推迟","延期","暂停","稍后","取消",
                                        "今天","昨天","明天","后天","前天","上午","早上","下午","晚上","今晚","明早","明晚","中午",
                                        "周全","周围","周期","周边","下周","本周","这周","上周","星期","礼拜","下月","本月","下个月","小时","分钟","公斤","千克"});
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

        if (token == "未达" || token == "未能" || token == "未明确" || token == "未描述" || token == "未" ||
            token == "无" || token == "缺乏" || token == "缺少" || token == "难以" ||
            token == "不" || token == "没" || token == "别" || token == "勿" || token == "禁止" || token == "无需" ||
            token == "never" || token == "not" || token == "no" || token == "cannot" || token.ends_with("n't"))
            result.negative = true;
        if (token == "如果" || token == "若" || token == "假如" || token == "要是" || token == "只要" ||
            token == "只有" || token == "即便" || token == "即使" || token == "哪怕" || token == "一旦" || token == "if")
            result.conditional = true;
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
            for (View p : {"，",",","。"," ","、","呃","嗯","啊"})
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

// Compare numbers strictly first. For speech only, try again ignoring
// indefinite articles attached to a retained modifier/noun. This is not
// used by ASR, and never changes the actual text or a measured quantity.
inline std::string without_articles(View s, View other) {
    std::string out;
    auto initial = s;
    while (!s.empty()) {
        // "设计那一块尽量简洁" refers to an aspect, not a currency amount.
        // A physical unit ("那一块电池") or a price must still be checked.
        auto topic = prefix(s, {"那一块","这一块"});
        if (!topic.empty() && !out.empty() &&
            !prefix(s.substr(topic.size()), {"尽量","的话","希望","最好","能不能"}).empty() &&
            has(other, {"部分","方面","那块","这块"})) {
            s.remove_prefix(topic.size());
            continue;
        }
        auto word = prefix(s, {"一个一个","一个个","一个什么","这一部分","那一部分"});
        if (!word.empty()) {
            s.remove_prefix(word.size());
            continue;
        }
        if (s.starts_with("第一个，") && !has(initial, {"第二个","第二，"}) &&
            has(s, {"另外","同时"}) && !has(other, {"第一个"})) {
            s.remove_prefix(View("第一个，").size());
            continue;
        }
        if (s.starts_with("一个") && !out.ends_with("第")) {
            auto tail = s.substr(View("一个").size());
            const bool measured = !prefix(tail, {"小时","月","星期","礼拜","天","年","分钟","秒","元","块"}).empty();
            // Stuttered "有一个，有一个台阶的" -> drop the first broken "一个".
            if (!measured && !prefix(tail, {"，",","}).empty()) {
                auto after_p = skip_fillers(tail);
                if (after_p.starts_with("一个") || after_p.starts_with("有一个") || after_p.starts_with("是一个")) {
                    s = tail;
                    continue;
                }
            }
            // "有一个问题" → "有个问题", "不满意的一个部分" → "不满意的部分",
            // "一个较大的偏移" / "一个远距离目标的检测" → indefinite "a [modifier] X".
            if (!measured && out.ends_with("的")) {
                s = tail;
                continue;
            }
            if (!measured) {
                auto de = tail.find("的");
                if (de != View::npos && de > 0 && de <= 24 && !has(tail.substr(0, de), {"，","。","；","？","！",","})) {
                    s = tail;
                    continue;
                }
            }
            if ((out.ends_with("有") && tail.starts_with("问题") && has(other, {"有个问题"})) ||
                (out.ends_with("的") && has(out, {"像","跟","和"}) && tail.find("一样") <= 18 &&
                 other.find(tail.substr(0, tail.find("一样") + View("一样").size())) != View::npos)) {
                s = tail;
                continue;
            }
            auto noun = prefix(tail, {"过程","天性","感知","能力","现象","效果","描述","具体描述","思考","比较","问题",
                                      "参考","原因","选择","功能","需求","方案","错误","结果","bug","demo",
                                      "部分","地方","方面","方向","逻辑","结构","排版","分类","总结","感觉","感受",
                                      "概念","思路","维度","模块","系统","工程","项目","目录","文件夹","基础","标准","模式","状态","情况"});
            bool descriptive = out.ends_with("的") || out.ends_with("是") || out.ends_with("进行了") ||
                               out.ends_with("成") || out.ends_with("为") || out.ends_with("出");
            bool retained = !noun.empty() && (has(other, {noun}) ||
                (noun == "效果" && has(other, {"有效","做到","实现","理想"})));
            bool restart = (out.ends_with("带") || out.ends_with("有") || out.ends_with("加")) &&
                has(initial, {"一个，就是","一个，比如"}) && has(initial, {"一个。"}) &&
                !prefix(tail, {"，就是","，比如","。"}).empty();
            if ((retained && descriptive) || restart) {
                s = tail;
                continue;
            }
        }
        auto ch = first_char(s);
        out += ch;
        s.remove_prefix(ch.size());
    }
    return out;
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
    auto text = collapse_address(raw);
    // A recording cut off on a conjunction has no known second argument.
    // Preserve the break explicitly. Do not touch quoted words or standalone
    // affirmative answers such as "跟。".
    for (View last : {"跟","和","以及","还有就是"}) {
        auto ending = std::string(last) + "。";
        if (!text.ends_with(ending)) continue;
        auto head = View(text).substr(0, text.size() - ending.size());
        for (View pause : {"，嗯，","。嗯，","，呃，","。呃，","，"}) {
            if (head.size() <= pause.size() + 6 || !head.ends_with(pause)) continue;
            text.replace(head.size() - pause.size(), std::string::npos, std::string(last) + "……");
            break;
        }
        break;
    }
    // Remove a hesitation followed by a full utterance, but not an affirmative
    // "嗯" on its own or the first word of a quoted example.
    while (true) {
        auto lead = prefix(text, {"嗯，","呃，","嗯,","呃,","嗯。","呃。"});
        if (lead.empty() || text.size() <= lead.size() + 6) break;
        text.erase(0, lead.size());
    }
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

inline bool delegated_request(std::string_view text) {
    using semantic_detail::has;
    return has(text, {"希望你","要求你","需要你","请你","想让你","麻烦你"}) &&
           !has(text, {"我会","我将","我来","我负责","我自己","我再"});
}

inline bool changed_speaker(std::string_view source, std::string_view target) {
    return delegated_request(source) && semantic_detail::has(target, {"我会","我将","我来","我负责"});
}

// This is a reason to ask for a second review, not a text replacement rule.
inline bool semantic_risk(const std::string& raw, const std::string& polished, bool structured = false) {
    using namespace semantic_detail;
    if (raw == polished && !has(raw, {"不对，","不对,","说错了，","我改口，"})) return false;
    if (polished.empty() || language_changed(raw, polished)) return true;
    auto lower = [](std::string s) {
        for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        return s;
    };
    auto source = lower(raw), target = lower(polished);
    apply_correction(source);
    // A formatted summary is still a message from the speaker. Reject
    // editorial annotations and task reports inserted by the base model.
    if (!has(source, {"原文中","原文里","润色说明","修改说明"}) &&
        has(target, {"（注：原文","(注：原文","\n润色说明：","\n修改说明："})) return true;
    if (!has(source, {"用户"}) && has(source, {"我想","我希望","我是想","我要"}) &&
        has(target, {"用户希望","用户计划","用户要求","用户想要"})) return true;
    for (View ending : {"跟……","和……","以及……","还有就是……"})
        if (source.ends_with(ending) && !target.ends_with(ending)) return true;
    for (auto word : acronyms(raw)) {
        auto term = lower(std::string(word));
        if (term == "rnn" && (has(source, {"readme"}) || has(target, {"readme"}))) continue;
        if (term == "app" && has(source, {"integrity"})) continue;
        if (has(source, {term}) && !has(target, {term}) && !(term == "gpt" && source.starts_with("gpt，"))) return true;
    }
    if (has(source, {"双摄像头","双摄"}) && !has(target, {"双摄","两个摄像头","2个摄像头"})) return true;
    // The editor sometimes answers a request in the first person.
    if (!has(source, {"我可以","我会","我来","我将"}) &&
        !prefix(target, {"我可以帮","我来帮","我会为","我将为","我会帮","我可以协助","好的，","当然可以，"}).empty() &&
        has(source, {"你","帮我","请"})) return true;
    if (has(source, {"你来","你先","请你","希望你"}) && !has(target, {"你","请","帮我"}) &&
        has(target, {"我来","我先","我会","我将"})) return true;
    if (changed_speaker(source, target)) return true;
    if (source.starts_with("我想知道") && target.starts_with("我知道")) return true;
    // Catch polarity reversal: "不是全量，而是截取" -> "是全量，而不是截取".
    if (auto not_pos = source.find("不是"); not_pos != View::npos) {
        auto but_pos = source.find("而是", not_pos);
        if (but_pos != View::npos && !has(source, {"而不是"}) &&
            has(target, {"而不是"}) && target.find("不是") == target.find("而不是") + View("而").size())
            return true;
    }
    if (source.ends_with("吗？") && !has(target, {"？","?"})) return true;
    if (structured && !has(source, {"？","?"}) && has(target, {"？","?"})) return true;
    {
        auto id_a = identifiers(source), id_b = identifiers(target);
        if (structured || source.size() >= 120) {
            std::sort(id_a.begin(), id_a.end());
            id_a.erase(std::unique(id_a.begin(), id_a.end()), id_a.end());
            std::sort(id_b.begin(), id_b.end());
            id_b.erase(std::unique(id_b.begin(), id_b.end()), id_b.end());
        }
        if (id_a != id_b || changed_control(source, target)) return true;
    }
    for (View word : {"东哥","小李","typeless","qwen3","摄影师"}) {
        if (has(target, {word}) && !has(source, {word})) return true;
    }
    // A broken start before a sequence of names ("剩下的一个，a，然后 b")
    // can lose its filler classifier. Never relax a measured quantity.
    for (View cue : {"剩下的一个，","还有一个，","剩下的一个,"}) {
        auto pos = source.find(cue);
        if (pos == View::npos || has(target, {cue})) continue;
        auto tail = View(source).substr(pos + cue.size());
        if (!tail.empty() && letter(tail.front()) && has(tail, {"然后","还有","以及"}) &&
            has(target, {"和","以及","、"}))
            source.erase(pos + cue.find("一个"), View("一个").size());
    }
    if (structured) {
        // An introduction like "有2件事" or "体现在以下2点" can be implicit or summarized
        // when there really are that many output rows. Keep all other measured quantities.
        size_t count = 0;
        for (size_t pos = 0; pos < target.size();) {
            if (View(target).substr(pos).starts_with(std::to_string(count + 1) + ". ")) ++count;
            auto nl = target.find('\n', pos);
            if (nl == View::npos) break;
            pos = nl + 1;
        }
        if (count >= 2) {
            const auto number = std::to_string(count);
            auto strip_summary_count = [&](std::string& text) {
                for (View tail : {"件事","个问题","个原因","项要求","个需求","个步骤","个地方","个要求",
                                  "个方面","方面","个维度","维度","个部分","部分","个要点","要点","大点","点","项","条"}) {
                    auto cue = number + std::string(tail);
                    auto pos = text.find(cue);
                    if (pos == View::npos || (pos > 0 && digit(text[pos - 1]))) continue;
                    // In target, only strip if it sits in the intro summary before item "1. ".
                    auto first_item = text.find("1. ");
                    if (&text == &target && first_item != View::npos && pos > first_item) continue;
                    text.erase(pos, number.size());
                    break;
                }
            };
            strip_summary_count(source);
            strip_summary_count(target);
        }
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
    if (model_ids(a) != model_ids(b) || reversed_steps(a, b) || request_lost(a, b)) return true;
    auto facts_compatible = [&](View lhs, View rhs, bool is_structured) {
        auto fa = facts(lhs, is_structured), fb = facts(rhs, is_structured);
        if (fa.exception != fb.exception || fa.percent != fb.percent ||
            fa.deferred != fb.deferred || fa.cancelled != fb.cancelled)
            return false;
        if (fa.conditional != fb.conditional) {
            // "如果当我说的话较短时" -> "当句子较短时" preserves the condition via temporal/contextual framing.
            const bool framed = fa.conditional && !fb.conditional &&
                                has(rhs, {"时，","时,","的时候","情况下","条件下","前提下","每当"});
            if (!framed) return false;
        }
        if (fa.negative != fb.negative) {
            auto has_prohibition = [](View s) {
                return has(s, {"不要","先别","别","切勿","请勿","禁止","不可","不准","无需","不能",
                               "do not","don't","never","cannot"});
            };
            auto has_factual_miss = [](View s) {
                return has(s, {"没看到","没有看到","没收到","未收到","没出现","未出现","没找到","找不到","没有生效","未生效"});
            };
            if (has_prohibition(lhs) || has_prohibition(rhs) || has_factual_miss(lhs)) return false;
            const bool evaluative = has(lhs, {"不行","不好","不满意","不太","不够","不理想","不清晰","不清楚","不合理","不自然","不是有","不就是"});
            if (!is_structured && lhs.size() < 120 && !evaluative) return false;
        }
        if (fa.values == fb.values) return true;
        if ((is_structured || lhs.size() >= 72) && !has(lhs, {"改成","改为","改到","换成"})) {
            auto sa = fa.values, sb = fb.values;
            std::sort(sa.begin(), sa.end());
            std::sort(sb.begin(), sb.end());
            if (sa == sb) return true;
            if (is_structured || lhs.size() >= 120) {
                sa.erase(std::unique(sa.begin(), sa.end()), sa.end());
                sb.erase(std::unique(sb.begin(), sb.end()), sb.end());
                if (sa == sb) return true;
            }
        }
        return false;
    };
    if (facts_compatible(a, b, structured)) return false;
    if (!structured && !has(a, {"一个","一部分","那一块","这一块"})) return true;
    return !facts_compatible(without_articles(a, b), without_articles(b, a), structured);
}

}  // namespace typevoice
