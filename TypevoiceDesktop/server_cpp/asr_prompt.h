#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace typevoice {

struct AsrPrecision {
    std::string decoder = "unknown";
    std::string embedding = "unknown";
};
AsrPrecision inspect_asr_precision(const std::string& model_path);
std::string find_asr_model(const std::vector<std::string>& directories);

using AsrTokens = std::vector<int32_t>;
// Encode a short list of spellings, never a chat instruction or an answer.
// Only the resulting token IDs are kept between requests.
AsrTokens encode_asr_terms(const std::string& model_path, const std::vector<std::string>& terms);
struct AsrLesson {
    std::vector<std::string> topics;
    std::vector<std::string> uncertain;
    std::vector<std::string> spellings;
    AsrTokens context;
    bool matches(const std::string& text) const;
    // Returns empty if the second decoding didn't recover a spelling or
    // would change facts outside the uncertain passage.
    std::string verify(const std::string& original, const std::string& candidate) const;
};
std::vector<AsrLesson> load_asr_lessons(const std::string& model_path, const std::string& path);
std::string restore_identifiers(std::string text, const std::vector<std::string>& terms);
bool echoes_glossary(std::string_view text, const std::vector<std::string>& terms);
bool suspect_test_count(std::string_view text);
std::string recover_test_count(std::string_view original, std::string_view retry);
bool apply_asr_prompt(AsrTokens& input, const AsrTokens& context, std::string_view language);

struct AsrPrefix {
    size_t language_end = 0;
    size_t text_start = 0;
};
AsrPrefix asr_prefix(const AsrTokens& output, bool forced);

} // namespace typevoice
