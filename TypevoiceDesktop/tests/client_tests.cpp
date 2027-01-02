#include "typevoice_core.h"
#include "polish_comparison.h"
#include "wav.h"
#include "../common/correction_memory.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

using namespace typevoice;

int main() {
    // The test runner supplies a temporary HOME. Never edit a user's history.
    const char* dir = std::getenv("TYPEVOICE_TEST_HOME");
    if (!dir || !std::getenv("HOME") || std::string(dir) != std::getenv("HOME")) return 1;
    assert(training_directory() == std::filesystem::path(dir) / "Documents/Typevoice/训练数据");
    auto history = data_directory() / "history.tsv";
    std::filesystem::create_directories(history.parent_path());
    // A writable checkout must not redirect the installed client's edit log.
    const auto checkout = std::filesystem::path(dir) / "Python/Qwen3-ASR/TypevoiceDesktop";
    std::filesystem::create_directories(checkout);
    unsetenv("TYPEVOICE_CORRECTIONS_DIR");
    const auto log = data_directory() / "corrections/corrections.jsonl";
    assert(append_correction_dataset("识别", "初稿", "定稿", "Chinese") == log.string());
    assert(std::filesystem::is_regular_file(log) && !std::filesystem::exists(checkout / "data"));
    const auto custom = std::filesystem::path(dir) / "custom corrections";
    assert(setenv("TYPEVOICE_CORRECTIONS_DIR", custom.c_str(), 1) == 0);
    assert(append_correction_dataset("识别", "初稿", "定稿", "Chinese") == (custom / "corrections.jsonl").string());
    unsetenv("TYPEVOICE_CORRECTIONS_DIR");
    std::ofstream(history) << "12:02:00\tChinese\t20\t旧记录\n"
                           << "b\t2026-04-04\t12:03:00\tChinese\t30\t旧格式\n"
                           << "c\t2026-04-04\t12:04:00\tChinese\t40\t初稿\t原文\n";
    auto rows = load_history_file();
    assert(rows.size() == 3 && rows[0].text == "旧记录" && rows[1].id == "b");
    assert(rows[2].raw_text == "原文" && rows[2].text == "初稿");
    rows[2].text = "1. **标题**\n2. 内容";
    rows[2].polish_status = "applied";
    assert(save_history_file(rows));
    auto saved = load_history_file();
    assert(saved.size() == 3 && saved[2].text == rows[2].text);
    assert(saved[2].polish_status == "applied" && saved[2].raw_text == "原文");
    assert(saved[2].asr_corrected_text.empty());
    assert(std::filesystem::status(history).permissions() ==
           (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));

    Config cfg;
    assert(cfg.save_audio);
    cfg.save_audio = false;
    cfg.hotkey = "lalt";
    cfg.gpu = false;
    cfg.pinned = true;
    cfg.sound_theme = "测试";
    save_config_file(cfg);
    Config again;
    load_config_file(again);
    assert(!again.save_audio && again.hotkey == "lalt" && !again.gpu && again.pinned && again.sound_theme == cfg.sound_theme);

    std::vector<int16_t> pcm, sample;
    std::string error;
    assert(read_wav({}, sample, error) && !sample.empty());
    assert(read_wav("../assets/samples/asr_zh.wav", pcm, error) && pcm == sample);
    assert(read_wav("../assets/sounds/start.wav", pcm, error) && !pcm.empty());
    assert(read_wav("../assets/sounds/stop.wav", pcm, error) && !pcm.empty());
    assert(!read_wav(history, pcm, error) && pcm.empty() && !error.empty());
    const auto id = unique_entry_id();
    auto file = data_directory() / "recordings" / (id + ".wav");
    assert(!recording_seconds("legacy-1") && !save_recording("../1",sample));
    assert(!save_recording(id,{}) && save_recording(id, sample));
    assert(!save_recording(id, pcm));
    assert(recording_seconds(id) == int((sample.size() + kSampleRate - 1) / kSampleRate));
    assert((std::filesystem::status(file).permissions() & std::filesystem::perms::all) ==
           (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    assert(read_wav(file,pcm,error) && pcm == sample);
    HistoryEntry e;
    e.id = id;
    e.language = "Chinese";
    e.text = "录音测试\n第二行";
    e.raw_text = "录音\\测试\"原文\"";
    e.polish_status = "applied";
    assert(append_history_file(e));
    auto edited = load_history_file();
    const auto root = training_directory(), clip = root / "audio" / file.filename();
    const auto manifest = root / "manifest.jsonl";
    const auto sft = root / "polish_sft.jsonl";
    const auto asr = root / "asr_sft.jsonl";
    auto read = [](const std::filesystem::path& path) {
        std::ifstream in(path);
        assert(in);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    using nlohmann::json;
    auto verify = [&](json answer, json transcript = nullptr) {
        const json expected = {{"audio","audio/" + file.filename().string()}, {"raw_text",e.raw_text},
                               {"asr_corrected_text",transcript},
                               {"polished_text",e.text}, {"corrected_text",answer}};
        assert(json::parse(read(manifest)) == expected);
        if (transcript.is_null()) {
            assert(read(asr).empty());
        } else {
            const json pair = {{"audio",expected["audio"]},
                               {"text","language Chinese<asr_text>" + transcript.get<std::string>()}};
            assert(json::parse(read(asr)) == pair);
        }
        if (answer.is_null()) return assert(read(sft).empty());
        const json messages = {{{"role","user"},{"content",e.raw_text}},
                               {{"role","assistant"},{"content",answer}}};
        assert(json::parse(read(sft)).at("messages") == messages);
    };
    assert(write_training_data(edited));
    verify(nullptr);
    assert(!std::filesystem::exists(data_directory() / "training"));
    assert(std::filesystem::equivalent(file, clip));
    assert((std::filesystem::status(manifest).permissions() & std::filesystem::perms::all) ==
           (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    assert(std::filesystem::status(sft).permissions() == std::filesystem::status(manifest).permissions());
    assert(std::filesystem::status(asr).permissions() == std::filesystem::status(manifest).permissions());
    assert((std::filesystem::status(root).permissions() & std::filesystem::perms::all) ==
           std::filesystem::perms::owner_all);
    assert(write_training_data(edited));
    verify(nullptr);
    // Confirming an accurate transcript is intentional, even with no text change.
    edited.back().asr_corrected_text = e.raw_text;
    assert(save_history_file(edited) && write_training_data(load_history_file()));
    verify(nullptr, e.raw_text);
    const auto reviews = data_directory() / "polish-comparisons";
    std::filesystem::create_directory(reviews);
    std::filesystem::permissions(reviews, std::filesystem::perms::owner_all);
    const auto preview = comparison_path(id);
    assert(comparison_path("../3").empty() && read_polish_comparison(id, e.raw_text).is_null());
    json entry = {{"id",id}, {"transcript",e.raw_text}, {"text","新的预览"}, {"status","protected"}};
    std::ofstream(preview) << entry;
    assert(read_polish_comparison(id, e.raw_text).at("text") == "新的预览");
    assert(read_polish_comparison(id, "").is_null() && read_polish_comparison(id, "另一版").is_null());
    constexpr auto teacher = ComparisonSource::Teacher;
    const auto teachers = data_directory() / "teacher-comparisons";
    std::filesystem::create_directory(teachers);
    std::filesystem::permissions(teachers, std::filesystem::perms::owner_all);
    const auto reference = comparison_path(id, teacher);
    assert(reference != preview && comparison_path("../3", teacher).empty());
    std::ofstream(reference) << entry;
    assert(read_polish_comparison(id, e.raw_text, teacher).is_null());
    auto sample_answer = entry;
    sample_answer["status"] = "teacher";
    sample_answer["model"] = "ChatGPT";
    sample_answer["text"] = "教师稿\n第二行";
    std::ofstream(reference) << sample_answer;
    assert(read_polish_comparison(id, e.raw_text, teacher).at("text") == "教师稿\n第二行");
    assert(read_polish_comparison(id, "逐字稿已更新", teacher).is_null());
    assert(read_polish_comparison(id, "", teacher).is_null());
    assert(read_polish_comparison(id, e.raw_text).at("text") == "新的预览");
    constexpr auto replay = ComparisonSource::Replay;
    const auto replays = data_directory() / "raw-polish-comparisons";
    std::filesystem::create_directory(replays);
    std::filesystem::permissions(replays, std::filesystem::perms::owner_all);
    const auto newest = comparison_path(id, replay);
    assert(!newest.empty() && newest != preview && newest != reference);
    std::ofstream(newest) << entry;
    assert(read_polish_comparison(id, e.raw_text, replay).is_null());
    auto from_raw = entry;
    from_raw["input"] = "raw_text";
    from_raw["text"] = "重新整理。\n保留问题？";
    std::ofstream(newest) << from_raw;
    auto visible = read_polish_comparison(id, e.raw_text, replay);
    assert(visible.at("text") == from_raw["text"] && visible.at("status") == "protected");
    assert(read_polish_comparison(id, "不同的识别原文", replay).is_null());
    assert(read_polish_comparison(id, "", replay).is_null());
    assert(read_polish_comparison(id, e.raw_text, teacher).at("text") == "教师稿\n第二行");
    auto original = read(history);
    const auto previous = root / "original";
    std::filesystem::create_hard_link(manifest, previous);
    assert(write_training_data(load_history_file()) && std::filesystem::equivalent(previous, manifest));
    assert(read(history) == original);
    verify(nullptr, e.raw_text);
    entry["id"] = "0";
    std::ofstream(preview) << entry;
    assert(read_polish_comparison(id, e.raw_text).is_null());
    std::ofstream(preview) << "{";
    assert(read_polish_comparison(id, e.raw_text).is_null());
    assert(remove_polish_comparison(id) && !std::filesystem::exists(preview));
    assert(std::filesystem::exists(reference));
    assert(remove_polish_comparison(id, teacher) && !std::filesystem::exists(reference));
    assert(std::filesystem::exists(newest));
    assert(remove_polish_comparison(id, replay) && !std::filesystem::exists(newest));
    assert(remove_polish_comparison(id, replay) && read(history) == original);
    std::filesystem::create_symlink(history, preview);
    assert(read_polish_comparison(id, e.raw_text).is_null());
    assert(remove_polish_comparison(id) && read(history) == original);
    assert(read_corrections().empty());
    auto unpolished = e;
    unpolished.id = unique_entry_id();
    unpolished.language.clear();
    unpolished.asr_corrected_text = "呃，我我说";
    assert(save_recording(unpolished.id, sample));
    for (auto status : {"skipped", "failed", "memory", "partial", "protected"}) {
        unpolished.polish_status = status;
        assert(write_training_data({unpolished}));
        assert(json::parse(read(manifest)).at("polished_text").is_null());
        assert(json::parse(read(asr)).at("text") == "language None<asr_text>呃，我我说");
        assert(read(sft).empty());
    }
    assert(remove_recording(unpolished.id));
    assert(!std::filesystem::exists(root / "audio" / (unpolished.id + ".wav")));
    edited.back().asr_corrected_text.clear();
    assert(save_correction({id, e.raw_text, e.text, e.text, "Chinese", true}));
    assert(write_training_data(edited));
    verify(nullptr);
    edited.back().text = "纠正后的内容\n含有\"引号\"和\\斜线";
    assert(save_correction({id, e.raw_text, e.text, edited.back().text, "Chinese", false}));
    assert(save_history_file(edited));
    assert(write_training_data(load_history_file()));
    verify(edited.back().text);
    const auto original_sft = read(sft);
    const std::string spoken = "呃，我我说:\"测试\"\n还有\\斜线";
    edited.back().asr_corrected_text = spoken;
    assert(save_history_file(edited));
    edited = load_history_file();
    assert(edited.back().asr_corrected_text == spoken && edited.back().raw_text == e.raw_text);
    assert(edited.back().polish_status == "applied" && write_training_data(edited));
    verify(edited.back().text, spoken);
    assert(read(sft) == original_sft);
    edited.back().text = "最新定稿";
    assert(save_correction({id, e.raw_text, e.text, edited.back().text, "Chinese", true}));
    assert(save_history_file(edited));
    assert(write_training_data(load_history_file()));
    verify(edited.back().text, spoken);
    edited.back().asr_corrected_text = "第二次标注";
    assert(write_training_data({edited.back(),edited.back()}));
    verify(edited.back().text, "第二次标注");
    auto mismatch = edited.back();
    mismatch.raw_text = "不同的输入";
    assert(write_training_data({mismatch}) && read(sft).empty());
    assert(json::parse(read(manifest)).at("polished_text").is_null());
    assert(json::parse(read(asr)).at("text") == "language Chinese<asr_text>第二次标注");
    edited.back().asr_corrected_text.clear();
    assert(save_history_file(edited) && write_training_data(load_history_file()));
    verify(edited.back().text);
    edited.back().asr_corrected_text = spoken;
    assert(write_training_data(edited));
    verify(edited.back().text, spoken);
    // A conflicting file must not be overwritten or published in a new index.
    const auto previous_manifest = read(manifest);
    std::filesystem::remove(asr);
    std::filesystem::create_symlink(history, asr);
    assert(!write_training_data({}) && std::filesystem::is_symlink(asr));
    assert(read(manifest) == previous_manifest && !read(sft).empty());
    std::filesystem::remove(asr);
    assert(write_training_data(edited));
    std::filesystem::remove(clip);
    std::filesystem::create_symlink(history, clip);
    assert(!write_training_data(edited) && std::filesystem::is_symlink(clip));
    verify(edited.back().text, spoken);
    std::filesystem::remove(clip);
    assert(write_training_data(edited));
    verify(edited.back().text, spoken);
    assert(read_wav(file,pcm,error) && pcm == sample);
    assert(remove_recording(id) && remove_recording(id));
    assert(!std::filesystem::exists(clip) && write_training_data(edited) && read(manifest).empty() && read(asr).empty());
    assert(json::parse(read(sft))["messages"][1]["content"] == edited.back().text);
    edited.pop_back();
    assert(write_training_data(edited) && read(sft).empty() && read(asr).empty() && read(manifest).empty());
    assert(!recording_seconds(id) && !std::filesystem::exists(file));
    std::filesystem::create_symlink(history, file);
    assert(!save_recording(id,sample) && !recording_seconds(id));
    assert(remove_recording(id) && std::filesystem::exists(history));
    std::cout << "History, preferences and WAV checks passed.\n";
}
