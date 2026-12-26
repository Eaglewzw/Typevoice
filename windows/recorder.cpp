#include "recorder.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace typevoice {

std::vector<Microphone> microphones() {
    std::vector<Microphone> devices{{WAVE_MAPPER, L"系统默认麦克风"}};
    const UINT count = waveInGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        WAVEINCAPSW caps{};
        if (waveInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            devices.push_back({i, caps.szPname});
        }
    }
    return devices;
}

Recorder::~Recorder() { stop(); }

bool Recorder::start(UINT device, std::wstring& error) {
    error.clear();
    if (input_) {
        error = L"录音已开始";
        return false;
    }

    samples_.reserve(kSampleRate * kMaxRecordSec);
    head_ = 0;
    ready_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ready_) {
        error = L"无法创建录音事件";
        return false;
    }

    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = kSampleRate;
    format.wBitsPerSample = 16;
    format.nBlockAlign = sizeof(int16_t);
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;

    // Leave WAVE_FORMAT_DIRECT off so Windows may convert the device format.
    MMRESULT rc = waveInOpen(&input_, device, &format,
                             reinterpret_cast<DWORD_PTR>(ready_), 0, CALLBACK_EVENT);
    for (auto& frame : frames_) {
        if (rc != MMSYSERR_NOERROR) break;
        auto& h = frame.header;
        h.lpData = reinterpret_cast<LPSTR>(frame.pcm);
        h.dwBufferLength = sizeof(frame.pcm);
        rc = waveInPrepareHeader(input_, &h, sizeof(h));
        if (rc == MMSYSERR_NOERROR) rc = waveInAddBuffer(input_, &h, sizeof(h));
    }
    if (rc == MMSYSERR_NOERROR) rc = waveInStart(input_);
    if (rc == MMSYSERR_NOERROR) {
        try {
            worker_ = std::thread([this] {
                while (!finished_ && WaitForSingleObject(ready_, INFINITE) == WAIT_OBJECT_0) {
                    if (!finished_) drain(true);
                }
            });
            return true;
        } catch (const std::system_error&) {
            rc = MMSYSERR_NOMEM;
        }
    }
    stop();
    wchar_t message[MAXERRORLENGTH]{};
    waveInGetErrorTextW(rc, message, MAXERRORLENGTH);
    error = L"录音失败，请检查麦克风设备及隐私权限。";
    error += message;
    return false;
}

// A WinMM event can represent multiple completed buffers. Only read frames
// marked WHDR_DONE, in submission order, before returning them to the driver.
void Recorder::drain(bool requeue) {
    constexpr size_t limit = kSampleRate * kMaxRecordSec;
    for (size_t i = 0; i < frames_.size(); ++i) {
        auto& frame = frames_[head_];
        auto& h = frame.header;
        if (!(h.dwFlags & WHDR_DONE)) break;
        head_ = (head_ + 1) % frames_.size();
        size_t n = (std::min)(h.dwBytesRecorded / sizeof(int16_t), limit - samples_.size());
        samples_.insert(samples_.end(), frame.pcm, frame.pcm + n);
        if (requeue && n) {
            double energy = 0;
            for (size_t j = 0; j < n; ++j) {
                double sample = frame.pcm[j] / 32768.0;
                energy += sample * sample;
            }
            rms_ = static_cast<float>(std::sqrt(energy / n));
        }
        h.dwBytesRecorded = 0;
        if (samples_.size() == limit ||
            (requeue && waveInAddBuffer(input_, &h, sizeof(h)) != MMSYSERR_NOERROR)) {
            finished_ = true;
            break;
        }
    }
}

std::vector<int16_t> Recorder::stop() {
    if (worker_.joinable()) {
        finished_ = true;
        SetEvent(ready_);
        worker_.join();
    }
    if (input_) {
        // Stop returns the last partial frame. Reset returns queued empty ones.
        waveInStop(input_);
        waveInReset(input_);
        drain(false);
        for (auto& frame : frames_) {
            auto& h = frame.header;
            if (h.dwFlags & WHDR_PREPARED) waveInUnprepareHeader(input_, &h, sizeof(h));
            h = {};
        }
        waveInClose(input_);
        input_ = nullptr;
    }
    if (ready_) {
        CloseHandle(ready_);
        ready_ = nullptr;
    }
    finished_ = false;
    rms_ = 0;
    return std::exchange(samples_, {});
}

}  // namespace typevoice
