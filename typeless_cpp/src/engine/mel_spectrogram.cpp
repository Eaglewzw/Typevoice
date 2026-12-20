#include "mel_spectrogram.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace qwen_asr {

namespace {

constexpr double kPi = 3.14159265358979323846;

double hzToMelSlaney(double freq) {
    constexpr double f_min = 0.0;
    constexpr double f_sp = 200.0 / 3.0;
    constexpr double min_log_hz = 1000.0;
    constexpr double min_log_mel = (min_log_hz - f_min) / f_sp;
    const double logstep = std::log(6.4) / 27.0;
    if (freq >= min_log_hz) {
        return min_log_mel + std::log(freq / min_log_hz) / logstep;
    }
    return (freq - f_min) / f_sp;
}

double melToHzSlaney(double mel) {
    constexpr double f_min = 0.0;
    constexpr double f_sp = 200.0 / 3.0;
    constexpr double min_log_hz = 1000.0;
    constexpr double min_log_mel = (min_log_hz - f_min) / f_sp;
    const double logstep = std::log(6.4) / 27.0;
    if (mel >= min_log_mel) {
        return min_log_hz * std::exp(logstep * (mel - min_log_mel));
    }
    return f_min + f_sp * mel;
}

std::vector<float> resampleLinear(const float* in, size_t n_in, int src_sr, int dst_sr) {
    if (n_in == 0 || src_sr == dst_sr) {
        return std::vector<float>(in, in + n_in);
    }
    const double ratio = static_cast<double>(dst_sr) / static_cast<double>(src_sr);
    const size_t n_out = static_cast<size_t>(std::llround(static_cast<double>(n_in) * ratio));
    std::vector<float> out(n_out);
    for (size_t i = 0; i < n_out; ++i) {
        double src_pos = static_cast<double>(i) / ratio;
        size_t idx0 = static_cast<size_t>(src_pos);
        if (idx0 >= n_in - 1) {
            out[i] = in[n_in - 1];
        } else {
            double frac = src_pos - static_cast<double>(idx0);
            out[i] = static_cast<float>(in[idx0] * (1.0 - frac) + in[idx0 + 1] * frac);
        }
    }
    return out;
}

}  // namespace

WhisperMelExtractor::WhisperMelExtractor() {
    // Periodic Hann window matching np.hanning(n_fft + 1)[:-1] / torch.hann_window(n_fft, periodic=True)
    hann_window_.resize(kNFft);
    for (int n = 0; n < kNFft; ++n) {
        hann_window_[n] = static_cast<float>(0.5 * (1.0 - std::cos(2.0 * kPi * n / kNFft)));
    }

    // Slaney mel filterbank [kNMels, kNFreqs]
    mel_filters_.assign(kNMels * kNFreqs, 0.0f);
    const double mel_min = hzToMelSlaney(0.0);
    const double mel_max = hzToMelSlaney(kSampleRate / 2.0);
    std::vector<double> mel_pts(kNMels + 2);
    for (int i = 0; i < kNMels + 2; ++i) {
        double m = mel_min + (mel_max - mel_min) * i / (kNMels + 1);
        mel_pts[i] = melToHzSlaney(m);
    }

    std::vector<double> fft_freqs(kNFreqs);
    for (int k = 0; k < kNFreqs; ++k) {
        fft_freqs[k] = static_cast<double>(k) * (kSampleRate / 2.0) / (kNFreqs - 1);
    }

    for (int m = 0; m < kNMels; ++m) {
        double f_left = mel_pts[m];
        double f_center = mel_pts[m + 1];
        double f_right = mel_pts[m + 2];
        double enorm = 2.0 / (f_right - f_left);
        for (int k = 0; k < kNFreqs; ++k) {
            double f = fft_freqs[k];
            double lower = (f - f_left) / (f_center - f_left);
            double upper = (f_right - f) / (f_right - f_center);
            double w = std::max(0.0, std::min(lower, upper)) * enorm;
            mel_filters_[m * kNFreqs + k] = static_cast<float>(w);
        }
    }

    // Precompute DFT cosine & sine tables [kNFreqs, kNFft]
    dft_cos_.resize(kNFreqs * kNFft);
    dft_sin_.resize(kNFreqs * kNFft);
    for (int k = 0; k < kNFreqs; ++k) {
        double freq = 2.0 * kPi * k / kNFft;
        for (int n = 0; n < kNFft; ++n) {
            dft_cos_[k * kNFft + n] = static_cast<float>(std::cos(freq * n));
            dft_sin_[k * kNFft + n] = static_cast<float>(std::sin(freq * n));
        }
    }
}

