#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace typeless {

class AudioRecorder {
public:
    static constexpr int kSampleRate = 16000;
    static constexpr int kFrameSamples = 400;  // 25 ms per frame for smooth 40 Hz waveform

    using LevelCallback = std::function<void(float rms, float elapsed_sec)>;

    AudioRecorder();
    ~AudioRecorder();

    bool start(const std::string& device = "", LevelCallback on_level = nullptr);
    std::vector<int16_t> stop();
    bool isRecording() const { return recording_.load(); }
    std::string lastError() const;

private:
    void recordLoop(std::string device, LevelCallback on_level);

    std::atomic<bool> recording_{false};
    std::thread worker_;
    mutable std::mutex mutex_;
    std::vector<int16_t> pcm_;
    std::string last_error_;
};

}  // namespace typeless
