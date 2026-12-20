#include "tokenizer.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <sstream>

namespace qwen_asr {

namespace {

// Build GPT-2 / Qwen2 byte-level BPE unicode <-> byte tables
std::unordered_map<uint32_t, uint8_t> buildUnicodeToByte() {
    std::array<bool, 256> direct{};
    for (int b = 33; b <= 126; ++b) direct[b] = true;
    for (int b = 161; b <= 172; ++b) direct[b] = true;
    for (int b = 174; b <= 255; ++b) direct[b] = true;

    std::unordered_map<uint32_t, uint8_t> u2b;
    uint32_t n = 0;
    for (int b = 0; b < 256; ++b) {
        if (direct[b]) {
            u2b[static_cast<uint32_t>(b)] = static_cast<uint8_t>(b);
        } else {
            u2b[256 + n] = static_cast<uint8_t>(b);
            ++n;
        }
    }
    return u2b;
}

std::array<std::string, 256> buildByteToUtf8Bpe() {
    std::array<bool, 256> direct{};
    for (int b = 33; b <= 126; ++b) direct[b] = true;
    for (int b = 161; b <= 172; ++b) direct[b] = true;
    for (int b = 174; b <= 255; ++b) direct[b] = true;

    std::array<std::string, 256> b2u;
    uint32_t n = 0;
    auto encodeCp = [](uint32_t cp) -> std::string {
        std::string s;
        if (cp < 0x80) {
            s.push_back(static_cast<char>(cp));
        } else {
            s.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        return s;
    };
    for (int b = 0; b < 256; ++b) {
        uint32_t cp = direct[b] ? static_cast<uint32_t>(b) : (256 + n++);
        b2u[b] = encodeCp(cp);
    }
    return b2u;
}

std::string decodeBpeTokenToBytes(const std::string& token,
                                  const std::unordered_map<uint32_t, uint8_t>& u2b) {
    std::string out;
    out.reserve(token.size());
    size_t i = 0;
    while (i < token.size()) {
        uint8_t c = static_cast<uint8_t>(token[i]);
        uint32_t cp = 0;
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < token.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<uint8_t>(token[i + 1]) & 0x3F);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < token.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<uint8_t>(token[i + 1]) & 0x3F) << 6) |
                 (static_cast<uint8_t>(token[i + 2]) & 0x3F);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < token.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<uint8_t>(token[i + 1]) & 0x3F) << 12) |
                 ((static_cast<uint8_t>(token[i + 2]) & 0x3F) << 6) |
                 (static_cast<uint8_t>(token[i + 3]) & 0x3F);
            i += 4;
        } else {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        auto it = u2b.find(cp);
        if (it != u2b.end()) {
            out.push_back(static_cast<char>(it->second));
        } else if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        }
    }
    return out;
}

// Fast streaming JSON string parser for vocab.json {"token": id, ...}
bool parseJsonString(const char*& p, const char* end, std::string& out) {
    if (p >= end || *p != '"') return false;
    ++p;
    out.clear();
    while (p < end) {
        char c = *p++;
        if (c == '"') return true;
        if (c == '\\') {
            if (p >= end) return false;
            char e = *p++;
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (end - p < 4) return false;
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = *p++;
                        code <<= 4;
                        if (h >= '0' && h <= '9') code |= (h - '0');
                        else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                        else return false;
                    }
                    // Handle surrogate pairs if present
                    if (code >= 0xD800 && code <= 0xDBFF && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                        p += 2;
                        unsigned low = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = *p++;
                            low <<= 4;
                            if (h >= '0' && h <= '9') low |= (h - '0');
                            else if (h >= 'a' && h <= 'f') low |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') low |= (h - 'A' + 10);
                            else return false;
                        }
                        code = 0x10000 + (((code - 0xD800) << 10) | (low - 0xDC00));
                    }
                    if (code < 0x80) {
                        out.push_back(static_cast<char>(code));
                    } else if (code < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                    } else if (code < 0x10000) {
                        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xF0 | (code >> 18)));
                        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                    }
                    break;
                }
                default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string normalizeLang(const std::string& lang) {
    std::string s = trim(lang);
    if (s.empty()) return "";
    s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    for (size_t i = 1; i < s.size(); ++i) {
        s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    }
    return s;
}

}  // namespace

