#include "app_controller.h"
#include "engine/qwen3_asr_engine.h"

#include <QApplication>

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool loadWavPcm16(const std::string& path, std::vector<int16_t>& pcm, int& sample_rate) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char header[44] = {};
    f.read(header, 44);
    if (f.gcount() < 44) return false;
    sample_rate = *reinterpret_cast<const uint32_t*>(header + 24);
    uint16_t channels = *reinterpret_cast<const uint16_t*>(header + 22);
    // Find "data" chunk cleanly in case extra chunks exist.
    f.seekg(12, std::ios::beg);
    while (f) {
        char id[4] = {};
        uint32_t sz = 0;
        f.read(id, 4);
        f.read(reinterpret_cast<char*>(&sz), 4);
        if (!f) return false;
        if (std::string(id, 4) == "data") {
            std::vector<int16_t> raw(sz / sizeof(int16_t));
            f.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(sz));
            if (channels <= 1) {
                pcm = std::move(raw);
            } else {
                size_t frames = raw.size() / channels;
                pcm.resize(frames);
                for (size_t i = 0; i < frames; ++i) {
                    int32_t acc = 0;
                    for (uint16_t c = 0; c < channels; ++c) acc += raw[i * channels + c];
                    pcm[i] = static_cast<int16_t>(acc / channels);
                }
            }
            return true;
        }
        f.seekg(sz, std::ios::cur);
    }
    return false;
}

void printUsage(const char* argv0) {
    std::cout << "Usage: " << argv0 << " [options]\n"
              << "  --model DIR           Local Qwen3-ASR-1.7B directory (default: /home/verser/Python/Qwen3-ASR/Qwen3-ASR-1.7B)\n"
              << "  --device NAME         PulseAudio source or ALSA device\n"
              << "  --language LANG       Force language (Chinese / English / Japanese; default: auto)\n"
              << "  --max-new-tokens N    Max generated tokens (default: 256)\n"
              << "  --hotkey KEY          right_alt | f9 | f8 | right_ctrl (default: right_alt)\n"
              << "  --toggle              Tap hotkey to start/stop instead of hold-to-talk\n"
              << "  --no-paste            Copy to clipboard only, do not auto-paste\n"
              << "  --test-wav FILE       Run pure C++/CUDA inference on a 16-bit WAV file and exit\n";
}

}  // namespace

int main(int argc, char** argv) {
    typeless::AppOptions opts;
    std::string test_wav;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if ((arg == "--model" || arg == "-m") && i + 1 < argc) {
            opts.model_dir = argv[++i];
        } else if ((arg == "--device" || arg == "-d") && i + 1 < argc) {
            opts.audio_device = argv[++i];
        } else if ((arg == "--language" || arg == "-l") && i + 1 < argc) {
            opts.language = argv[++i];
        } else if (arg == "--max-new-tokens" && i + 1 < argc) {
            opts.max_new_tokens = std::stoi(argv[++i]);
        } else if (arg == "--hotkey" && i + 1 < argc) {
            const std::string k = argv[++i];
            if (k == "right_alt") opts.hotkey = typeless::HotkeyChoice::RightAlt;
            else if (k == "f9") opts.hotkey = typeless::HotkeyChoice::F9;
            else if (k == "f8") opts.hotkey = typeless::HotkeyChoice::F8;
            else if (k == "right_ctrl") opts.hotkey = typeless::HotkeyChoice::RightCtrl;
        } else if (arg == "--toggle") {
            opts.toggle_mode = true;
        } else if (arg == "--no-paste") {
            opts.auto_paste = false;
        } else if (arg == "--test-wav" && i + 1 < argc) {
            test_wav = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        }
    }

    if (!test_wav.empty()) {
        std::vector<int16_t> pcm;
        int sr = 16000;
        if (!loadWavPcm16(test_wav, pcm, sr)) {
            std::cerr << "Failed to load WAV: " << test_wav << std::endl;
            return 1;
        }

        qwen_asr::Qwen3AsrEngine engine;
        std::string err;
        const auto t_load0 = std::chrono::steady_clock::now();
        if (!engine.load(opts.model_dir, err, opts.max_new_tokens)) {
            std::cerr << "Failed to load Qwen3-ASR engine: " << err << std::endl;
            return 1;
        }
        const double load_ms = std::chrono::duration<double, std::milli>(
                                   std::chrono::steady_clock::now() - t_load0)
                                   .count();
        std::cout << "[QwenTypeless C++/CUDA] Model loaded in " << load_ms << " ms\n";

        const auto res = engine.transcribe(pcm, sr, opts.language);
        if (!res.ok) {
            std::cerr << "ASR failed: " << res.error << std::endl;
            return 1;
        }
        std::cout << "[" << res.language << " | " << res.audio_sec << "s -> "
                  << res.elapsed_ms << "ms] " << res.text << std::endl;
        return 0;
    }

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("QwenTypeless"));
    app.setQuitOnLastWindowClosed(false);

    typeless::AppController controller(opts);
    controller.start();
    return app.exec();
}
