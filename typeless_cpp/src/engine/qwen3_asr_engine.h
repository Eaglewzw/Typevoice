#pragma once

#include "mel_spectrogram.h"
#include "tokenizer.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace qwen_asr {

struct EngineResult {
    bool ok = false;
    std::string text;
    std::string language;
    double audio_sec = 0.0;
    double elapsed_ms = 0.0;
    std::string error;
};

class Qwen3AsrEngine {
public:
    Qwen3AsrEngine();
    ~Qwen3AsrEngine();

    Qwen3AsrEngine(const Qwen3AsrEngine&) = delete;
    Qwen3AsrEngine& operator=(const Qwen3AsrEngine&) = delete;

    // Load Qwen3-ASR-1.7B weights directly from safetensors into GPU VRAM (BF16)
    bool load(const std::string& model_dir, std::string& err, int max_new_tokens = 256);

    bool isLoaded() const { return loaded_; }

    // Pure C++ / CUDA transcription from raw 16-bit mono PCM
    EngineResult transcribe(const std::vector<int16_t>& pcm, int sample_rate,
                            const std::string& language = "");

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    WhisperMelExtractor mel_;
    QwenTokenizer tokenizer_;
    mutable std::mutex mutex_;
    bool loaded_ = false;
    int max_new_tokens_ = 256;
};

}  // namespace qwen_asr
