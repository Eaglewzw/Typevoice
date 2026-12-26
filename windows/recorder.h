#pragma once

#include <windows.h>
#include <mmsystem.h>

#include "../app/typevoice_core.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace typevoice {

struct Microphone {
    UINT id;
    std::wstring name;
};

std::vector<Microphone> microphones();

// The UI owns start/stop. A worker drains completed PCM frames independently.
class Recorder {
public:
    Recorder() = default;
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    bool start(UINT device, std::wstring& error);
    std::vector<int16_t> stop();
    bool full() const { return finished_.load(); }
    float rms() const { return rms_.load(); }

private:
    void drain(bool requeue);

    struct Frame {
        WAVEHDR header{};
        int16_t pcm[kFrameSamples];
    };
    HWAVEIN input_ = nullptr;
    HANDLE ready_ = nullptr;
    std::array<Frame, 24> frames_;
    size_t head_ = 0;
    std::vector<int16_t> samples_;
    std::thread worker_;
    std::atomic<bool> finished_{false};
    std::atomic<float> rms_{0};
};

}  // namespace typevoice
