#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace qwen_asr {

struct MelSpectrogram {
    int n_mels = 128;
    int n_frames = 0;
    // Row-major [n_mels, n_frames]
    std::vector<float> data;
};

class WhisperMelExtractor {
public:
    static constexpr int kSampleRate = 16000;
    static constexpr int kNFft = 400;
    static constexpr int kHopLength = 160;
    static constexpr int kNMels = 128;
    static constexpr int kNFreqs = kNFft / 2 + 1;  // 201

    WhisperMelExtractor();

    // Compute Whisper log-mel spectrogram from int16 PCM (resamples if sample_rate != 16000)
    MelSpectrogram compute(const std::vector<int16_t>& pcm, int sample_rate) const;
    MelSpectrogram compute(const float* samples, size_t n_samples, int sample_rate) const;

private:
    std::vector<float> hann_window_;     // [kNFft]
    std::vector<float> mel_filters_;     // [kNMels, kNFreqs]
    std::vector<float> dft_cos_;         // [kNFreqs, kNFft]
    std::vector<float> dft_sin_;         // [kNFreqs, kNFft]
};

}  // namespace qwen_asr
