#pragma once

#include <string>
#include <string_view>

namespace typevoice {

// Treat 985 and 211 as separate school labels only in an education context.
// Read the entire digit run so a year, phone number or code cannot match by suffix.
inline std::string format_school_labels(std::string_view text) {
    using View = std::string_view;
    auto digit = [](View s) -> char {
        if (s.empty()) return 0;
        if (s.front() >= '0' && s.front() <= '9') return s.front();
        if (s.starts_with("幺")) return '1';
        if (s.starts_with("〇")) return '0';
        constexpr View digits = "零一二三四五六七八九";
        auto pos = s.size() >= 3 ? digits.find(s.substr(0, 3)) : View::npos;
        return pos == View::npos ? 0 : char('0' + pos / 3);
    };
    auto read = [&](View& s) {
        std::string code;
        while (char d = digit(s)) {
            code += d;
            s.remove_prefix(s.front() >= '0' && s.front() <= '9' ? 1 : 3);
        }
        return code;
    };
    auto after_separator = [](View s) {
        while (s.starts_with(' ')) s.remove_prefix(1);
        if (s.starts_with("、") || s.starts_with("，")) s.remove_prefix(3);
        else if (s.starts_with(',')) s.remove_prefix(1);
        while (s.starts_with(' ')) s.remove_prefix(1);
        return s;
    };
    auto label = [](View code) { return code == "985" || code == "211"; };
    std::string out;
    auto s = text;
    while (!s.empty()) {
        if (!digit(s)) {
            out += s.front();
            s.remove_prefix(1);
            continue;
        }
        auto start = s;
        auto code = read(s);
        auto original = start.substr(0, start.size() - s.size());
        bool joined = code == "985211" || code == "211985";
        if (!joined && !label(code)) { out += original; continue; }
        auto rest = after_separator(s);
        auto next = read(rest);
        bool pair = label(code) && label(next) && code != next;
        auto suffix = after_separator(pair ? rest : s);
        bool first_class = suffix.starts_with("双一流") || suffix.starts_with("双1流");
        bool school = first_class || suffix.starts_with("大学") || suffix.starts_with("高校") ||
                      suffix.starts_with("院校") || suffix.starts_with("工程") || suffix.starts_with("毕业") ||
                      suffix.starts_with("和双一流") || suffix.starts_with("或双一流") ||
                      suffix.starts_with("才可以申请") || suffix.starts_with("才能申请");
        // Keep identifiers and grouped amounts like 985,211 intact. A pair
        // dictated on its own is unambiguous only when it contains spoken digits.
        auto tail = pair ? rest : s;
        bool spoken = original != code || (pair && !after_separator(s).starts_with(next));
        bool standalone = (joined || pair) && spoken && start.size() == text.size() &&
                          (tail.empty() || tail == "。" || tail == "？");
        if (!school && !standalone) { out += original; continue; }
        if (joined) out += code.substr(0, 3) + "、" + code.substr(3);
        else if (pair) { out += code + "、" + next; s = rest; }
        else out += code;
        if (first_class) {
            out += "、双一流";
            s = suffix.substr(suffix.starts_with("双一流") ? View("双一流").size() : View("双1流").size());
        }
    }
    return out;
}

} // namespace typevoice
