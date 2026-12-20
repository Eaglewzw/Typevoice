#pragma once

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace qwen_asr {

class QwenTokenizer {
public:
    bool load(const std::string& model_dir, std::string& err);

    // Decode generated token IDs to UTF-8 text (keeping <asr_text> so parser can split it)
    std::string decode(const std::vector<int>& token_ids) const;

    // Encode forced language prefix "language {Lang}<asr_text>"
    std::vector<int> encodeLanguagePrefix(const std::string& language) const;

    // Parse raw Qwen3-ASR output "language Chinese<asr_text>..." -> (language, text)
    static std::pair<std::string, std::string> parseAsrOutput(
        const std::string& raw, const std::string& forced_language = "");

    static constexpr int kImStart = 151644;
    static constexpr int kImEnd = 151645;
    static constexpr int kEndOfText = 151643;
    static constexpr int kAudioStart = 151669;
    static constexpr int kAudioEnd = 151670;
    static constexpr int kAudioPad = 151676;
    static constexpr int kAsrText = 151704;

private:
    std::vector<std::string> id_to_piece_;
    std::unordered_map<std::string, int> bpe_token_to_id_;
    std::unordered_map<int, std::string> special_id_to_text_;
};

}  // namespace qwen_asr
