#include "data_path.h"
#include "../common/history_text.h"
#include "recorder.h"
#include "resource.h"
#include "server_ready.h"
#include "service.h"
#include "wav.h"
#include "../app/typevoice_core.h"

#include <commdlg.h>
#include <shellapi.h>
#include <deque>
#include <fstream>
#include <thread>

namespace {
using namespace typevoice;
namespace fs = std::filesystem;

constexpr UINT kDone = WM_APP + 2;
constexpr UINT kTray = WM_APP + 3;
constexpr UINT kTimer = 1;
constexpr int kTrigger = 1, kCancel = 2;
constexpr wchar_t kTitle[] = L"Typevoice  ·  本地语音输入";
constexpr const char* languages[] = {"", "Chinese", "English", "Cantonese", "Japanese", "Korean"};
constexpr UINT keys[] = {VK_F9, VK_F8, VK_F10};
enum class State { Loading, Ready, Recording, Processing, Offline };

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

    bool insert(const std::wstring& text) const {
        // Never send Enter to a chat or shell. Multiline results can be copied manually.
        if (!window || !focus || text.empty() || text.find_first_of(L"\r\n\t") != std::wstring::npos)
            return false;
        std::vector<INPUT> input;
        input.reserve(2 * text.size());
        for (wchar_t c : text) {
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

class Desktop {
    HWND win = nullptr, hud = nullptr;
    NOTIFYICONDATAW tray{};
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    bool trayAdded = false, registered = false, held = false, background = false, cancelKey = false;
    State state = State::Offline;
    Service service;
    Recorder mic;
    Target target;
    std::vector<Microphone> devices;
    ULONGLONG started = 0, hideAt = 0;
    std::thread worker;
    Transcript result;
    std::deque<std::wstring> history;
    fs::path settings = data_directory() / L"settings.ini";
    fs::path batchInput, batchOutput;

    bool batch() const { return !batchInput.empty(); }
    HWND control(int id) const { return GetDlgItem(win, id); }
    bool checked(int id) const { return IsDlgButtonChecked(win, id) == BST_CHECKED; }
    int selection(int id) const { return static_cast<int>(SendMessageW(control(id), CB_GETCURSEL, 0, 0)); }
    void add(int id, const wchar_t* item) { SendMessageW(control(id), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item)); }
    void select(int id, int index) {
        if (SendMessageW(control(id), CB_SETCURSEL, index, 0) == CB_ERR)
            SendMessageW(control(id), CB_SETCURSEL, 0, 0);
    }

    void status(const std::wstring& text) {
        SetDlgItemTextW(win, ID_STATUS, text.c_str());
        if (batch()) return;
        if (!background && IsWindowVisible(win) && !IsIconic(win)) {
            ShowWindow(hud, SW_HIDE);
            return;
        }
        SetWindowTextW(hud, text.c_str());
        RECT area{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
        int width = MulDiv(420, GetDpiForWindow(win), 96);
        int height = MulDiv(64, GetDpiForWindow(win), 96);
        SetWindowPos(hud, HWND_TOPMOST, (area.left + area.right - width) / 2, area.bottom - height - 32,
                     width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        hideAt = (state == State::Recording || state == State::Processing) ? 0 : GetTickCount64() + 3000;
    }

    void change(State s, const std::wstring& text) {
        state = s;
        bool idle = s == State::Ready;
        EnableWindow(control(ID_RECORD), idle || s == State::Recording);
        SetDlgItemTextW(win, ID_RECORD, s == State::Recording ? L"停止并识别" : L"开始录音");
        EnableWindow(control(ID_SAMPLE), idle);
        for (int id : {ID_WAV, ID_MIC, ID_LANG, ID_KEY, ID_HOLD, ID_INSERT, ID_REFRESH, ID_SOUND})
            EnableWindow(control(id), idle || (id != ID_WAV && s == State::Offline));
        EnableWindow(control(ID_RETRY), s == State::Offline || idle);
        status(text);
        if (batch() && s == State::Offline) EndDialog(win, 1);
    }

    void reload_devices(int index) {
        devices = microphones();
        SendMessageW(control(ID_MIC), CB_RESETCONTENT, 0, 0);
        for (auto& d : devices) add(ID_MIC, d.name.c_str());
        select(ID_MIC, index);
    }

    void bind_key() {
        UnregisterHotKey(win, kTrigger);
        registered = RegisterHotKey(win, kTrigger, MOD_NOREPEAT, keys[selection(ID_KEY)]) != FALSE;
        if (state == State::Ready) status(ready_text());
    }

    std::wstring ready_text() const {
        if (!registered) return L"快捷键已被占用，请换一个键。仍可点击录音。";
        return std::wstring(L"本地模型就绪。") + (checked(ID_HOLD) ? L"按住 " : L"轻按 ")
             + L"F" + std::to_wstring(keys[selection(ID_KEY)] - VK_F1 + 1)
             + (checked(ID_HOLD) ? L" 说话，松开识别。" : L" 开始，再按一次识别。");
    }

    void preferences(bool load) {
        for (int id : {ID_MIC, ID_KEY, ID_LANG, ID_HOLD, ID_INSERT, ID_SOUND}) {
            bool combo = id == ID_MIC || id == ID_KEY || id == ID_LANG;
            auto name = std::to_wstring(id);
            if (load) {
                int value = GetPrivateProfileIntW(L"settings", name.c_str(), id == ID_INSERT || id == ID_SOUND,
                                                   settings.c_str());
                if (combo) select(id, value);
                else CheckDlgButton(win, id, value ? BST_CHECKED : BST_UNCHECKED);
            } else {
                auto value = std::to_wstring(combo ? selection(id) : int(checked(id)));
                WritePrivateProfileStringW(L"settings", name.c_str(), value.c_str(), settings.c_str());
            }
        }
    }

    void launch() {
        started = GetTickCount64();
        change(State::Loading, L"正在加载本地模型…");
        auto error = service.launch(win);
        if (!error.empty()) change(State::Offline, error);
    }

    void show_result(const std::wstring& text) {
        std::wstring display;
        for (wchar_t c : text) {
            if (c == L'\n') display += L'\r';
            display += c;
        }
        SetDlgItemTextW(win, ID_RESULT, display.c_str());
        EnableWindow(control(ID_COPY), !text.empty());
    }

    void load_history() {
        std::ifstream file(data_directory() / L"history.tsv");
        std::deque<std::string> rows;
        std::string row;
        while (std::getline(file, row)) {
            rows.push_front(row);
            if (rows.size() > 50) rows.pop_back();
        }
        history.clear();
        SendDlgItemMessageW(win, ID_HISTORY, CB_RESETCONTENT, 0, 0);
        add(ID_HISTORY, L"最近的识别记录");
        for (auto& line : rows) {
            size_t first = line.find('\t');
            if (first == std::string::npos) continue;
            size_t pos = first;
            for (int i = 0; i < 4 && pos != std::string::npos; ++i) pos = line.find('\t', pos + 1);
            if (pos == std::string::npos) continue;
            auto text = wide(decode_history_text(line.substr(pos + 1, line.find('\t', pos + 1) - pos - 1)));
            auto label = wide(line.substr(first + 1, 19)) + L"   " + text.substr(0, text.find(L'\n'));
            for (auto& c : label) if (c == L'\t') c = L' ';
            add(ID_HISTORY, label.c_str());
            history.push_back(std::move(text));
        }
        select(ID_HISTORY, 0);
        EnableWindow(control(ID_HISTORY), !history.empty());
    }

    void init(HWND dialog) {
        win = dialog;
        std::error_code ec;
        fs::create_directories(data_directory() / L"models", ec);
        if (!batch()) {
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
            hud = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                L"STATIC", L"", WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX,
                0, 0, 0, 0, win, nullptr, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(hud, WM_SETFONT, SendMessageW(win, WM_GETFONT, 0, 0), TRUE);
            reload_devices(0);
            for (auto name : {L"自动识别", L"中文", L"English", L"粤语", L"日本語", L"한국어"}) add(ID_LANG, name);
            for (auto key : {L"F9", L"F8", L"F10"}) add(ID_KEY, key);
            preferences(true);
            bind_key();
            load_history();
            EnableWindow(control(ID_COPY), FALSE);
            ShowWindow(win, SW_SHOW);
        }
        SetTimer(win, kTimer, 80, nullptr);
        launch();
    }

    void recognize(std::vector<int16_t> samples) {
        if (samples.size() < kMinRecordMs * kSampleRate / 1000) {
            change(State::Ready, L"录音太短，请再试一次。");
            if (batch()) EndDialog(win, 2);
            return;
        }
        change(State::Processing, L"正在本地识别…");
        auto lang = batch() ? "" : languages[selection(ID_LANG)];
        worker = std::thread([this, lang, samples = std::move(samples)] {
            result = service.transcribe(samples, lang);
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
        if (!result.error.empty()) {
            change(State::Ready, result.error);
            return;
        }
        std::wstring text = wide(result.text);
        bool sent = target.insert(text);
        show_result(text);
        std::wstring msg = sent ? L"已发送到原窗口" : L"识别完成，可复制结果";
        if (!append_history(result)) msg += L"（历史保存失败）";
        else load_history();
        change(State::Ready, msg + L"  ·  " + std::to_wstring(result.elapsed_ms) + L" ms");
    }

    void start(bool hotkey) {
        if (state != State::Ready || batch() || !IsWindowEnabled(win)) return;
        target = {};
        background = hotkey && GetForegroundWindow() != win;
        if (background && checked(ID_INSERT)) target = Target::current();
        std::wstring error;
        if (!mic.start(devices[selection(ID_MIC)].id, error)) { status(error); return; }
        held = hotkey && checked(ID_HOLD);
        started = GetTickCount64();
        cancelKey = RegisterHotKey(win, kCancel, MOD_NOREPEAT, VK_ESCAPE) != FALSE;
        if (checked(ID_SOUND)) MessageBeep(MB_OK);
        change(State::Recording, L"正在录音…");
    }

    void stop(bool cancel) {
        if (state != State::Recording) return;
        UnregisterHotKey(win, kCancel);
        auto pcm = mic.stop();
        if (checked(ID_SOUND)) MessageBeep(MB_OK);
        if (cancel) change(State::Ready, L"录音已取消");
        else recognize(std::move(pcm));
    }

    void open_audio(fs::path path) {
        target = {};
        background = false;
        std::wstring error;
        std::vector<int16_t> pcm;
        if (read_wav(path, pcm, error)) recognize(std::move(pcm));
        else {
            status(error);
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
        auto now = GetTickCount64();
        if (hideAt && now >= hideAt) {
            hideAt = 0;
            ShowWindow(hud, SW_HIDE);
            background = false;
        }
        if (state == State::Offline || state == State::Processing) return;
        if (!service.running() || (state == State::Loading && now - started > 120000)) {
            if (state == State::Recording) stop(true);
            service.stop();
            change(State::Offline, L"服务未启动，请检查模型、可用内存和 CPU，再重启服务。");
        } else if (state == State::Recording) {
            if (mic.full() || now - started >= kMaxRecordSec * 1000 ||
                (held && !(GetAsyncKeyState(keys[selection(ID_KEY)]) & 0x8000))) {
                stop(false);
            } else {
                status(L"正在录音  " + std::to_wstring((now - started) / 1000) + (cancelKey ? L" 秒  ·  Esc 取消" : L" 秒  ·  Esc 已被占用"));
            }
        }
    }

    void close_to_tray() {
        if (state == State::Recording) stop(true);
        ShowWindow(win, trayAdded ? SW_HIDE : SW_MINIMIZE);
    }

    void command(int id, int code) {
        if (batch()) return;
        if ((id == ID_WAV || id == ID_SAMPLE) && state != State::Ready) return;
        if (id == ID_HISTORY && code == CBN_SELCHANGE) {
            int i = selection(id);
            if (i > 0 && size_t(i) <= history.size()) show_result(history[i - 1]);
            else show_result(wide(result.text));
            return;
        }
        if (code == CBN_SELCHANGE || ((id == ID_HOLD || id == ID_INSERT || id == ID_SOUND) && code == BN_CLICKED)) {
            preferences(false);
            if (id == ID_KEY) bind_key();
            if (id == ID_HOLD && state == State::Ready) status(ready_text());
            return;
        }
        switch (id) {
            case ID_RECORD: state == State::Recording ? stop(false) : start(false); break;
            case IDCANCEL: if (state == State::Recording) stop(true); else close_to_tray(); break;
            case ID_TRAY: close_to_tray(); break;
            case ID_QUIT: EndDialog(win, 0); break;
            case ID_REFRESH: reload_devices(0); preferences(false); break;
            case ID_WAV: choose_file(); break;
            case ID_SAMPLE: open_audio(program_dir() / L"asr_zh.wav"); break;
            case ID_COPY:
                SendDlgItemMessageW(win, ID_RESULT, EM_SETSEL, 0, -1);
                SendDlgItemMessageW(win, ID_RESULT, WM_COPY, 0, 0);
                status(L"已复制识别结果");
                break;
            case ID_DATA: ShellExecuteW(win, L"open", data_directory().c_str(), nullptr, nullptr, SW_SHOW); break;
            case ID_RETRY: if (state == State::Ready || state == State::Offline) launch(); break;
        }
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
            case kServerReady:
                if (state == State::Loading && service.ready(static_cast<DWORD>(w), static_cast<int>(l))) {
                    change(State::Ready, batch() ? L"" : ready_text());
                    if (batch()) open_audio(batchInput);
                }
                break;
            case kDone: if (worker.joinable()) finish(); break;
            case WM_HOTKEY:
                if (w == kCancel) stop(true);
                else if (w == kTrigger) state == State::Recording ? stop(false) : start(true);
                break;
            case WM_TIMER: tick(); break;
            case WM_COMMAND: command(LOWORD(w), HIWORD(w)); break;
            case WM_CLOSE: close_to_tray(); break;
            case kTray:
                if (l == WM_LBUTTONUP) {
                    ShowWindow(win, SW_RESTORE);
                    SetForegroundWindow(win);
                } else if (l == WM_RBUTTONUP) {
                    HMENU menu = CreatePopupMenu();
                    AppendMenuW(menu, MF_STRING, ID_TRAY, L"打开 Typevoice");
                    AppendMenuW(menu, MF_STRING, ID_QUIT, L"退出");
                    POINT p{};
                    GetCursorPos(&p);
                    SetForegroundWindow(win);
                    int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, win, nullptr);
                    DestroyMenu(menu);
                    if (choice == ID_TRAY) ShowWindow(win, SW_RESTORE);
                    if (choice == ID_QUIT) EndDialog(win, 0);
                }
                break;
            case WM_DESTROY:
                KillTimer(win, kTimer);
                UnregisterHotKey(win, kTrigger);
                UnregisterHotKey(win, kCancel);
                if (trayAdded) Shell_NotifyIconW(NIM_DELETE, &tray);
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
    Desktop app;
    int rc = app.run(instance, argc, argv);
    LocalFree(argv);
    return rc;
}