MelSpectrogram WhisperMelExtractor::compute(const std::vector<int16_t>& pcm, int sample_rate) const {
    std::vector<float> wav(pcm.size());
    for (size_t i = 0; i < pcm.size(); ++i) {
        wav[i] = static_cast<float>(pcm[i]) / 32768.0f;
    }
    return compute(wav.data(), wav.size(), sample_rate);
}

MelSpectrogram WhisperMelExtractor::compute(const float* samples, size_t n_samples, int sample_rate) const {
    MelSpectrogram res;
    res.n_mels = kNMels;
    if (!samples || n_samples == 0) {
        res.n_frames = 0;
        return res;
    }

    std::vector<float> wav;
    if (sample_rate != kSampleRate) {
        wav = resampleLinear(samples, n_samples, sample_rate, kSampleRate);
    } else {
        wav.assign(samples, samples + n_samples);
    }

    // Normalize conservatively if peak > 1.0 (matches qwen_asr.inference.utils.float_range_normalize)
    float peak = 0.0f;
    for (float v : wav) peak = std::max(peak, std::fabs(v));
    if (peak > 1.0f) {
        for (float& v : wav) v /= peak;
    }
    for (float& v : wav) v = std::max(-1.0f, std::min(1.0f, v));

    const int n_wav = static_cast<int>(wav.size());
    const int pad = kNFft / 2;  // 200

    // Center reflect padding matching np.pad(wav, pad, mode="reflect")
    std::vector<float> padded(n_wav + 2 * pad, 0.0f);
    for (int i = 0; i < n_wav; ++i) {
        padded[pad + i] = wav[i];
    }
    if (n_wav > 1) {
        for (int i = 0; i < pad; ++i) {
            int src_l = std::min(pad - i, n_wav - 1);
            padded[i] = wav[src_l];
            int src_r = std::max(0, n_wav - 2 - i);
            padded[pad + n_wav + i] = wav[src_r];
        }
    }

    // Total STFT frames = 1 + n_wav / kHopLength; drop last frame -> n_frames = n_wav / kHopLength
    const int n_frames = n_wav / kHopLength;
    res.n_frames = n_frames;
    if (n_frames <= 0) return res;

    res.data.resize(static_cast<size_t>(kNMels) * n_frames);
    std::vector<float> windowed(kNFft);
    std::vector<float> power(kNFreqs);

    float max_log = -std::numeric_limits<float>::infinity();

    for (int t = 0; t < n_frames; ++t) {
        const float* frame = padded.data() + t * kHopLength;
        for (int n = 0; n < kNFft; ++n) {
            windowed[n] = frame[n] * hann_window_[n];
        }

        // Compute power spectrum |DFT(k)|^2 for k = 0..200
        for (int k = 0; k < kNFreqs; ++k) {
            const float* c_row = dft_cos_.data() + k * kNFft;
            const float* s_row = dft_sin_.data() + k * kNFft;
            float re = 0.0f;
            float im = 0.0f;
            for (int n = 0; n < kNFft; ++n) {
                re += windowed[n] * c_row[n];
                im -= windowed[n] * s_row[n];
            }
            power[k] = re * re + im * im;
        }

        // Apply mel filterbank & log10
        for (int m = 0; m < kNMels; ++m) {
            const float* mf = mel_filters_.data() + m * kNFreqs;
            float mel_val = 0.0f;
            for (int k = 0; k < kNFreqs; ++k) {
                mel_val += mf[k] * power[k];
            }
            float log_val = std::log10(std::max(mel_val, 1e-10f));
            res.data[static_cast<size_t>(m) * n_frames + t] = log_val;
            if (log_val > max_log) max_log = log_val;
        }
    }

    // Dynamic range compression: clamp to [max_log - 8.0, max_log], then (x + 4.0) / 4.0
    const float floor_val = max_log - 8.0f;
    for (float& v : res.data) {
        if (v < floor_val) v = floor_val;
        v = (v + 4.0f) * 0.25f;
    }

    return res;
}

}  // namespace qwen_asr
