#include "data_path.h"
#include "correction_memory.h"
#include "alt_key.h"
#include "hud.h"
#include "web_host.h"
#include "../common/json_string.h"
#include <objbase.h>
#include <gdiplus.h>
#include <algorithm>
#include <sstream>
#include "../common/history_text.h"
#include "recorder.h"
#include "resource.h"
#include "resource_monitor.h"
#include "server_ready.h"
#include "service.h"
#include "wav.h"
#include "../app/typevoice_core.h"

#include <commdlg.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <deque>
#include <fstream>
#include <future>
#include <thread>

namespace {
using namespace typevoice;
namespace fs = std::filesystem;

constexpr UINT kPreviewDone = WM_APP + 7;
constexpr UINT kDone = WM_APP + 2;
constexpr UINT kTray = WM_APP + 3;
constexpr UINT kTimer = 1;
constexpr UINT kWeb = WM_APP + 4, kMiniToggle = WM_APP + 5;
constexpr int kCancel = 2;
constexpr wchar_t kTitle[] = L"Typevoice  ·  本地语音输入";
constexpr const char* languages[] = {"", "Chinese", "English", "Cantonese", "Japanese", "Korean"};
constexpr UINT keys[] = {VK_RMENU, VK_LMENU, VK_MENU};
enum class State { Loading, Ready, Recording, Processing, Offline };

// User-local sound pairs stay outside the executable. Resolve the saved name
// against discovered folders only; the WebView can select an index, never a path.
struct RecordingSounds {
    std::vector<std::wstring> themes{L""};
    size_t selected = 0;

    void load() {
        std::error_code ec;
        fs::directory_iterator it(data_directory() / L"sounds", ec);
        for (; !ec && it != fs::directory_iterator{}; it.increment(ec)) {
            std::error_code err;
            const auto& dir = it->path();
            if (it->is_directory(err) && fs::is_regular_file(dir / L"start.wav", err) &&
                fs::is_regular_file(dir / L"stop.wav", err))
                themes.push_back(dir.filename().wstring());
        }
        std::sort(themes.begin()+1, themes.end());
        wchar_t name[256]{};
        GetPrivateProfileStringW(L"settings", L"SoundTheme", L"", name, 256,
                                 (data_directory() / L"settings.ini").c_str());
        auto match = std::find(themes.begin(), themes.end(), name);
        if (match != themes.end()) selected = match - themes.begin();
    }

    bool select(size_t index) {
        if (index >= themes.size() ||
            !WritePrivateProfileStringW(L"settings", L"SoundTheme", themes[index].c_str(),
                                        (data_directory() / L"settings.ini").c_str())) return false;
        selected = index;
        return true;
    }

    bool play(int resource) const {
        constexpr DWORD flags = SND_ASYNC | SND_NODEFAULT;
        if (selected) {
            auto file = data_directory() / L"sounds" / themes[selected] /
                        (resource == ID_SOUND_START ? L"start.wav" : L"stop.wav");
            if (PlaySoundW(file.c_str(), nullptr, SND_FILENAME | flags)) return true;
        }
        return PlaySoundW(MAKEINTRESOURCEW(resource), GetModuleHandleW(nullptr),
                          SND_RESOURCE | flags) != FALSE;
    }
};

std::string utf8(const std::wstring& text);

struct Target {
    HWND window = nullptr;
    HWND focus = nullptr;
    DWORD thread = 0;

    static Target current() {
        Target t;
        t.window = GetForegroundWindow();
        t.thread = GetWindowThreadProcessId(t.window, nullptr);
        GUITHREADINFO info{sizeof(info)};
        if (t.thread && GetGUIThreadInfo(t.thread, &info)) t.focus = info.hwndFocus;
        return t;
    }

    std::string application() const {
        if (!window) return {};
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        HANDLE owner = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!owner) return {};
        wchar_t path[32768];
        DWORD size = 32768;
        bool ok = QueryFullProcessImageNameW(owner, 0, path, &size);
        CloseHandle(owner);
        return ok ? utf8(fs::path(path).stem().wstring()) : "";
    }

