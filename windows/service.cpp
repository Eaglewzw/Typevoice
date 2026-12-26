#include "service.h"
#include "data_path.h"
#include "../common/history_text.h"
#include "../common/json_string.h"
#include <cstdio>

#include <winhttp.h>
#include <chrono>
#include <fstream>

namespace fs = std::filesystem;
namespace typevoice {

fs::path program_dir() {
    wchar_t buf[32768];
    DWORD len = GetModuleFileNameW(nullptr, buf, 32768);
    return fs::path(std::wstring(buf, len)).parent_path();
}

std::wstring wide(const std::string& text) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

static fs::path find_model() {
    std::error_code ec;
    if (const wchar_t* path = _wgetenv(L"QWEN3_ASR_MODEL"); path && *path)
        return fs::absolute(path, ec);
    for (const auto& base : {data_directory(), program_dir()}) {
        for (auto file : {L"qwen3-asr-1.7b-f16.gguf", L"qwen3-asr-1.7b-q4_1.gguf", L"qwen3-asr-0.6b-q8_0.gguf"}) {
            auto path = base / L"models" / file;
            if (fs::is_regular_file(path, ec)) return path;
        }
    }
    return {};
}

Service::~Service() { stop(); }

void Service::interrupt() const {
    // Break an outstanding WinHTTP read before the UI thread joins the worker.
    if (job_) TerminateJobObject(job_, 0);
}

void Service::stop() {
    if (job_) CloseHandle(job_);  // KILL_ON_JOB_CLOSE only affects our own child.
    if (process_) {
        WaitForSingleObject(process_, 3000);
        CloseHandle(process_);
    }
    process_ = job_ = nullptr;
    port_ = 0;
}

bool Service::running() const {
    return process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT;
}

bool Service::ready(DWORD sender, int port) {
    if (!running() || sender != GetProcessId(process_) || port_ || port < 1 || port > 65535) return false;
    port_ = port;
    return true;
}

std::wstring Service::launch(HWND window) {
    stop();
    auto model = find_model();
    std::error_code ec;
    if (!fs::is_regular_file(model, ec)) return L"找不到模型，请检查数据目录下的 models 文件夹或 QWEN3_ASR_MODEL。";
    auto exe = program_dir() / L"typevoice-server.exe";
    // A relative file name also works when the user's profile path contains non-ASCII characters.
    std::wstring cmd = L"\"" + exe.wstring() + L"\" --model \"" + model.filename().wstring()
                     + L"\" --notify-window " + std::to_wstring(reinterpret_cast<UINT_PTR>(window));
    if (!_wgetenv(L"TYPEVOICE_POLISH_PORT")) cmd += L" --polish-port 0";

    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return L"无法创建识别服务的进程组。";

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, model.parent_path().c_str(), &startup, &child))
        return L"无法启动 typevoice-server.exe，请确认它与客户端在同一目录。";

    process_ = child.hProcess;
    bool ok = AssignProcessToJobObject(job_, process_) && ResumeThread(child.hThread) != DWORD(-1);
    CloseHandle(child.hThread);
    if (!ok) {
        TerminateProcess(process_, 1);
        stop();
        return L"识别服务启动失败。";
    }
    return {};
}

namespace {
struct InternetHandle {
    HINTERNET value;
    ~InternetHandle() { if (value) WinHttpCloseHandle(value); }
};

bool post(int port, const std::vector<int16_t>& pcm, const std::string& lang, std::string& body) {
    InternetHandle session{WinHttpOpen(L"Typevoice", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
    if (!session.value) return false;
    WinHttpSetTimeouts(session.value, 2000, 2000, 10000, 300000);
    InternetHandle conn{WinHttpConnect(session.value, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0)};
    if (!conn.value) return false;
    std::wstring url = L"/transcribe?sample_rate=16000";
    if (!lang.empty()) url += L"&language=" + wide(lang);
    InternetHandle req{WinHttpOpenRequest(conn.value, L"POST", url.c_str(), nullptr, nullptr, nullptr, 0)};
    if (!req.value) return false;
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(req.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable))) return false;
    DWORD size = static_cast<DWORD>(pcm.size() * sizeof(int16_t));
    if (!WinHttpSendRequest(req.value, L"Content-Type: application/octet-stream", DWORD(-1),
                            const_cast<int16_t*>(pcm.data()), size, size, 0) ||
        !WinHttpReceiveResponse(req.value, nullptr)) return false;
    DWORD status = 0, len = sizeof(status);
    if (!WinHttpQueryHeaders(req.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             nullptr, &status, &len, nullptr) || status != 200) return false;
    char buf[8192];
    DWORD n;
    while (body.size() < 1024 * 1024 && WinHttpReadData(req.value, buf, sizeof(buf), &n)) {
        if (!n) return true;
        body.append(buf, n);
    }
    return false;
}
}  // namespace

Transcript Service::transcribe(const std::vector<int16_t>& pcm, const std::string& language) const {
    Transcript r;
    auto begin = std::chrono::steady_clock::now();
    std::string body;
    if (!running() || !port_ || !post(port_, pcm, language, body)) {
        r.error = L"本地识别失败，请重试或重新启动服务。";
        return r;
    }
    r.elapsed_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - begin).count());
    r.text = extract_json_string_field(body, "text");
    r.raw = extract_json_string_field(body, "raw_text");
    r.language = extract_json_string_field(body, "language");
    if (r.text.empty()) r.error = L"未识别到语音，请检查录音设备后重试。";
    return r;
}

bool append_history(const Transcript& r) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char date[32], time[32];
    std::snprintf(date, sizeof(date), "%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay);
    std::snprintf(time, sizeof(time), "%02d:%02d:%02d", t.wHour, t.wMinute, t.wSecond);
    using namespace std::chrono;
    auto id = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    std::ofstream f(data_directory() / L"history.tsv", std::ios::app);
    f << id << '\t' << date << '\t' << time << '\t' << sanitize_tsv_field(r.language)
      << '\t' << r.elapsed_ms << '\t' << encode_history_text(r.text) << '\t' << encode_history_text(r.raw) << '\n';
    f.close();
    return bool(f);
}

}  // namespace typevoice
