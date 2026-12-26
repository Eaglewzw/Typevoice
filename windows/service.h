#pragma once

#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

namespace typevoice {

struct Transcript {
    std::string text, raw, language;
    std::string polish_status;
    int elapsed_ms = 0;
    std::wstring error;
};

class Service {
public:
    Service() = default;
    ~Service();
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    std::wstring launch(HWND window, bool use_gpu, bool polish);
    bool polish_exited() const;
    std::string polish_backend() const { return polish_backend_; }
    std::string polish_model() const { return polish_model_; }
    bool gpu_process() const { return gpu_process_; }
    DWORD asr_pid() const { return running() ? GetProcessId(process_) : 0; }
    DWORD polish_pid() const { return polisher_ && !polish_exited() ? GetProcessId(polisher_) : 0; }
    std::string metadata(const wchar_t* path, const std::string& payload = {}) const;
    bool running() const;
    bool ready(DWORD sender, int port);
    Transcript transcribe(const std::vector<int16_t>& pcm, const std::string& language, const std::string& app) const;
    void interrupt() const;
    void stop();

private:
    HANDLE spawn(const std::filesystem::path& exe, const std::filesystem::path& model, std::wstring args);
    std::wstring launch_polisher(bool enabled);
    HANDLE polisher_ = nullptr;
    std::string polish_backend_, polish_model_;
    HANDLE process_ = nullptr;
    HANDLE job_ = nullptr;
    int port_ = 0;
    bool gpu_process_ = false;
};

std::filesystem::path program_dir();
std::wstring wide(const std::string& text);
bool append_history(const Transcript& result);

}  // namespace typevoice
