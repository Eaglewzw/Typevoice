#include "recorder.h"
#include "../app/typevoice_core.h"

#include <algorithm>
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

    // One bounded buffer (5.76 MB) avoids gaps when the UI thread is busy.
    samples_.resize(kSampleRate * kMaxRecordSec);
    header_ = {};
    header_.lpData = reinterpret_cast<LPSTR>(samples_.data());
    header_.dwBufferLength = static_cast<DWORD>(samples_.size() * sizeof(int16_t));
    ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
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
    if (rc == MMSYSERR_NOERROR) {
        ResetEvent(ready_);
        rc = waveInPrepareHeader(input_, &header_, sizeof(header_));
    }
    if (rc == MMSYSERR_NOERROR) rc = waveInAddBuffer(input_, &header_, sizeof(header_));
    if (rc == MMSYSERR_NOERROR) rc = waveInStart(input_);
    if (rc == MMSYSERR_NOERROR) return true;

    stop();
    wchar_t message[MAXERRORLENGTH]{};
    waveInGetErrorTextW(rc, message, MAXERRORLENGTH);
    error = L"录音失败，请检查麦克风设备及隐私权限。";
    error += message;
    return false;
}

bool Recorder::full() const {
    return input_ && WaitForSingleObject(ready_, 0) == WAIT_OBJECT_0 &&
           (header_.dwFlags & WHDR_DONE);
}

std::vector<int16_t> Recorder::stop() {
    if (input_) {
        // Stop returns the partially filled buffer. Reset releases any remaining
        // queued headers before touching their data or releasing the event.
        waveInStop(input_);
        waveInReset(input_);
        if (header_.dwFlags & WHDR_PREPARED) {
            waveInUnprepareHeader(input_, &header_, sizeof(header_));
        }
        waveInClose(input_);
        input_ = nullptr;
    }
    if (ready_) {
        CloseHandle(ready_);
        ready_ = nullptr;
    }
    samples_.resize((std::min)(samples_.size(), header_.dwBytesRecorded / sizeof(int16_t)));
    header_ = {};
    return std::exchange(samples_, {});
}

}  // namespace typevoice