    bool insert(const std::wstring& text) const {
        if (!window || !focus || text.empty()) return false;
        std::vector<INPUT> input;
        input.reserve(2 * text.size());
        for (wchar_t c : text) {
            // Keep list breaks without sending Enter or Tab to a chat or terminal.
            if (c == L'\r') continue;
            if (c == L'\n') c = L'\u2028';
            if (c == L'\t') c = L' ';
            if (c < 32) return false;
            INPUT e{};
            e.type = INPUT_KEYBOARD;
            e.ki.wScan = c;
            e.ki.dwFlags = KEYEVENTF_UNICODE;
            input.push_back(e);
            e.ki.dwFlags |= KEYEVENTF_KEYUP;
            input.push_back(e);
        }
        auto now = current();
        if (window != now.window || focus != now.focus || thread != now.thread) return false;
        for (int vk : {VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN, VK_SHIFT})
            if (GetAsyncKeyState(vk) & 0x8000) return false;
        return SendInput(static_cast<UINT>(input.size()), input.data(), sizeof(INPUT)) == input.size();
    }
};


std::string utf8(const std::wstring& text) {
    int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    if (size) WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::string quote(const std::string& value) { return "\"" + json_escape(value) + "\""; }

std::wstring embedded_page() {
    auto mod = GetModuleHandleW(nullptr);
    auto res = FindResourceW(mod, MAKEINTRESOURCEW(ID_HTML), RT_RCDATA);
    if (!res) return {};
    auto data = static_cast<const char*>(LockResource(LoadResource(mod, res)));
    return data ? wide(std::string(data, SizeofResource(mod, res))) : L"";
}

bool copy_text(HWND owner, const std::wstring& text) {
    if (text.empty()) return false;
    const auto bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL buffer = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!buffer) return false;
    void* dest = GlobalLock(buffer);
    if (!dest) { GlobalFree(buffer); return false; }
    memcpy(dest, text.c_str(), bytes);
    GlobalUnlock(buffer);
    bool ok = false;
    if (OpenClipboard(owner)) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, buffer);
        CloseClipboard();
    }
    if (!ok) GlobalFree(buffer);
    return ok;
}

struct Preferences {
    int device = 0, language = 0, key = 0;
    bool hold = false, insert = true, sound = true, mini = false, gpu = true, polish = true;

    void persist(bool reading) {
        auto file = data_directory() / L"settings.ini";
        auto option = [&](const wchar_t* name, auto& field, int limit = 2) {
            if (reading) {
                int v = GetPrivateProfileIntW(L"settings", name, int(field), file.c_str());
                if (v >= 0 && v < limit) field = v;
            } else {
                WritePrivateProfileStringW(L"settings", name, std::to_wstring(field).c_str(), file.c_str());
            }
        };
        // Preserve microphone and mode from the previous Windows settings.
        option(L"106", device, 65536);
        option(L"107", language, std::size(languages));
        option(L"109", hold);
        option(L"110", insert);
        option(L"117", sound);
        option(L"AltSide", key, std::size(keys));
        option(L"MiniWindow", mini);
        option(L"PreferGPU", gpu);
        option(L"Polish", polish);
    }
};

class Desktop {
    HWND win = nullptr;
    NOTIFYICONDATAW tray{};
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    bool trayAdded = false, registered = false, held = false, cancelKey = false, pageReady = false;
    bool gesture = false;
    State state = State::Offline;
    Service service;
    Recorder mic;
    Target target;
    WebHost web;
    Hud hud;
    AltKey alt;
    Preferences prefs;
    RecordingSounds sounds;
    std::vector<Microphone> devices;
    std::deque<std::wstring> messages;
    std::deque<Correction> history;
    std::string previewId, previewResponse;
    ULONGLONG started = 0;
    std::thread worker;
    std::future<ModelUsage> usage;
    ULONGLONG lastSample = 0;
    Transcript result;
    std::wstring status;
    std::string backend, deviceName, keywords, polishBackend;
    fs::path batchInput, batchOutput;
    bool batch() const { return !batchInput.empty(); }

    void notify(const std::wstring& message) {
        web.send(wide("{\"toast\":" + quote(utf8(message)) + "}"));
    }

