#include "typevoice_core.h"
#include "wav.h"
#include "../common/correction_memory.h"
#include <cassert>
#include <fstream>
#include <iostream>

using namespace typevoice;

int main() {
    // The test runner supplies a temporary HOME. Never edit a user's history.
    const char* dir = std::getenv("TYPEVOICE_TEST_HOME");
    if (!dir || !std::getenv("HOME") || std::string(dir) != std::getenv("HOME")) return 1;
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
    cfg.hotkey = "lalt";
    cfg.gpu = false;
    cfg.pinned = true;
    cfg.sound_theme = "测试";
    save_config_file(cfg);
    Config again;
    load_config_file(again);
    assert(again.hotkey == "lalt" && !again.gpu && again.pinned && again.sound_theme == cfg.sound_theme);

    std::vector<int16_t> pcm, sample;
    std::string error;
    assert(read_wav({}, sample, error) && !sample.empty());
    assert(read_wav("../assets/samples/asr_zh.wav", pcm, error) && pcm == sample);
    assert(read_wav("../assets/sounds/start.wav", pcm, error) && !pcm.empty());
    assert(read_wav("../assets/sounds/stop.wav", pcm, error) && !pcm.empty());
    assert(!read_wav(history, pcm, error) && pcm.empty() && !error.empty());
    std::cout << "History, preferences and WAV checks passed.\n";
}
