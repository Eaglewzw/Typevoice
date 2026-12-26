#pragma once

#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

namespace typevoice {

struct Transcript {
    std::string text, raw, language;
    int elapsed_ms = 0;
    std::wstring error;
};

class Service {
public:
    Service() = default;
    ~Service();
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    std::wstring launch(HWND window, bool use_gpu);
    bool gpu_process() const { return gpu_process_; }
    std::string metadata(const wchar_t* path, const std::string& payload = {}) const;
    bool running() const;
    bool ready(DWORD sender, int port);
    Transcript transcribe(const std::vector<int16_t>& pcm, const std::string& language) const;
    void interrupt() const;
    void stop();

private:
    HANDLE process_ = nullptr;
    HANDLE job_ = nullptr;
    int port_ = 0;
    bool gpu_process_ = false;
};

std::filesystem::path program_dir();
std::wstring wide(const std::string& text);
bool append_history(const Transcript& result);

}  // namespace typevoice