    void sync() {
        if (!pageReady) return;
        std::ostringstream json;
        json << "{\"state\":" << int(state) << ",\"status\":" << quote(utf8(status))
             << ",\"backend\":" << quote(backend) << ",\"deviceName\":" << quote(deviceName)
             << ",\"key\":" << prefs.key << ",\"registered\":" << registered
             << ",\"hold\":" << prefs.hold << ",\"sound\":" << prefs.sound
             << ",\"polishModel\":" << quote(service.polish_model())
             << ",\"polish\":" << prefs.polish << ",\"polishBackend\":" << quote(polishBackend)
             << ",\"gpu\":" << prefs.gpu << ",\"mini\":" << prefs.mini
             << ",\"insert\":" << prefs.insert << ",\"language\":" << prefs.language
             << ",\"device\":" << prefs.device << ",\"keywords\":" << quote(keywords)
             << ",\"soundTheme\":" << sounds.selected << ",\"soundThemes\":[\"内置提示音\"";
        for (size_t i = 1; i < sounds.themes.size(); ++i)
            json << "," << quote(utf8(sounds.themes[i]));
        json << "],\"devices\":[";
        for (size_t i = 0; i < devices.size(); ++i)
            json << (i ? "," : "") << quote(utf8(devices[i].name));
        json << "]}";
        web.send(wide(json.str()));
    }

    void load_history() {
        if (!pageReady) return;
        history.clear();
        const auto corrections = read_corrections();
        std::ifstream file(data_directory() / L"history.tsv");
        std::deque<std::string> rows;
        std::string line;
        long long sessions = 0, chars = 0, latency = 0;
        while (std::getline(file, line)) {
            std::istringstream stream(line);
            std::string id, date, time, language, ms, text;
            if (!std::getline(stream, id, '\t') || !std::getline(stream, date, '\t') ||
                !std::getline(stream, time, '\t') || !std::getline(stream, language, '\t') ||
                !std::getline(stream, ms, '\t') || !std::getline(stream, text, '\t')) continue;
            std::string raw, polish;
            std::getline(stream, raw, '\t');
            std::getline(stream, polish, '\t');
            text = decode_history_text(text);
            raw = decode_history_text(raw);
            Correction entry{id, raw.empty() ? text : raw, text, text, language, true};
            auto found = corrections.find(id);
            bool edited = found != corrections.end() && found->second.raw == entry.raw;
            if (edited) {
                entry = found->second;
                text = entry.corrected;
            }
            ++sessions;
            for (unsigned char c : text) if ((c & 0xc0) != 0x80 && c > 32) ++chars;
            latency += std::clamp(std::atoll(ms.c_str()), 0LL, 3600000LL);
            rows.push_front("[" + quote(date) + "," + quote(time) + "," + quote(ms) + "," + quote(text)
                            + "," + quote(entry.raw == text ? "" : entry.raw) + "," + quote(polish)
                            + "," + quote(id) + "," + quote(entry.polished) + ","
                            + (edited ? "true" : "false") + "," + (entry.remember ? "true" : "false") + "]");
            history.push_front(std::move(entry));
            if (rows.size() > 500) { rows.pop_back(); history.pop_back(); }
        }
        std::ostringstream json;
        json << "{\"sessions\":" << sessions << ",\"chars\":" << chars
             << ",\"latency\":" << (sessions ? latency / sessions : 0) << ",\"history\":[";
        for (size_t i = 0; i < rows.size(); ++i) json << (i ? "," : "") << rows[i];
        json << "]}";
        web.send(wide(json.str()));
    }

    void change(State next, const std::wstring& text = L"") {
        state = next;
        status = text;
        sync();
        if (batch()) {
            if (state == State::Offline) EndDialog(win, 1);
        } else if (state == State::Recording) hud.show(Hud::Mode::Recording);
        else if (state == State::Processing) hud.show(Hud::Mode::Processing);
        else if (state == State::Offline) hud.show(Hud::Mode::Error, L"服务未就绪");
    }

    void launch(bool allowGpu = true) {
        backend.clear();
        deviceName.clear();
        polishBackend.clear();
        started = GetTickCount64();
        change(State::Loading, L"正在加载本地模型…");
        auto error = service.launch(win, allowGpu && prefs.gpu, prefs.polish);
        if (!error.empty() && allowGpu && service.gpu_process()) return launch(false);
        if (!error.empty()) change(State::Offline, error);
    }

