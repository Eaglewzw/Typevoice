#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace typevoice {
struct AudioChunk {
    size_t start;
    size_t length;
};

// Energy-based VAD silence splitter for long audio (> 28s).
// Splits at natural silence valleys between 15s and 26s (hard cap 28s) and skips dead-silent spans.
inline std::vector<AudioChunk> split_audio_vad(const std::vector<float>& samples, int sample_rate) {
    const size_t sr = static_cast<size_t>(sample_rate > 0 ? sample_rate : 16000);
    const size_t n = samples.size();
    const size_t max_single = sr * 28;
    // A quiet microphone can produce speech below any fixed RMS threshold.
    // Only discard spans that have no signal variation at all.
    auto silent = [&](size_t start, size_t length) {
        auto first = samples.begin() + start;
        return length == 0 || std::all_of(first, first + length, [&](float x) { return x == *first; });
    };
    if (silent(0, n)) return {};
    if (n <= max_single) {
        return {{0, n}};
    }

    const size_t frame_len = std::max<size_t>(1, sr / 50);  // 20ms frames
    const size_t n_frames = (n + frame_len - 1) / frame_len;
    std::vector<float> rms(n_frames, 0.0f);
    for (size_t f = 0; f < n_frames; ++f) {
        size_t s0 = f * frame_len;
        size_t s1 = std::min(n, s0 + frame_len);
        double acc = 0.0;
        for (size_t i = s0; i < s1; ++i) {
            double v = samples[i];
            acc += v * v;
        }
        rms[f] = static_cast<float>(std::sqrt(acc / static_cast<double>(std::max<size_t>(1, s1 - s0))));
    }

    // Adaptive silence threshold from 15th percentile noise floor
    std::vector<float> sorted_rms = rms;
    std::sort(sorted_rms.begin(), sorted_rms.end());
    float floor_rms = sorted_rms[sorted_rms.size() * 15 / 100];
    float sil_thresh = std::max(0.008f, std::min(0.045f, floor_rms * 2.5f));

    const size_t min_chunk_f = 15 * 50;  // 15s
    const size_t max_chunk_f = 26 * 50;  // 26s
    const size_t min_sil_f = 11;         // 220ms silence valley

    std::vector<AudioChunk> chunks;
    size_t cur_f = 0;
    while (cur_f < n_frames) {
        if (n_frames - cur_f <= max_chunk_f + 100) {
            size_t s0 = cur_f * frame_len;
            chunks.push_back({s0, n - s0});
            break;
        }

        size_t search_lo = cur_f + min_chunk_f;
        size_t search_hi = std::min(n_frames, cur_f + max_chunk_f);

        // Prefer the middle of the first clear silence valley >= 220ms in [15s, 26s]
        size_t split_f = search_hi;
        size_t best_valley_mid = 0;
        size_t sil_run = 0;
        for (size_t f = search_lo; f < search_hi; ++f) {
            if (rms[f] <= sil_thresh) {
                ++sil_run;
                if (sil_run >= min_sil_f) {
                    best_valley_mid = f - sil_run / 2;
                    break;
                }
            } else {
                sil_run = 0;
            }
        }

        if (best_valley_mid > cur_f) {
            split_f = best_valley_mid;
        } else {
            // Fallback: pick the minimum-energy 200ms window in [15s, 26s]
            double best_e = 1e9;
            size_t win = 10;
            for (size_t f = search_lo; f + win <= search_hi; ++f) {
                double e = 0.0;
                for (size_t k = 0; k < win; ++k) e += rms[f + k];
                if (e < best_e) {
                    best_e = e;
                    split_f = f + win / 2;
                }
            }
        }

        size_t s0 = cur_f * frame_len;
        size_t s1 = std::min(n, split_f * frame_len);
        if (s1 > s0) {
            chunks.push_back({s0, s1 - s0});
        }
        cur_f = split_f;
    }

    std::erase_if(chunks, [&](const AudioChunk& chunk) { return silent(chunk.start, chunk.length); });
    return chunks;
}
} // namespace typevoice
