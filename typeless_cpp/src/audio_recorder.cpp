#include "audio_recorder.h"

#include <alsa/asoundlib.h>
#include <pulse/error.h>
#include <pulse/simple.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace typeless {

namespace {

float computeRms(const int16_t* data, size_t count) {
    if (count == 0) return 0.0f;
    double sum = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const double v = static_cast<double>(data[i]) / 32768.0;
        sum += v * v;
    }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
}

}  // namespace

AudioRecorder::AudioRecorder() = default;

AudioRecorder::~AudioRecorder() {
    stop();
}

std::string AudioRecorder::lastError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

bool AudioRecorder::start(const std::string& device, LevelCallback on_level) {
    if (recording_.exchange(true)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pcm_.clear();
        pcm_.reserve(kSampleRate * 10);
        last_error_.clear();
    }
    worker_ = std::thread(&AudioRecorder::recordLoop, this, device, std::move(on_level));
    return true;
}

std::vector<int16_t> AudioRecorder::stop() {
    recording_.store(false);
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return std::move(pcm_);
}

void AudioRecorder::recordLoop(std::string device, LevelCallback on_level) {
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_S16LE;
    spec.rate = kSampleRate;
    spec.channels = 1;

    pa_buffer_attr attr{};
    attr.maxlength = static_cast<uint32_t>(-1);
    attr.fragsize = static_cast<uint32_t>(kFrameSamples * sizeof(int16_t));

    int pa_err = 0;
    const char* pa_dev = device.empty() ? nullptr : device.c_str();
    pa_simple* pa = pa_simple_new(
        nullptr, "QwenTypeless", PA_STREAM_RECORD, pa_dev, "Voice Dictation",
        &spec, nullptr, &attr, &pa_err);

    std::vector<int16_t> frame(kFrameSamples);
    size_t total_samples = 0;
    constexpr size_t kMaxSamples = kSampleRate * 60;  // 60s safety cap

    if (pa != nullptr) {
        while (recording_.load() && total_samples < kMaxSamples) {
            if (pa_simple_read(pa, frame.data(), frame.size() * sizeof(int16_t), &pa_err) < 0) {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = std::string("PulseAudio read error: ") + pa_strerror(pa_err);
                break;
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                pcm_.insert(pcm_.end(), frame.begin(), frame.end());
            }
            total_samples += frame.size();
            if (on_level) {
                const float rms = computeRms(frame.data(), frame.size());
                on_level(rms, static_cast<float>(total_samples) / static_cast<float>(kSampleRate));
            }
        }
        pa_simple_free(pa);
        return;
    }

    // Fallback to ALSA if PulseAudio/PipeWire is unavailable.
    snd_pcm_t* handle = nullptr;
    const char* alsa_dev = device.empty() ? "default" : device.c_str();
    int err = snd_pcm_open(&handle, alsa_dev, SND_PCM_STREAM_CAPTURE, 0);
    if (err < 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = std::string("Audio open failed (Pulse: ") + pa_strerror(pa_err) +
                      ", ALSA: " + snd_strerror(err) + ")";
        recording_.store(false);
        return;
    }

    err = snd_pcm_set_params(
        handle, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
        1, kSampleRate, 1, 50000);
    if (err < 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = std::string("ALSA set_params error: ") + snd_strerror(err);
        snd_pcm_close(handle);
        recording_.store(false);
        return;
    }

    while (recording_.load() && total_samples < kMaxSamples) {
        snd_pcm_sframes_t n = snd_pcm_readi(handle, frame.data(), frame.size());
        if (n < 0) {
            n = snd_pcm_recover(handle, static_cast<int>(n), 1);
            if (n < 0) {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = std::string("ALSA read error: ") + snd_strerror(static_cast<int>(n));
                break;
            }
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            pcm_.insert(pcm_.end(), frame.begin(), frame.begin() + n);
        }
        total_samples += static_cast<size_t>(n);
        if (on_level) {
            const float rms = computeRms(frame.data(), static_cast<size_t>(n));
            on_level(rms, static_cast<float>(total_samples) / static_cast<float>(kSampleRate));
        }
    }

    snd_pcm_close(handle);
}

}  // namespace typeless
