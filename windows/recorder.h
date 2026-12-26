#pragma once

#include <windows.h>
#include <mmsystem.h>

#include <cstdint>
#include <string>
#include <vector>

namespace typevoice {

struct Microphone {
    UINT id;
    std::wstring name;
};

std::vector<Microphone> microphones();

// All calls run on the UI thread. WinMM owns the queued buffer until reset.
class Recorder {
public:
    Recorder() = default;
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    bool start(UINT device, std::wstring& error);
    std::vector<int16_t> stop();
    bool full() const;

private:
    HWAVEIN input_ = nullptr;
    HANDLE ready_ = nullptr;
    WAVEHDR header_{};
    std::vector<int16_t> samples_;
};

}  // namespace typevoice
