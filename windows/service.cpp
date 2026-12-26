#include "service.h"
#include "data_path.h"
#include "../common/history_text.h"
#include "../common/json_string.h"
#include <cstdio>

#include <winhttp.h>
#include <objbase.h>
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
    if (job_) CloseHandle(job_);  // KILL_ON_JOB_CLOSE only affects our own children.
    if (polisher_) {
        WaitForSingleObject(polisher_, 3000);
        CloseHandle(polisher_);
        polisher_ = nullptr;
    }
    polish_backend_.clear();
    polish_model_.clear();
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

bool Service::polish_exited() const {
    return polisher_ && WaitForSingleObject(polisher_, 0) != WAIT_TIMEOUT;
}

// Assign before resuming so neither server can outlive the desktop process.
HANDLE Service::spawn(const fs::path& exe, const fs::path& model, std::wstring args) {
    auto cmd = L"\"" + exe.wstring() + L"\" --model \"" + model.filename().wstring() + L"\" " + args;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, model.parent_path().c_str(), &startup, &child)) return nullptr;
    bool ok = AssignProcessToJobObject(job_, child.hProcess) && ResumeThread(child.hThread) != DWORD(-1);
    CloseHandle(child.hThread);
    if (ok) return child.hProcess;
    TerminateProcess(child.hProcess, 1);
    CloseHandle(child.hProcess);
    return nullptr;
}

std::wstring Service::launch_polisher(bool enabled) {
    const std::wstring disabled = L" --polish-port 0";
    if (!enabled) return disabled;
    if (auto port = _wgetenv(L"TYPEVOICE_POLISH_PORT"); port && *port) {
        if (_wtoi(port) > 0 && _wtoi(port) <= 65535) polish_backend_ = "external";
        return polish_backend_.empty() ? disabled : L"";
    }
    const auto exe = program_dir() / L"llama" / L"llama-server.exe";
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec)) return disabled;
    fs::path model;
    if (auto path = _wgetenv(L"TYPEVOICE_POLISH_MODEL"); path && *path) {
        model = fs::absolute(path, ec);
    } else {
        for (auto base : {data_directory(), program_dir()}) {
            model = base / L"models" / L"Qwen3-4B-Q8_0.gguf";
            if (fs::is_regular_file(model, ec)) break;
        }
    }
    GUID id{};
    wchar_t key[40]{};
    if (!fs::is_regular_file(model, ec) || FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, key, 40))
        return disabled;

    // Port zero lets the OS allocate a private port. The ASR server discovers it by PID.
    std::wstring args = L"--host 127.0.0.1 --port 0 --offline --no-ui --no-slots --alias qwen3-4b "
                        L"--ctx-size 8192 --parallel 1 --reasoning off --reasoning-budget 0 --fit off ";
    args += gpu_process_ ? L"--device Vulkan0 --gpu-layers 99" : L"--device none --gpu-layers 0";
    const bool qwen4b = model.filename() == L"Qwen3-4B-Q8_0.gguf";
    // Qwen3-4B shares the input embedding with the output head. Put both
    // on Vulkan so streaming the weights doesn't leave a CPU embedding copy.
    // Keep the upstream loading policy for CPU and custom models.
    if (gpu_process_ && qwen4b)
        args += L" --load-mode none --override-tensor ^token_embd[.]weight$=Vulkan0";
    polisher_ = spawn(exe, model, args + L" --api-key " + key);
    if (!polisher_) return disabled;
    polish_model_ = qwen4b ? "Qwen3-4B" : "自定义模型";
    polish_backend_ = gpu_process_ ? "Vulkan" : "CPU";
    return L" --polish-pid " + std::to_wstring(GetProcessId(polisher_)) + L" --polish-key " + key;
}

std::wstring Service::launch(HWND window, bool use_gpu, bool polish) {
    stop();
    auto model = find_model();
    std::error_code ec;
    if (!fs::is_regular_file(model, ec)) return L"找不到模型，请检查数据目录下的 models 文件夹或 QWEN3_ASR_MODEL。";
    auto exe = program_dir() / L"typevoice-server-vulkan.exe";
    wchar_t system[MAX_PATH]{};
    gpu_process_ = use_gpu && fs::is_regular_file(exe, ec) && GetSystemDirectoryW(system, MAX_PATH)
                && fs::is_regular_file(fs::path(system) / L"vulkan-1.dll", ec);
    if (!gpu_process_) exe = program_dir() / L"typevoice-server.exe";
    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return L"无法创建识别服务的进程组。";

    auto args = L"--notify-window " + std::to_wstring(reinterpret_cast<UINT_PTR>(window)) + launch_polisher(polish);
    process_ = spawn(exe, model, args);
    if (!process_) {
        stop();
        return L"无法启动本地识别服务，请检查安装文件。";
    }
    return {};
}

namespace {
struct InternetHandle {
    HINTERNET value;
    ~InternetHandle() { if (value) WinHttpCloseHandle(value); }
};

bool request(int port, const wchar_t* path, const void* data, DWORD size, bool audio, std::string& body) {
    InternetHandle session{WinHttpOpen(L"Typevoice", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
    if (!session.value) return false;
    int read_timeout = audio ? 300000 : (wcscmp(path, L"/repolish") == 0 ? 40000 : 2000);
    WinHttpSetTimeouts(session.value, 1000, 1000, 3000, read_timeout);
    InternetHandle conn{WinHttpConnect(session.value, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0)};
    if (!conn.value) return false;
    InternetHandle req{WinHttpOpenRequest(conn.value, size ? L"POST" : L"GET", path, nullptr, nullptr, nullptr, 0)};
    if (!req.value) return false;
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(req.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable))) return false;
    auto header = audio ? L"Content-Type: application/octet-stream" : L"Content-Type: application/json";
    if (!WinHttpSendRequest(req.value, header, DWORD(-1), const_cast<void*>(data), size, size, 0) ||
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

std::string Service::metadata(const wchar_t* path, const std::string& payload) const {
    std::string body;
    if (!running() || !port_ || !request(port_, path, payload.data(), static_cast<DWORD>(payload.size()), false, body))
        return {};
    return body;
}

Transcript Service::transcribe(const std::vector<int16_t>& pcm, const std::string& language, const std::string& app) const {
    Transcript r;
    auto begin = std::chrono::steady_clock::now();
    std::string body;
    std::wstring url = L"/transcribe?sample_rate=16000";
    if (!app.empty()) {
        url += L"&app=";
        for (unsigned char c : app) {
            static constexpr wchar_t hex[] = L"0123456789ABCDEF";
            url += L'%';
            url += hex[c >> 4];
            url += hex[c & 15];
        }
    }
    if (!language.empty()) url += L"&language=" + wide(language);
    if (!running() || !port_ || !request(port_, url.c_str(), pcm.data(),
            static_cast<DWORD>(pcm.size() * sizeof(int16_t)), true, body)) {
        r.error = L"本地识别失败，请重试或重新启动服务。";
        return r;
    }
    r.elapsed_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - begin).count());
    r.text = extract_json_string_field(body, "text");
    r.polish_status = extract_json_string_field(body, "polish_status");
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
      << '\t' << r.elapsed_ms << '\t' << encode_history_text(r.text) << '\t' << encode_history_text(r.raw)
      << '\t' << sanitize_tsv_field(r.polish_status) << '\n';
    f.close();
    return bool(f);
}

}  // namespace typevoice