    void ready() {
        if (!batch()) {
            const auto health = service.metadata(L"/health");
            if (health.find("\"polish_ready\":true") != std::string::npos)
                polishBackend = service.polish_backend();
            backend = extract_json_string_field(health, "backend");
            deviceName = extract_json_string_field(health, "device");
            keywords = extract_json_string_field(service.metadata(L"/persona"), "keywords");
        }
        change(State::Ready);
        if (batch()) open_audio(batchInput);
    }

    void init(HWND dialog) {
        win = dialog;
        std::error_code ec;
        fs::create_directories(data_directory() / L"models", ec);
        prefs.persist(true);
        if (!batch()) {
            sounds.load();
            auto icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(ID_ICON));
            SendMessageW(win, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
            SendMessageW(win, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
            tray.cbSize = sizeof(tray);
            tray.hWnd = win;
            tray.uID = 1;
            tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            tray.hIcon = icon;
            tray.uCallbackMessage = kTray;
            lstrcpyW(tray.szTip, L"Typevoice");
            trayAdded = Shell_NotifyIconW(NIM_ADD, &tray) != FALSE;
            devices = microphones();
            if (size_t(prefs.device) >= devices.size()) prefs.device = 0;
            registered = alt.bind(win, keys[prefs.key]);
            int dpi = GetDpiForWindow(win);
            MONITORINFO monitor{sizeof(monitor)};
            GetMonitorInfoW(MonitorFromWindow(win, MONITOR_DEFAULTTONEAREST), &monitor);
            auto area = monitor.rcWork;
            auto w = std::min<int>(MulDiv(1030, dpi, 96), area.right-area.left);
            auto h = std::min<int>(MulDiv(708, dpi, 96), area.bottom-area.top);
            SetWindowPos(win, nullptr, (area.left+area.right-w)/2, (area.top+area.bottom-h)/2,
                         w, h, SWP_NOZORDER | SWP_NOACTIVATE);
            auto message = [this](const std::wstring& command) {
                messages.push_back(command);
                PostMessageW(win, kWeb, 0, 0);
            };
            if (!web.start(win, embedded_page(), message)) message(L"webview-failed");
            ShowWindow(win, SW_SHOW);
            hud.pin(win, kMiniToggle, prefs.mini);
        }
        SetTimer(win, kTimer, 33, nullptr);
        launch();
    }

    void recognize(std::vector<int16_t> samples) {
        if (samples.size() < kMinRecordMs * kSampleRate / 1000) {
            change(State::Ready);
            if (batch()) EndDialog(win, 2);
            else notify(L"录音太短");
            return;
        }
        change(State::Processing, polishBackend.empty() ? L"正在识别…" : L"正在识别并润色…");
        auto lang = batch() ? "" : languages[prefs.language];
        worker = std::thread([this, lang, app = target.application(), samples = std::move(samples)] {
            result = service.transcribe(samples, lang, app);
            PostMessageW(win, kDone, 0, 0);
        });
    }

    void finish() {
        worker.join();
        if (batch()) {
            if (!result.error.empty()) { EndDialog(win, 3); return; }
            std::ofstream output(batchOutput, std::ios::binary);
            output << result.text;
            output.close();
            EndDialog(win, output ? 0 : 4);
            return;
        }
        change(State::Ready);
        if (!result.error.empty()) {
            notify(result.error);
            hud.show(Hud::Mode::Error, result.error);
            return;
        }
        bool sent = target.insert(wide(result.text));
        if (result.polish_status == "failed" || result.polish_status == "partial")
            notify(L"部分内容未能润色，已保留对应的识别原文。");
        if (append_history(result)) load_history();
        else {
            notify(L"历史保存失败，请复制本次结果。");
            web.send(wide("{\"unsaved\":" + quote(result.text) + "}"));
        }
        hud.show(Hud::Mode::Done, sent ? L"已输入" : L"识别完成");
    }

    void start(bool hotkey) {
        if (state != State::Ready || batch() || !IsWindowEnabled(win)) return;
        target = {};
        if (prefs.insert && GetForegroundWindow() != win) target = Target::current();
        std::wstring error;
        if (!mic.start(devices[prefs.device].id, error)) {
            notify(error);
            hud.show(Hud::Mode::Error, L"麦克风打开失败");
            return;
        }
        held = hotkey && prefs.hold;
        started = GetTickCount64();
        cancelKey = RegisterHotKey(win, kCancel, MOD_NOREPEAT, VK_ESCAPE) != FALSE;
        if (!cancelKey) notify(L"Esc 已被占用，请用录音按钮停止。");
        if (prefs.sound) sounds.play(ID_SOUND_START);
        change(State::Recording, L"正在录音");
    }

    void stop(bool cancel) {
        if (state != State::Recording) return;
        held = false;
        // Stop showing the recording indicator before WinMM drains or ASR starts.
        hud.hide();
        UnregisterHotKey(win, kCancel);
        auto pcm = mic.stop();
        if (prefs.sound) sounds.play(ID_SOUND_STOP);
        if (cancel) {
            change(State::Ready);
            hud.show(Hud::Mode::Done, L"已取消");
        } else recognize(std::move(pcm));
    }

    void open_audio(fs::path path) {
        target = {};
        std::wstring error;
        std::vector<int16_t> pcm;
        if (read_wav(path, pcm, error)) recognize(std::move(pcm));
        else {
            if (!batch()) notify(error);
            if (batch()) EndDialog(win, 2);
        }
    }

    void choose_file() {
        wchar_t file[32768]{};
        OPENFILENAMEW ofn{sizeof(ofn)};
        ofn.hwndOwner = win;
        ofn.lpstrFilter = L"WAV 音频 (*.wav)\0*.wav\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = 32768;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&ofn) && state == State::Ready) open_audio(file);
    }

    void tick() {
        if (usage.valid() && usage.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto result = usage.get();
            if (result.asr.pid == service.asr_pid() && result.polish.pid == service.polish_pid())
                web.send(result.json());
        }
        const auto elapsed = GetTickCount64() - started;
        if (!batch()) hud.tick(mic.rms());
        if (state == State::Offline || state == State::Processing) return;
        if (!polishBackend.empty() && service.polish_exited()) {
            polishBackend.clear();
            sync();
        }
        if (!service.running() || (state == State::Loading && elapsed > 120000)) {
            if (state == State::Recording) stop(true);
            if (service.gpu_process()) return launch(false);
            service.stop();
            change(State::Offline, L"服务启动失败，请检查模型和可用内存。");
        } else if (state == State::Recording && (mic.full() || elapsed >= kMaxRecordSec * 1000)) {
            stop(false);
        }
    }

    void hide() { ShowWindow(win, trayAdded ? SW_HIDE : SW_MINIMIZE); }

    void toggle() {
        if (state == State::Loading || state == State::Offline) {
            if (!batch()) notify(status);
            return;
        }
        if (state == State::Recording) stop(false);
        else start(false);
    }

    void configure(const std::wstring& name, int value) {
        if (state != State::Ready && state != State::Offline) return;
        if (name == L"key" && size_t(value) < std::size(keys)) {
            gesture = false;
            prefs.key = value;
            registered = alt.bind(win, keys[prefs.key]);
        } else if (name == L"language" && size_t(value) < std::size(languages)) prefs.language = value;
        else if (name == L"device" && size_t(value) < devices.size()) prefs.device = value;
        else if (name == L"hold") prefs.hold = value;
        else if (name == L"insert") prefs.insert = value;
        else if (name == L"sound") prefs.sound = value;
        else if (name == L"soundTheme") {
            if (!sounds.select(size_t(value))) notify(L"无法保存提示音方案。");
            sync();
            return;
        }
        else if (name == L"mini") {
            prefs.mini = value;
            hud.pin(win, kMiniToggle, prefs.mini);
        } else if (name == L"polish") {
            prefs.polish = value;
            launch();
        } else if (name == L"gpu") {
            prefs.gpu = value;
            launch();
        } else return;
        prefs.persist(false);
        sync();
    }

    void correction_error(const std::string& id, const std::string& message) {
        web.send(wide("{\"correctionId\":" + quote(id) + ",\"correctionError\":" + quote(message) + "}"));
    }

    void finish_preview() {
        worker.join();
        change(State::Ready);
        auto text = extract_json_string_field(previewResponse, "text");
        if (text.empty() || previewResponse.find("\"polish_applied\":true") == std::string::npos) {
            auto status = extract_json_string_field(previewResponse, "polish_status");
            correction_error(previewId, status == "protected" ? "检测到可能改变原意的删改，已保留编辑内容。" :
                             "未获得可用的润色结果，请缩短文本或检查润色服务。编辑内容已保留。");
        } else {
            web.send(wide("{\"correctionId\":" + quote(previewId) + ",\"preview\":" + quote(text) + "}"));
        }
        previewResponse.clear();
        previewId.clear();
    }

    bool add_rule(const std::string& wrong, const std::string& right) {
        std::string rule = wrong + " => " + right;
        // Keep the existing dictionary when an identical mapping was already saved.
        if (("\n" + keywords + "\n").find("\n" + rule + "\n") != std::string::npos) return true;
        if (!keywords.empty()) rule += "\n" + keywords;
        if (wide(rule).size() > 64000) return false;
        auto response = service.metadata(L"/persona", "{\"keywords\":" + quote(rule) + "}");
        if (response.empty()) return false;
        keywords = extract_json_string_field(response, "keywords");
        sync();
        return keywords.find(wrong + " => " + right) != std::string::npos;
    }

    void correct(const std::wstring& cmd) {
        const bool preview = cmd.starts_with(L"repolish:");
        size_t pos = cmd.find(L':') + 1;
        auto field = [&]() {
            const auto end = cmd.find(L':', pos);
            if (end == std::wstring::npos) { pos = cmd.size(); return std::wstring{}; }
            const auto begin = pos;
            pos = end + 1;
            return cmd.substr(begin, end - begin);
        };
        auto id = utf8(field());
        auto fail = [&](const std::string& message) { correction_error(id, message); };
        auto row = std::find_if(history.begin(), history.end(), [&](const auto& r) { return r.id == id; });
        if (row == history.end() || id.empty()) return fail("记录已变化，请重新打开历史记录。");
        if (state != State::Ready && state != State::Offline) return fail("请等当前任务结束后再试。");
        std::wstring remember, wrong, right;
        if (!preview) {
            remember = field();
            wrong = field();
            right = field();
            if (remember != L"0" && remember != L"1") return fail("记忆选项无效。");
            if (!wrong.empty() || !right.empty()) {
                if (state != State::Ready) return fail("词典服务未就绪，请取消加入词典后再保存。");
                auto invalid = [](const std::wstring& word) {
                    return word.empty() || word.size() > 80 || word.find_first_of(L"\t\n\r,，、:→") != std::wstring::npos ||
                           word.find(L"=>") != std::wstring::npos || word.find(L"->") != std::wstring::npos;
                };
                if (invalid(wrong) || invalid(right) || wrong == right) return fail("请检查原词和正确写法。");
            }
        }
        if (cmd.size() - pos > 32000) return fail("每次最多可编辑 32000 个字符。");
        auto text = utf8(cmd.substr(pos));
        if (text.find_first_not_of(" \t\r\n") == std::string::npos) return fail("请先输入文字。");
        if (preview) {
            if (state != State::Ready || polishBackend.empty()) return fail("请先启动自动润色服务。");
            previewId = id;
            change(State::Processing, L"正在重新润色…");
            worker = std::thread([this, input = std::move(text)] {
                previewResponse = service.metadata(L"/repolish", "{\"text\":" + quote(input) + "}");
                PostMessageW(win, kPreviewDone, 0, 0);
            });
            return;
        }

        auto entry = *row;
        entry.corrected = std::move(text);
        entry.remember = remember == L"1";
        if (!save_correction(entry)) return fail("无法保存纠错，请检查本机数据目录和可用空间。");
        bool rule_saved = wrong.empty() || add_rule(utf8(wrong), utf8(right));
        load_history();
        if (!rule_saved) return fail("纠错已保存，但词典没有更新。请检查词典后重试。");
        web.send(wide("{\"correctionId\":" + quote(id) + ",\"saved\":true}"));
    }

    void command(const std::wstring& cmd) {
        if (cmd == L"webview-failed") {
            MessageBoxW(win, L"界面启动失败，请安装或修复 Microsoft Edge WebView2 运行时。", L"Typevoice", MB_ICONERROR);
            EndDialog(win, 6);
            return;
        }
        if (cmd == L"ready") {
            pageReady = true;
            sync();
            load_history();
        } else if (cmd == L"resources") {
            const auto now = GetTickCount64();
            if (!usage.valid() && IsWindowVisible(win) && !IsIconic(win) && now - lastSample >= 1000) {
                lastSample = now;
                // PDH initialization may block. Do not run it on the hotkey or inference thread.
                usage = std::async(std::launch::async, sample_models, service.asr_pid(), service.polish_pid());
            }
        } else if (cmd == L"toggle") toggle();
        else if (cmd == L"cancel") stop(true);
        else if (cmd == L"tray") hide();
        else if (cmd == L"quit") EndDialog(win, 0);
        else if (cmd == L"folder") ShellExecuteW(win, L"open", data_directory().c_str(), nullptr, nullptr, SW_SHOW);
        else if (cmd == L"preview-start" || cmd == L"preview-stop") {
            if (state != State::Recording && !sounds.play(cmd == L"preview-start" ? ID_SOUND_START : ID_SOUND_STOP))
                notify(L"无法播放提示音，请检查音频输出设备。");
        }
        else if (cmd == L"restart" && (state == State::Ready || state == State::Offline)) launch();
        else if (cmd == L"file" && state == State::Ready) choose_file();
        else if (cmd == L"sample" && state == State::Ready) open_audio(program_dir() / L"asr_zh.wav");
        else if (cmd == L"refresh" && state != State::Recording) {
            devices = microphones();
            prefs.device = 0;
            prefs.persist(false);
            sync();
        } else if (cmd.starts_with(L"correct:") || cmd.starts_with(L"repolish:")) {
            correct(cmd);
        } else if (cmd.starts_with(L"copy:")) {
            size_t index = std::wcstoul(cmd.c_str()+5, nullptr, 10);
            if (index < history.size()) notify(copy_text(win, wide(history[index].corrected)) ? L"已复制" : L"剪贴板忙，请重试");
        } else if (cmd.starts_with(L"words:") && state == State::Ready && cmd.size() < 65536) {
            auto request = "{\"keywords\":" + quote(utf8(cmd.substr(6))) + "}";
            auto response = service.metadata(L"/persona", request);
            if (response.empty()) notify(L"词典保存失败，请重试");
            else {
                keywords = extract_json_string_field(response, "keywords");
                notify(L"词典已更新");
                sync();
            }
        } else if (auto split = cmd.find(L':'); split != std::wstring::npos) {
            configure(cmd.substr(0, split), _wtoi(cmd.c_str()+split+1));
        }
    }

    void tray_menu() {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, ID_TRAY, L"打开 Typevoice");
        HMENU audio = CreatePopupMenu();
        for (size_t i = 0; i < devices.size(); ++i)
            AppendMenuW(audio, MF_STRING | (i == size_t(prefs.device) ? MF_CHECKED : 0),
                        ID_MIC_FIRST+i, devices[i].name.c_str());
        AppendMenuW(menu, MF_POPUP | (state == State::Ready ? 0 : MF_GRAYED),
                    reinterpret_cast<UINT_PTR>(audio), L"选择麦克风");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, ID_QUIT, L"退出");
        POINT p{};
        GetCursorPos(&p);
        SetForegroundWindow(win);
        int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, win, nullptr);
        DestroyMenu(menu);
        if (choice == ID_TRAY) ShowWindow(win, SW_RESTORE);
        if (choice == ID_QUIT) EndDialog(win, 0);
        if (choice >= ID_MIC_FIRST) configure(L"device", choice - ID_MIC_FIRST);
    }

    INT_PTR handle(UINT msg, WPARAM w, LPARAM l) {
        if (msg == taskbarCreated && taskbarCreated && !batch()) {
            trayAdded = Shell_NotifyIconW(NIM_ADD, &tray) != FALSE;
            if (!trayAdded) ShowWindow(win, SW_RESTORE);
            return TRUE;
        }
        switch (msg) {
            case WM_WINDOWPOSCHANGING:
                if (batch()) reinterpret_cast<WINDOWPOS*>(l)->flags &= ~SWP_SHOWWINDOW;
                return FALSE;
            case WM_GETMINMAXINFO: {
                auto info = reinterpret_cast<MINMAXINFO*>(l);
                info->ptMinTrackSize = {MulDiv(800, GetDpiForWindow(win), 96), MulDiv(540, GetDpiForWindow(win), 96)};
                break;
            }
            case WM_SIZE: if (w != SIZE_MINIMIZED) web.resize(); break;
            case kServerWarming:
                if (state == State::Loading && service.gpu_process())
                    change(State::Loading, L"GPU 预热中…");
                break;
            case kServerReady:
                if (state == State::Loading && service.ready(static_cast<DWORD>(w), static_cast<int>(l))) ready();
                break;
            case kPreviewDone: if (worker.joinable() && !previewId.empty()) finish_preview(); break;
            case kDone: if (worker.joinable()) finish(); break;
            case kWeb:
                if (!messages.empty()) {
                    auto cmd = std::move(messages.front());
                    messages.pop_front();
                    command(cmd);
                }
                break;
            case kAltPressed:
                gesture = (state == State::Ready || state == State::Recording) && IsWindowEnabled(win);
                if (gesture && prefs.hold) start(true);
                else if (state == State::Loading || state == State::Offline) toggle();
                break;
            case kAltReleased:
                if (gesture) {
                    if (!prefs.hold) toggle();
                    else if (held) stop(false);
                }
                gesture = false;
                break;
            case kAltCancelled:
                gesture = false;
                if (held) stop(true);
                break;
            case kMiniToggle: toggle(); break;
            case WM_HOTKEY: if (w == kCancel) { gesture = false; stop(true); } break;
            case WM_TIMER: if (w == kTimer) tick(); break;
            case WM_COMMAND:
                if (LOWORD(w) == ID_QUIT) EndDialog(win, 0);
                if (LOWORD(w) == ID_SAMPLE) command(L"sample");
                if (LOWORD(w) == IDCANCEL && state == State::Recording) stop(true);
                break;
            case WM_CLOSE: hide(); break;
            case kTray:
                if (l == WM_LBUTTONUP) {
                    ShowWindow(win, SW_RESTORE);
                    SetForegroundWindow(win);
                } else if (l == WM_RBUTTONUP) tray_menu();
                break;
            case WM_DESTROY:
                KillTimer(win, kTimer);
                alt.unbind();
                UnregisterHotKey(win, kCancel);
                if (trayAdded) Shell_NotifyIconW(NIM_DELETE, &tray);
                web.close();
                break;
            default: return FALSE;
        }
        return TRUE;
    }

    static INT_PTR CALLBACK dialog_proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_INITDIALOG) {
            SetWindowLongPtrW(hwnd, DWLP_USER, l);
            reinterpret_cast<Desktop*>(l)->init(hwnd);
            return TRUE;
        }
        auto self = reinterpret_cast<Desktop*>(GetWindowLongPtrW(hwnd, DWLP_USER));
        return self ? self->handle(msg, w, l) : FALSE;
    }