bool QwenTokenizer::load(const std::string& model_dir, std::string& err) {
    const std::string vocab_path = model_dir + "/vocab.json";
    std::ifstream f(vocab_path, std::ios::binary);
    if (!f) {
        err = "Cannot open " + vocab_path;
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string content = ss.str();

    const auto u2b = buildUnicodeToByte();
    id_to_piece_.assign(152000, "");
    bpe_token_to_id_.clear();
    bpe_token_to_id_.reserve(160000);

    const char* p = content.data();
    const char* end = p + content.size();
    auto skipWs = [&]() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    };

    skipWs();
    if (p >= end || *p != '{') {
        err = "Invalid vocab.json format";
        return false;
    }
    ++p;

    std::string tok;
    while (p < end) {
        skipWs();
        if (p < end && *p == '}') break;
        if (!parseJsonString(p, end, tok)) {
            err = "Failed parsing key in vocab.json";
            return false;
        }
        skipWs();
        if (p >= end || *p != ':') {
            err = "Expected ':' in vocab.json";
            return false;
        }
        ++p;
        skipWs();
        int id = 0;
        bool has_digit = false;
        while (p < end && std::isdigit(static_cast<unsigned char>(*p))) {
            id = id * 10 + (*p - '0');
            ++p;
            has_digit = true;
        }
        if (!has_digit) {
            err = "Expected integer id in vocab.json";
            return false;
        }
        if (id >= static_cast<int>(id_to_piece_.size())) {
            id_to_piece_.resize(static_cast<size_t>(id) + 1);
        }
        id_to_piece_[id] = decodeBpeTokenToBytes(tok, u2b);
        bpe_token_to_id_[tok] = id;

        skipWs();
        if (p < end && *p == ',') {
            ++p;
            continue;
        }
        if (p < end && *p == '}') break;
    }

    // Register special tokens relevant to Qwen3-ASR
    special_id_to_text_.clear();
    special_id_to_text_[kEndOfText] = "";
    special_id_to_text_[kImStart] = "";
    special_id_to_text_[kImEnd] = "";
    special_id_to_text_[kAudioStart] = "";
    special_id_to_text_[kAudioEnd] = "";
    special_id_to_text_[kAudioPad] = "";
    special_id_to_text_[kAsrText] = "<asr_text>";

    return true;
}

std::string QwenTokenizer::decode(const std::vector<int>& token_ids) const {
    std::string out;
    for (int id : token_ids) {
        auto sit = special_id_to_text_.find(id);
        if (sit != special_id_to_text_.end()) {
            out += sit->second;
            continue;
        }
        if (id >= 0 && id < static_cast<int>(id_to_piece_.size())) {
            out += id_to_piece_[id];
        }
    }
    return out;
}

std::vector<int> QwenTokenizer::encodeLanguagePrefix(const std::string& language) const {
    std::string norm = normalizeLang(language);
    if (norm.empty()) return {};

    // Convert ASCII "language {Lang}" into GPT-2 BPE string (space -> \xC4\xA0)
    const auto b2u = buildByteToUtf8Bpe();
    auto toBpe = [&](const std::string& raw) {
        std::string res;
        for (unsigned char c : raw) res += b2u[c];
        return res;
    };

    std::vector<int> ids;
    auto it_lang = bpe_token_to_id_.find("language");
    if (it_lang != bpe_token_to_id_.end()) {
        ids.push_back(it_lang->second);
    }

    std::string target = toBpe(" " + norm);
    auto it_full = bpe_token_to_id_.find(target);
    if (it_full != bpe_token_to_id_.end()) {
        ids.push_back(it_full->second);
    } else {
        // Greedy longest-match fallback for multi-token language names
        size_t pos = 0;
        while (pos < target.size()) {
            size_t best_len = 0;
            int best_id = -1;
            for (size_t len = target.size() - pos; len >= 1; --len) {
                auto it = bpe_token_to_id_.find(target.substr(pos, len));
                if (it != bpe_token_to_id_.end()) {
                    best_len = len;
                    best_id = it->second;
                    break;
                }
            }
            if (best_id >= 0) {
                ids.push_back(best_id);
                pos += best_len;
            } else {
                ++pos;
            }
        }
    }
    ids.push_back(kAsrText);
    return ids;
}

std::pair<std::string, std::string> QwenTokenizer::parseAsrOutput(
    const std::string& raw, const std::string& forced_language) {
    std::string s = trim(raw);
    if (s.empty()) return {"", ""};

    if (!forced_language.empty()) {
        return {normalizeLang(forced_language), s};
    }

    const std::string tag = "<asr_text>";
    size_t pos = s.find(tag);
    if (pos == std::string::npos) {
        return {"", s};
    }

    std::string meta = s.substr(0, pos);
    std::string text = trim(s.substr(pos + tag.size()));
    std::string meta_low = toLower(meta);

    if (meta_low.find("language none") != std::string::npos) {
        if (text.empty()) return {"", ""};
        return {"", text};
    }

    std::string lang;
    std::istringstream iss(meta);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        std::string low = toLower(line);
        const std::string prefix = "language ";
        if (low.rfind(prefix, 0) == 0) {
            lang = normalizeLang(line.substr(prefix.size()));
            break;
        }
    }

    return {lang, text};
}

}  // namespace qwen_asr
