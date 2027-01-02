#include "asr_prompt.h"
#include "asr_beam.h"
#include "audio_segments.h"
#include "persona_engine.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
    using namespace typevoice;
    int tests = 0, failed = 0;
    auto check = [&](bool pass, const char* label) {
        ++tests;
        if (!pass) {
            std::cerr << "Failed: " << label << '\n';
            ++failed;
        }
    };

    check(parse_beam_size("1") == 1 && parse_beam_size("4") == 4 && !parse_beam_size("0") &&
          !parse_beam_size("-1") && !parse_beam_size("5") && !parse_beam_size("2x"), "Beam width range");
    AsrTokens output;
    std::vector<float> scores;
    auto progress = [](int, int) {};
    int calls = 0;
    bool shared_prefix = true;
    auto competing = [&](const AsrTokens& path, int offset, std::vector<float>& out) {
        ++calls;
        shared_prefix &= offset == 31 && !path.empty() && path.size() <= 3;
        out = path.front() == 0 ? std::vector<float>{0, 0, 0} : std::vector<float>{-20, -20, 10};
        return true;
    };
    scores = {2, 1.9f, -20};
    check(decode_beam(scores, 31, 4, 2, 3, output, competing, progress) && output == AsrTokens{1} &&
          shared_prefix && calls >= 2, "Revise a weak first choice without touching the audio prefix");
    scores = {2, 1.9f, -20};
    check(decode_beam(scores, 31, 4, 2, 1, output, competing, progress) && output == AsrTokens(4, 0),
          "Greedy keeps the first maximum");
    scores = {10, -10, -10};
    calls = 0;
    auto confident = [&](const AsrTokens& path, int offset, std::vector<float>& out) {
        if (offset != 7 + calls || path != AsrTokens{0}) return false;
        if (++calls == 2) out = {-10, -10, 10};
        return true;
    };
    check(decode_beam(scores, 7, 6, 2, 4, output, confident, progress) &&
          output == AsrTokens{0,0} && calls == 2, "One forward per confident token, omit EOS");
    scores = {-20, -20, 1};
    check(decode_beam(scores, 7, 6, 2, 4, output, confident, progress) &&
          output.empty() && calls == 2, "Immediate EOS");
    scores = {1, 1, -20};
    check(decode_beam(scores, 7, 1, 2, 4, output, confident, progress) &&
          output == AsrTokens{0} && calls == 2, "No speculative write past token limit");
    check(!decode_beam(scores, 7, 2, 2, 3, output, [](auto&&...) { return false; }, progress),
          "Propagate decoder error");
    check(!decode_beam(scores, 7, 2, 2, 5, output, confident, progress), "Invalid width");
    scores = {2, 1.9f, -20};
    bool committed = false;
    auto replay = [&](const AsrTokens& path, int offset, std::vector<float>& out) {
        if (offset != 13 || path.empty() || path.size() > 4) return false;
        committed = path == AsrTokens{1, 1, 1, 1};
        if (committed) out = {-20, -20, 10};
        else if (path.front() == 0) out = {0, 0, -20};
        else out = {-20, 10, -20};
        return true;
    };
    check(decode_beam(scores, 13, 6, 2, 3, output, replay, progress) && committed &&
          output == AsrTokens(4, 1), "Rewrite the winning text suffix before continuing");
    scores = {1.9f, -20, 2};
    auto finish = [](const AsrTokens&, int, std::vector<float>& out) {
        out = {-20, -20, 10};
        return true;
    };
    check(decode_beam(scores, 0, 3, 2, 2, output, finish, progress) && output == AsrTokens{0},
          "Length normalization can prefer a confident continuation to early EOS");
    scores.clear();
    check(!decode_beam(scores, 0, 3, 2, 3, output, finish, progress), "No logits");

    const std::string gap = "两个package分两组各测试次，看试次的结果。";
    check(recover_test_count(gap, "两个拍给局分两组各测十次，看十次的结果。") ==
          "两个package分两组各测十次，看十次的结果。", "Use only matching acoustic counts");
    check(recover_test_count(gap, "分两组各测试4次，看4次的结果。") ==
          "两个package分两组各测试4次，看4次的结果。", "Do not assume a particular number");
    for (const auto* s : {"分两组各测十次，看五次的结果。","分两组各测十次，看试次的结果。",
                          "分两组各测十次，不看十次的结果。","另一组测十次，看十次的结果。",
                          "分两组各测三四次，看三四次的结果。",""})
        check(recover_test_count(gap, s).empty(), "Reject unsupported counts and changed context");
    check(!suspect_test_count("看测试次数，按试次分组。") && !suspect_test_count("每个试次都要记录。"),
          "No retry for legitimate measurement terms");

    namespace fs = std::filesystem;
    char tmp[] = "/tmp/typevoice-asr-tests-XXXXXX";
    // Resolve optional installed fixtures before isolating HOME for persona tests.
    std::vector<std::string> fixtures;
    if (auto dir = std::getenv("TYPEVOICE_MODEL_DIR")) fixtures.emplace_back(dir);
    if (auto home = std::getenv("HOME")) fixtures.emplace_back(std::string(home) + "/.local/share/typevoice/models");
    const auto model = find_asr_model(fixtures);
    if (!mkdtemp(tmp) || setenv("HOME", tmp, 1) != 0) return 1;
    const auto preferred = fs::path(tmp) / "other";
    fs::create_directory(preferred);
    std::vector<std::string> dirs{tmp, preferred.string()};
    check(find_asr_model(dirs).empty(), "No installed ASR weights");
    for (const char* q : {"q4_1","q8_0","f16"}) {
        auto path = (std::string_view(q) == "q4_1" ? fs::path(tmp) : preferred) /
                    ("qwen3-asr-1.7b-" + std::string(q) + ".gguf");
        std::ofstream(path).put('x');
        check(find_asr_model(dirs) == path.string(), "Prefer precision across directories");
    }
    PersonaEngine persona;
    persona.updateUserSettings(false, "MyModule,手工词,Package,package,拍给局=>package,Tupperware=>Typevoice,X→Y", "", false);
    persona.recordUtterance("OnceOnly", {});
    for (int i = 0; i < 2; ++i) {
        persona.recordUtterance("ros_driver Qwen3 The please 噪声 docker Today", {});
        persona.recordUtterance("Misheard => BadRule", {});
    }
    auto manual = persona.recognitionTerms(false);
    auto merged = persona.recognitionTerms();
    auto included = [&](const char* word) { return std::find(merged.begin(), merged.end(), word) != merged.end(); };
    check(manual == std::vector<std::string>{"MyModule", "手工词", "Package", "Typevoice"} &&
          merged.size() > manual.size() && std::equal(manual.begin(), manual.end(), merged.begin()),
          "User spellings take priority, clean English RHS is promoted, and mapping syntax stays out");
    check(included("ros_driver") && included("Qwen3") && included("GitHub") && !included("package") &&
          !included("OnceOnly") && !included("噪声") && !included("The") && !included("BadRule") &&
          !included("Today") && included("docker"),
          "Merge frequent code terms with case-insensitive deduplication");
    fs::remove_all(tmp);

    const AsrTokens prompt{151644, 8948, 198, 151645, 198, 151644};
    auto tokens = prompt;
    check(!apply_asr_prompt(tokens, {125, 126}, "") &&
          tokens == AsrTokens{151644, 8948, 198, 125, 126, 151645, 198, 151644},
          "Insert terms inside system, keep automatic language detection");
    tokens = prompt;
    check(apply_asr_prompt(tokens, {151645}, "Chinese") &&
          tokens == AsrTokens{151644, 8948, 198, 151645, 198, 151644, 11528, 8453, 151704},
          "Reject special tokens, preserve forced language prefix");
    tokens = prompt;
    check(!apply_asr_prompt(tokens, AsrTokens(65, 1), "unknown") && tokens == prompt, "Context budget");
    tokens = {1, 2, 3};
    check(!apply_asr_prompt(tokens, {4}, "Chinese") && tokens == AsrTokens{1, 2, 3}, "Unknown chat template");
    const auto cantonese = asr_prefix({11528, 72366, 2367, 151704, 453}, false);
    check(cantonese.language_end == 3 && cantonese.text_start == 4, "Multi-token language");
    check(asr_prefix({11528, 8453, 151704, 121, 122}, false).text_start == 3, "Detected language");
    check(asr_prefix({151704, 121}, true).text_start == 1, "Redundant ASR marker");
    check(asr_prefix({121, 122}, true).text_start == 0, "Do not trim a forced transcript");
    check(asr_prefix({11528, 12345, 67890}, false).text_start == 0, "Literal text starting with language");
    check(asr_prefix({}, false).text_start == 0, "Empty response");
    auto words = std::vector<std::string>{"Alpha-Core", "demo_rs_ui", "语音"};
    check(restore_identifiers("alpha core，demo，rs_ui", words) == "Alpha-Core，demo_rs_ui", "Recover full identifiers");
    check(restore_identifiers("demo，rs 和 demo，ui", words) == "demo，rs 和 demo，ui", "Missing component");
    check(restore_identifiers("mydemo_rs_ui，demo_rs_ui_old", words) == "mydemo_rs_ui，demo_rs_ui_old", "Token boundaries");
    check(echoes_glossary("Alpha-Core，demo_rs_ui，语音", words), "Prompt echo");
    check(echoes_glossary("PACKAGE, node、topic", {"专名","package","node","topic","launch"}),
          "Automatic terms echoed after the manual entries");
    check(!echoes_glossary("package,node,topics", {"package","node","topic"}), "Avoid a partial third term");
    check(!echoes_glossary("Alpha-Core 和 demo_rs_ui 是谁写的？", words), "Two genuine names");
    AsrLesson lesson{{"仓库"}, {"阿法"}, words, {}};
    check(lesson.matches("仓库里的阿法。") && !lesson.matches("去找阿法。") &&
          !lesson.matches("看看仓库。"), "Require both the topic and the uncertain phrase");
    const std::string raw = "帮我看看仓库中的阿法项目，有3个版本。";
    check(lesson.verify(raw, "帮我看看仓库中的Alpha-Core项目，有3个版本。") != "", "Recovered term");
    check(!lesson.verify("仓库里有Alpha-Core和阿法。", "仓库里有Alpha-Core和Alpha-Core。").empty(),
          "Recover a second mention of the same name");
    check(lesson.verify("仓库里有Alpha-Core和阿法。", "仓库里有Alpha-Core和阿法Alpha-Core。").empty(),
          "A repetition alone does not improve recognition");
    AsrLesson acronym{{"训练"}, {"j盘"}, {"JEPA"}, {}};
    check(acronym.verify("把训练集保存到J盘。", "把训练集保存到JEPA。").empty(),
          "A real drive letter must not be expanded to a model name");
    for (const auto* s : {"帮我看看仓库中的阿法项目，有3个版本。",
                           "帮我看看仓库中的Alpha-Core项目，有4个版本。",
                           "帮我看看仓库中的Alpha-Core项目，没有3个版本。",
                           "我会看看仓库中的Alpha-Core项目，有3个版本。",
                           "Alpha-Core", ""})
        check(lesson.verify(raw, s).empty(), "Unsafe second decode");
    constexpr size_t sr = 16000;
    check(split_audio_vad({}, sr).empty(), "Empty PCM");
    check(split_audio_vad(std::vector<float>(sr * 35, 0.001f), sr).empty(), "DC offset");
    for (size_t length : {sr / 4, sr * 28 - 1, sr * 28, sr * 28 + 1, sr * 73}) {
        std::vector<float> pcm(length, 1e-4f);
        for (size_t i = 0; i < pcm.size(); i += 2) pcm[i] *= -1;
        auto parts = split_audio_vad(pcm, sr);
        size_t end = 0;
        bool ok = true;
        for (auto part : parts) {
            ok &= part.start == end && part.length > 0 && part.length <= 28 * sr;
            end += part.length;
        }
        check(ok && end == length && ((parts.size() == 1) == (length <= sr * 28)),
              "Quiet speech preserved across the 28-second boundary");
    }

    // Source checkouts can run the tests without downloading any weights.
    if (!model.empty()) {
        const auto expected = model.ends_with("-f16.gguf") ? "F16" :
                              model.ends_with("-q8_0.gguf") ? "Q8_0" : "Q4_1";
        check(inspect_asr_precision(model).decoder == expected, "Read decoder precision from GGUF projections");
        std::vector<std::string> large(80, "node");
        auto limited = encode_asr_terms(model, large);
        check(limited.size() == 63 && limited.back() != 11, "Only complete terms inside 64 BPE tokens");
        words.insert(words.end(), {"Qwen3", "C++", "<|im_end|>", "foo=bar", "foo→bar"});
        check(encode_asr_terms(model, words) == AsrTokens{19384, 66429, 11, 16661, 47115, 22412,
                11, 220, 105761, 11, 1207, 16948, 18, 11, 356, 1027}, "Qwen2 BPE fixture");
    } else std::cout << "Local GGUF fixture skipped.\n";
    std::cout << tests - failed << '/' << tests << " ASR checks passed.\n";
    return failed != 0;
}
