#pragma once

#include <string>

namespace typevoice {

inline std::string sanitize_tsv_field(std::string s) {
    for (char& c : s) {
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    }
    return s;
}

// U+2028 preserves visual line breaks without splitting a history.tsv row.
inline std::string encode_history_text(const std::string& text) {
    std::string field;
    for (char c : text) {
        if (c == '\n') field += "\u2028";
        else field += (c == '\t' || c == '\r') ? ' ' : c;
    }
    return field;
}

inline std::string decode_history_text(std::string field) {
    size_t pos = 0;
    while ((pos = field.find("\u2028", pos)) != std::string::npos) {
        field.replace(pos, sizeof("\u2028") - 1, 1, '\n');
        ++pos;
    }
    return field;
}

}  // namespace typevoice
