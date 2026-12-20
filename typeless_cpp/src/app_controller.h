#pragma once

#include "audio_recorder.h"
#include "engine/qwen3_asr_engine.h"
#include "history_dialog.h"
#include "overlay_pill.h"
#include "x11_helper.h"

#include <QAction>
#include <QMenu>
#include <QObject>
#include <QSystemTrayIcon>
#include <QTimer>

#include <atomic>
#include <string>

namespace typeless {

struct AppOptions {
    std::string model_dir = "/home/verser/Python/Qwen3-ASR/Qwen3-ASR-1.7B";
    std::string audio_device;
    std::string language;  // empty = auto
    int max_new_tokens = 256;
    HotkeyChoice hotkey = HotkeyChoice::RightAlt;
    bool toggle_mode = false;
    bool auto_paste = true;
};

class AppController : public QObject {
    Q_OBJECT

public:
    explicit AppController(const AppOptions& options, QObject* parent = nullptr);
    ~AppController() override;

    void start();

private:
    enum class TrayState { Loading, Error, Ready, Listening, Transcribing };

    void setupTray();
    QIcon buildTrayIcon(TrayState state) const;
    void setTrayState(TrayState state, const QString& detail = QString());
    void loadModelAsync();
    void pollHotkey();
    void beginRecording();
    void endRecordingAndTranscribe();
    void onTranscriptionReady(const qwen_asr::EngineResult& result);
    QString hotkeyDisplayName() const;

    AppOptions options_;
    AudioRecorder recorder_;
    qwen_asr::Qwen3AsrEngine engine_;
    X11Helper x11_;
    OverlayPill overlay_;
    HistoryDialog history_;

    QSystemTrayIcon tray_;
    QMenu tray_menu_;
    QAction* status_action_ = nullptr;
    QAction* toggle_record_action_ = nullptr;

    QTimer hotkey_timer_;

    bool prev_key_down_ = false;
    std::atomic<bool> model_ready_{false};
    std::atomic<bool> busy_transcribing_{false};
    QString load_error_;
};

}  // namespace typeless
