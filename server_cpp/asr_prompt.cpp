#include "asr_prompt.h"
#include "gguf.h"
#include "semantic_guard.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <filesystem>
#include <limits>
#include <memory>
#include <unordered_map>

namespace typevoice {
namespace {
// Qwen3-ASR uses the Qwen2 text vocabulary. In some conversions the
// additional tokens have [PAD...] names, so use the model's protocol IDs.
constexpr int language_id = 11528;
constexpr int asr_text_id = 151704;
constexpr int first_special = 151643;
constexpr size_t max_context = 64;
using Index = std::unordered_map<std::string_view, int32_t>;

Index index_array(gguf_context* gguf, const char* name, size_t limit) {
    Index index;
    const auto key = gguf_find_key(gguf, name);
    if (key < 0 || gguf_get_kv_type(gguf, key) != GGUF_TYPE_ARRAY ||
        gguf_get_arr_type(gguf, key) != GGUF_TYPE_STRING) return index;
    const auto n = std::min(limit, gguf_get_arr_n(gguf, key));
    index.reserve(n);
    for (size_t i = 0; i < n; ++i) index.emplace(gguf_get_arr_str(gguf, key, i), i);
    return index;
}

// GPT-2 byte-to-Unicode mapping used by the GGUF vocabulary and merge keys.
std::array<std::string, 256> byte_symbols() {
    std::array<std::string, 256> symbols;
    int extra = 256;
    for (int b = 0; b < 256; ++b) {
        const int cp = (b >= 33 && b <= 126) || (b >= 161 && b <= 172) || b >= 174 ? b : extra++;
        if (cp < 128) symbols[b] += char(cp);
        else {
            symbols[b] += char(0xc0 | (cp >> 6));
            symbols[b] += char(0x80 | (cp & 63));
        }
    }
    return symbols;
}

bool encode_piece(std::string_view piece, const Index& vocab, const Index& merges, AsrTokens& out) {
    static const auto bytes = byte_symbols();
    std::vector<std::string> parts;
    for (unsigned char b : piece) parts.push_back(bytes[b]);
    while (parts.size() > 1) {
        int best = std::numeric_limits<int>::max();
        size_t at = 0;
        for (size_t i = 1; i < parts.size(); ++i) {
            auto it = merges.find(parts[i - 1] + " " + parts[i]);
            if (it != merges.end() && it->second < best) {
                at = i;
                best = it->second;
            }
        }
        if (!at) break;
        parts[at - 1] += parts[at];
        parts.erase(parts.begin() + at);
    }
    for (const auto& p : parts) {
        auto it = vocab.find(p);
        if (it == vocab.end()) return false;
        out.push_back(it->second);
    }
    return true;
}

// Only accept short dictionary entries. Split digits individually and attach
// a single preceding space or separator to a word as in Qwen2 pre-tokenization.
bool encode_term(std::string_view s, const Index& vocab, const Index& merges, AsrTokens& tokens) {
    auto letter = [](unsigned char c) { return c >= 128 || std::isalpha(c); };
    auto digit = [](unsigned char c) { return std::isdigit(c); };
    auto symbol = [&](char c) { return c != ' ' && !letter(c) && !digit(c); };
    while (!s.empty()) {
        size_t n = 1;
        if (letter(s[0]) || (!digit(s[0]) && s.size() > 1 && letter(s[1]))) {
            while (n < s.size() && letter(s[n])) ++n;
        } else if (!digit(s[0])) {
            while (n < s.size() && symbol(s[n])) ++n;
        }
        if (!encode_piece(s.substr(0, n), vocab, merges, tokens)) return false;
        s.remove_prefix(n);
    }
    return true;
}
AsrTokens encode(const Index& vocab, const Index& merges, const std::vector<std::string>& terms) {
    AsrTokens ids;
    for (const auto& term : terms) {
        if (term.empty() || term.size() > 48 || term.find_first_of("<>|=\n\r\t") != term.npos ||
            term.find("→") != term.npos) continue;
        AsrTokens next;
        if (!ids.empty() && !encode_piece(",", vocab, merges, next)) return {};
        if (!encode_term(ids.empty() ? term : " " + term, vocab, merges, next)) continue;
        if (ids.size() + next.size() > max_context) break;
        ids.insert(ids.end(), next.begin(), next.end());
    }
    return ids;
}

std::string fold(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

bool contains_any(const std::string& s, const std::vector<std::string>& words) {
    return std::any_of(words.begin(), words.end(), [&](const auto& w) { return s.find(w) != s.npos; });
}

std::vector<std::string> split(std::string_view s, char separator) {
    std::vector<std::string> result;
    while (!s.empty() && result.size() < 24) {
        auto end = s.find(separator);
        auto term = s.substr(0, end);
        while (term.starts_with(' ')) term.remove_prefix(1);
        while (term.ends_with(' ') || term.ends_with('\r')) term.remove_suffix(1);
        if (term.empty() || term.size() > 512) return {};
        result.emplace_back(term);
        if (end == s.npos) break;
        s.remove_prefix(end + 1);
    }
    return result;
}

// The GGUF owns the strings in these temporary indexes. Don't retain the
// 300k-entry tokenizer when inference only needs a few dozen integers.
struct Vocabulary {
    std::unique_ptr<gguf_context, decltype(&gguf_free)> data;
    Index vocab, merges;
    explicit Vocabulary(const std::string& path)
        : data(gguf_init_from_file(path.c_str(), {true, nullptr}), gguf_free) {
        if (!data) return;
        vocab = index_array(data.get(), "tokenizer.ggml.tokens", first_special);
        merges = index_array(data.get(), "tokenizer.ggml.merges", 200000);
    }
    AsrTokens tokens(const std::vector<std::string>& words) const {
        if (vocab.empty() || merges.empty()) return {};
        return encode(vocab, merges, words);
    }
};
} // namespace

std::string find_asr_model(const std::vector<std::string>& directories) {
    for (const char* name : {"qwen3-asr-1.7b-f16.gguf", "qwen3-asr-1.7b-q8_0.gguf",
                             "qwen3-asr-1.7b-q4_1.gguf", "qwen3-asr-0.6b-q8_0.gguf"}) {
        for (const auto& dir : directories) {
            std::error_code ec;
            const auto path = std::filesystem::path(dir) / name;
            if (!dir.empty() && std::filesystem::is_regular_file(path, ec)) return path.string();
        }
    }
    return {};
}

AsrPrecision inspect_asr_precision(const std::string& model_path) {
    std::unique_ptr<gguf_context, decltype(&gguf_free)> ctx(
        gguf_init_from_file(model_path.c_str(), {true, nullptr}), gguf_free);
    AsrPrecision result;
    if (!ctx) return result;
    // Normalization vectors and the tied output embedding can be higher
    // precision than the decoder projections in the very same GGUF.
    std::array<int, GGML_TYPE_COUNT> projections{};
    auto label = [](ggml_type t) {
        std::string type = ggml_type_name(t);
        for (auto& c : type) c = std::toupper(static_cast<unsigned char>(c));
        return type;
    };
    for (int64_t i = 0; i < gguf_get_n_tensors(ctx.get()); ++i) {
        std::string_view name = gguf_get_tensor_name(ctx.get(), i);
        bool projection = name.starts_with("blk.") && name.ends_with(".weight") &&
                          name.find("norm") == name.npos;
        if (!projection && name != "token_embd.weight") continue;
        auto type = gguf_get_tensor_type(ctx.get(), i);
        if (projection) ++projections[type];
        else result.embedding = label(type);
    }
    // Some Q4_1 files deliberately retain attn_output at F16.
    auto most = std::max_element(projections.begin(), projections.end());
    if (*most) result.decoder = label(static_cast<ggml_type>(most - projections.begin()));
    return result;
}

AsrTokens encode_asr_terms(const std::string& model_path, const std::vector<std::string>& terms) {
    return terms.empty() ? AsrTokens{} : Vocabulary(model_path).tokens(terms);
}

std::vector<AsrLesson> load_asr_lessons(const std::string& model_path, const std::string& path) {
    // Local, optional three-column data only. Never read history, training
    // labels, complete sentences or correction answers into the ASR prompt.
    std::ifstream file(path);
    if (!file) return {};
    Vocabulary vocabulary(model_path);
    std::vector<AsrLesson> lessons;
    std::string line;
    while (lessons.size() < 32 && std::getline(file, line)) {
        if (line.empty() || line.starts_with('#') || line.size() > 1024) continue;
        auto fields = split(line, '\t');
        if (fields.size() != 3) continue;
        AsrLesson row{split(fold(fields[0]), ','), split(fold(fields[1]), ','), split(fields[2], ','), {}};
        if (row.topics.empty() || row.uncertain.empty() || row.spellings.empty()) continue;
        row.context = vocabulary.tokens(row.spellings);
        if (!row.context.empty()) lessons.push_back(std::move(row));
    }
    return lessons;
}

bool AsrLesson::matches(const std::string& text) const {
    auto s = fold(text);
    return contains_any(s, topics) && contains_any(s, uncertain);
}

static size_t occurrences(std::string_view text, std::string_view term) {
    size_t count = 0;
    while (!term.empty()) {
        auto pos = text.find(term);
        if (pos == text.npos) break;
        text.remove_prefix(pos + term.size());
        ++count;
    }
    return count;
}

// Limit a second acoustic pass to a missing count followed by a nearby
// ambiguous repetition. "测试次数" and ordinary uses of "试次" are valid.
bool suspect_test_count(std::string_view text) {
    using namespace semantic_detail;
    constexpr View gap = "测试次";
    auto pos = text.find(gap);
    if (pos == View::npos || !pos) return false;
    auto tail = text.substr(pos + gap.size());
    return !prefix(tail, {"，", ",", "。", " ", "；"}).empty() &&
           has(tail.substr(0, 36), {"试次", "失次"}) && !has(tail, {gap});
}

std::string recover_test_count(std::string_view original, std::string_view retry) {
    using namespace semantic_detail;
    if (!suspect_test_count(original)) return {};
    const auto pos = original.find("测试次");
    // Match up to four preceding characters and the entire remaining
    // transcript. Never copy unrelated changes from the unprompted pass.
    auto start = pos;
    for (int i = 0; start && i < 4; ++i) {
        do { --start; } while (start && (original[start] & 0xc0) == 0x80);
    }
    auto anchor = original.substr(start, pos - start);
    auto at = retry.rfind(anchor);
    if (at == View::npos) return {};
    auto tail = retry.substr(at + anchor.size());
    auto verb = prefix(tail, {"测试", "测"});
    if (verb.empty()) return {};
    tail.remove_prefix(verb.size());
    auto digits = tail;
    auto count = number(tail);
    digits = digits.substr(0, digits.size() - tail.size());
    if (count.empty() || count.size() > 3 || count.front() == '0' ||
        ambiguous_number(digits) || !tail.starts_with("次")) return {};
    auto rest = original.substr(pos + View("测试次").size());
    auto second = std::min(rest.find("试次"), rest.find("失次"));
    if (second == View::npos) return {};
    std::string expected = "次" + std::string(rest);
    expected.replace(View("次").size() + second, View("试").size(), digits);
    if (tail != expected) return {};
    return std::string(original.substr(0, pos)) + std::string(verb) + std::string(digits) + expected;
}

bool echoes_glossary(std::string_view text, const std::vector<std::string>& terms) {
    // A very short clip can cause the model to recite the context itself.
    // Retry unprompted rather than filtering individual words from a result.
    const auto normalized = fold(std::string(text));
    // A recitation can also skip manual entries and start at the first
    // automatic term. Require three consecutive entries at the opening.
    for (size_t start = 0; start + 3 <= terms.size(); ++start) {
        std::string_view rest(normalized);
        for (size_t i = start; i < start + 3; ++i) {
            while (!rest.empty()) {
                auto sep = semantic_detail::prefix(rest, {" ",",","，","、","。",".","\n"});
                if (sep.empty()) break;
                rest.remove_prefix(sep.size());
            }
            const auto& term = terms[i];
            if (term.empty() || !rest.starts_with(fold(term))) break;
            rest.remove_prefix(term.size());
            if (i == start + 2 && (rest.empty() || !std::isalnum(static_cast<unsigned char>(rest.front()))))
                return true;
        }
    }
    return false;
}

std::string restore_identifiers(std::string text, const std::vector<std::string>& terms) {
    // Restore a known compound name only if *all* its components were heard
    // in order. A lone "sim" or "report" must never turn into a project name.
    auto component = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
    for (const auto& term : terms) {
        if (term.size() < 4 || term.find_first_of("_-") == term.npos) continue;
        auto parts = split(fold(term), term.find('_') == term.npos ? '-' : '_');
        if (parts.size() < 2 || parts.front().size() < 2) continue;
        auto haystack = fold(text);
        size_t pos = 0;
        while ((pos = haystack.find(parts.front(), pos)) != haystack.npos) {
            size_t end = pos + parts.front().size();
            bool match = !pos || !component(haystack[pos - 1]);
            for (size_t i = 1; match && i < parts.size(); ++i) {
                std::string_view tail(haystack);
                tail.remove_prefix(end);
                auto separator = semantic_detail::prefix(tail, {"，",","," ","_","-"});
                if (separator.empty()) { match = false; break; }
                end += separator.size();
                while (end < haystack.size() && haystack[end] == ' ') ++end;
                match = haystack.compare(end, parts[i].size(), parts[i]) == 0;
                if (match) end += parts[i].size();
            }
            if (match && (end == haystack.size() || !component(haystack[end]))) {
                text.replace(pos, end - pos, term);
                haystack = fold(text);
                pos += term.size();
            } else ++pos;
        }
    }
    return text;
}

std::string AsrLesson::verify(const std::string& original, const std::string& candidate) const {
    using namespace semantic_detail;
    if (candidate.empty() || candidate.size() > original.size() * 3 / 2 + 12 ||
        candidate.size() * 3 < original.size() * 2 || language_changed(original, candidate)) return {};
    auto restored = restore_identifiers(candidate, spellings);
    auto before = fold(original), after = fold(restored);
    // Preserve real drive letters when a technical acronym sounds like a drive.
    if (has(before, {"硬盘","盘符","文件夹","路径","拷贝","复制到","保存到","移到","存到","磁盘","盘里","盘上"})) {
        for (size_t i = 0; i < before.size(); ++i) {
            if (before[i] < 'a' || before[i] > 'z') continue;
            auto drive = View(before).substr(i);
            auto suffix = prefix(drive.substr(1), {"盘"," 盘",":/",":\\"});
            if (!suffix.empty() && after.find(drive.substr(0, 1 + suffix.size())) == after.npos) return {};
        }
    }
    bool gained = false;
    const bool corrected = std::any_of(uncertain.begin(), uncertain.end(), [&](const auto& w) {
        return occurrences(after, w) < occurrences(before, w);
    });
    for (const auto& spelling : spellings) {
        auto word = fold(spelling);
        if (word.size() < 2) continue;
        // The first mention may already be correct. Only accept more mentions
        // if the retry also removed a suspect transcription.
        const auto old_count = occurrences(before, word);
        if ((!old_count || corrected) && occurrences(after, word) > old_count) {
            gained = true;
            break;
        }
    }
    if (!gained || !contains_any(after, topics) || echoes_glossary(after, spellings)) return {};
    // A retry is for the term only. Do not let a homophone at the start
    // change who is being asked to perform the action.
    if (before.starts_with("帮我") && after.starts_with("那我"))
        restored.replace(0, View("那我").size(), "帮我");
    for (View lead : {"帮我","你先","我先","我会","请你","你帮","你们","我们"})
        if (before.starts_with(lead) && !restored.starts_with(lead)) return {};
    // Reject losses of a condition, a denial, a quantity, a model ID or a
    // request. A glossary hit by itself is insufficient.
    if (facts(before) != facts(after) || model_ids(before) != model_ids(after) ||
        request_lost(before, after) || reversed_steps(before, after)) return {};
    return restored;
}

bool apply_asr_prompt(AsrTokens& input, const AsrTokens& context, std::string_view language) {
    // <|im_start|>system\n[context]<|im_end|> ... assistant\n[language X<asr_text>]
    if (input.size() < 4 || input[1] != 8948 || input[2] != 198 || input[3] != 151645) return false;
    if (context.size() <= max_context && std::all_of(context.begin(), context.end(),
            [](int id) { return id >= 0 && id < first_special; }))
        input.insert(input.begin() + 3, context.begin(), context.end());
    if (language == "Chinese") input.insert(input.end(), {language_id, 8453, asr_text_id});
    else if (language == "English") input.insert(input.end(), {language_id, 6364, asr_text_id});
    else if (language == "Japanese") input.insert(input.end(), {language_id, 10769, asr_text_id});
    else if (language == "Korean") input.insert(input.end(), {language_id, 16134, asr_text_id});
    else if (language == "Cantonese") input.insert(input.end(), {language_id, 72366, 2367, asr_text_id});
    else return false;
    return true;
}

AsrPrefix asr_prefix(const AsrTokens& output, bool forced) {
    if (output.empty()) return {};
    if (output.front() == asr_text_id) return {0, 1};
    if (forced || output.front() != language_id) return {};
    const auto end = output.begin() + std::min<size_t>(output.size(), 12);
    const auto marker = std::find(output.begin(), end, asr_text_id);
    if (marker == end) return {};
    const auto n = static_cast<size_t>(marker - output.begin());
    return {n, n + 1};
}
} // namespace typevoice