public:
    int run(HINSTANCE instance, int argc, wchar_t** argv) {
        if (argc == 4 && wcscmp(argv[1], L"--transcribe") == 0) {
            batchInput = argv[2];
            batchOutput = argv[3];
            if (fs::exists(batchOutput)) return 4;
        } else if (argc != 1) return 5;
        HANDLE lock = nullptr;
        if (!batch()) {
            lock = CreateMutexW(nullptr, FALSE, L"Local\\Typevoice.Desktop");
            if (!lock || GetLastError() == ERROR_ALREADY_EXISTS) {
                auto existing = FindWindowW(L"#32770", kTitle);
                if (existing) { ShowWindow(existing, SW_RESTORE); SetForegroundWindow(existing); }
                if (lock) CloseHandle(lock);
                return 0;
            }
        }
        int rc = static_cast<int>(DialogBoxParamW(instance, MAKEINTRESOURCEW(ID_MAIN), nullptr, dialog_proc,
                                                  reinterpret_cast<LPARAM>(this)));
        hud.pin(nullptr, 0, false);
        hud.hide();
        mic.stop();
        if (worker.joinable()) {
            service.interrupt();
            worker.join();
        }
        service.stop();
        if (lock) CloseHandle(lock);
        return rc;
    }
};
}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 5;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 6;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
    int rc;
    {
        Desktop app;
        rc = app.run(instance, argc, argv);
    }
    if (token) Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    LocalFree(argv);
    return rc;
}
