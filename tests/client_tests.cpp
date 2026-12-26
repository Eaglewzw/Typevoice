#include "typevoice_core.h"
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
    e.text = "录音测试\n第二行";
    e.raw_text = "录音\\测试\"原文\"";
    e.polish_status = "applied";
    assert(append_history_file(e));
    auto edited = load_history_file();
    const auto root = training_directory(), clip = root / "audio" / file.filename();
    const auto manifest = root / "manifest.jsonl";
    const auto sft = root / "polish_sft.jsonl";
    auto read = [](const std::filesystem::path& path) {
        std::ifstream in(path);
        assert(in);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    using nlohmann::json;
    auto verify = [&](json answer) {
        const json expected = {{"audio","audio/" + file.filename().string()}, {"raw_text",e.raw_text},
                               {"polished_text",e.text}, {"corrected_text",answer}};
        assert(json::parse(read(manifest)) == expected);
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
    assert((std::filesystem::status(root).permissions() & std::filesystem::perms::all) ==
           std::filesystem::perms::owner_all);
    assert(write_training_data(edited));
    verify(nullptr);
    auto ignored = e;
    ignored.id = unique_entry_id();
    assert(save_recording(ignored.id, sample));
    for (auto status : {"skipped", "failed", "memory", "partial", "protected"}) {
        ignored.polish_status = status;
        assert(write_training_data({e, ignored}));
        verify(nullptr);
    }
    assert(!std::filesystem::exists(root / "audio" / (ignored.id + ".wav")));
    assert(remove_recording(ignored.id));
    assert(save_correction({id, e.raw_text, e.text, e.text, "Chinese", true}));
    assert(write_training_data(edited));
    verify(nullptr);
    edited.back().text = "纠正后的内容\n含有\"引号\"和\\斜线";
    assert(save_correction({id, e.raw_text, e.text, edited.back().text, "Chinese", false}));
    assert(save_history_file(edited));
    assert(write_training_data(load_history_file()));
    verify(edited.back().text);
    edited.back().text = "最新定稿";
    assert(save_correction({id, e.raw_text, e.text, edited.back().text, "Chinese", true}));
    assert(save_history_file(edited));
    assert(write_training_data(load_history_file()));
    verify(edited.back().text);
    auto mismatch = edited.back();
    mismatch.raw_text = "不同的输入";
    assert(write_training_data({mismatch}) && read(manifest).empty() && read(sft).empty());
    assert(write_training_data(edited));
    verify(edited.back().text);
    // A conflicting file must not be overwritten or published in a new index.
    std::filesystem::remove(clip);
    std::filesystem::create_symlink(history, clip);
    assert(!write_training_data(edited) && std::filesystem::is_symlink(clip));
    verify(edited.back().text);
    std::filesystem::remove(clip);
    assert(write_training_data(edited));
    verify(edited.back().text);
    assert(read_wav(file,pcm,error) && pcm == sample);
    assert(remove_recording(id) && remove_recording(id));
    assert(!std::filesystem::exists(clip) && write_training_data(edited) && read(manifest).empty());
    assert(json::parse(read(sft))["messages"][1]["content"] == edited.back().text);
    edited.pop_back();
    assert(write_training_data(edited) && read(sft).empty() && read(manifest).empty());
    assert(!recording_seconds(id) && !std::filesystem::exists(file));
    std::filesystem::create_symlink(history, file);
    assert(!save_recording(id,sample) && !recording_seconds(id));
    assert(remove_recording(id) && std::filesystem::exists(history));
    std::cout << "History, preferences and WAV checks passed.\n";
}
