#include "app_controller.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QMetaObject>
#include <QPainter>
#include <QPixmap>

#include <chrono>
#include <iostream>
#include <thread>

namespace typeless {

AppController::AppController(const AppOptions& options, QObject* parent)
    : QObject(parent), options_(options) {
    setupTray();

    hotkey_timer_.setInterval(20);
    connect(&hotkey_timer_, &QTimer::timeout, this, &AppController::pollHotkey);
}

AppController::~AppController() {
    hotkey_timer_.stop();
    recorder_.stop();
}

void AppController::start() {
    tray_.show();
    hotkey_timer_.start();
    loadModelAsync();

    std::cout << "[QwenTypeless] Pure C++/CUDA Engine starting. Model=" << options_.model_dir
              << " Mode=" << (options_.toggle_mode ? "Toggle" : "Hold-to-Talk")
              << " Hotkey=" << hotkeyDisplayName().toStdString()
              << " AutoPaste=" << (options_.auto_paste ? "ON" : "OFF") << std::endl;
}

void AppController::loadModelAsync() {
    setTrayState(TrayState::Loading);
    overlay_.showDone(QStringLiteral("Loading Qwen3-ASR-1.7B (CUDA)..."), 0);

    const std::string model_dir = options_.model_dir;
    const int max_tokens = options_.max_new_tokens;
    std::thread([this, model_dir, max_tokens]() {
        const auto t0 = std::chrono::steady_clock::now();
        std::string err;
        const bool ok = engine_.load(model_dir, err, max_tokens);
        const double load_ms = std::chrono::duration<double, std::milli>(
                                   std::chrono::steady_clock::now() - t0)
                                   .count();
        QMetaObject::invokeMethod(
            this,
            [this, ok, err, load_ms]() {
                if (ok) {
                    model_ready_.store(true);
                    setTrayState(TrayState::Ready);
                    overlay_.showDone(QStringLiteral("Qwen3-ASR CUDA Ready"), load_ms);
                    std::cout << "[QwenTypeless] Qwen3-ASR-1.7B loaded on CUDA in "
                              << load_ms << " ms." << std::endl;
                } else {
                    model_ready_.store(false);
                    load_error_ = QString::fromStdString(err);
                    setTrayState(TrayState::Error, load_error_);
                    overlay_.showError(QStringLiteral("Model load failed: ") + load_error_);
                    std::cerr << "[QwenTypeless] Failed to load model: " << err << std::endl;
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

QString AppController::hotkeyDisplayName() const {
    switch (options_.hotkey) {
        case HotkeyChoice::RightAlt:
            return QStringLiteral("Right Alt");
        case HotkeyChoice::F9:
            return QStringLiteral("F9");
        case HotkeyChoice::F8:
            return QStringLiteral("F8");
        case HotkeyChoice::RightCtrl:
            return QStringLiteral("Right Ctrl");
    }
    return QStringLiteral("Right Alt");
}

QIcon AppController::buildTrayIcon(TrayState state) const {
    QPixmap pix(64, 64);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing, true);

    QColor bg(24, 24, 28);
    QColor fg(244, 244, 245);
    QColor dot(161, 161, 170);
    if (state == TrayState::Ready) {
        dot = QColor(34, 197, 94);
    } else if (state == TrayState::Loading) {
        dot = QColor(250, 204, 21);
    } else if (state == TrayState::Error) {
        dot = QColor(239, 68, 68);
    } else if (state == TrayState::Listening) {
        bg = QColor(225, 29, 72);
        dot = QColor(255, 255, 255);
    } else if (state == TrayState::Transcribing) {
        bg = QColor(37, 99, 235);
        dot = QColor(255, 255, 255);
    }

    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(4, 4, 56, 56, 16, 16);

    // Minimalist microphone silhouette
    p.setBrush(fg);
    p.drawRoundedRect(24, 14, 16, 24, 8, 8);
    p.setPen(QPen(fg, 3.5, Qt::SolidLine, Qt::RoundCap));
    p.setBrush(Qt::NoBrush);
    p.drawArc(18, 22, 28, 22, 180 * 16, 180 * 16);
    p.drawLine(32, 44, 32, 51);
    p.drawLine(24, 51, 40, 51);

    // Status dot in top-right corner
    p.setPen(QPen(bg, 2));
    p.setBrush(dot);
    p.drawEllipse(QPointF(50, 14), 7, 7);

    return QIcon(pix);
}

void AppController::setTrayState(TrayState state, const QString& detail) {
    tray_.setIcon(buildTrayIcon(state));
    if (!status_action_) return;
    switch (state) {
        case TrayState::Loading:
            status_action_->setText(QStringLiteral("Engine: Loading CUDA model..."));
            tray_.setToolTip(QStringLiteral("QwenTypeless — Loading Qwen3-ASR-1.7B..."));
            break;
        case TrayState::Error:
            status_action_->setText(QStringLiteral("Engine: Load Failed"));
            tray_.setToolTip(QStringLiteral("QwenTypeless — ") + detail);
            break;
        case TrayState::Ready:
            status_action_->setText(QString("Engine: CUDA Ready (%1 %2)")
                                        .arg(options_.toggle_mode ? "Tap" : "Hold", hotkeyDisplayName()));
            tray_.setToolTip(QString("QwenTypeless (Pure C++/CUDA) — %1 %2 to dictate")
                                 .arg(options_.toggle_mode ? "Tap" : "Hold", hotkeyDisplayName()));
            break;
        case TrayState::Listening:
            status_action_->setText(QStringLiteral("Status: Listening..."));
            break;
        case TrayState::Transcribing:
            status_action_->setText(QStringLiteral("Status: Transcribing (CUDA)..."));
            break;
    }
}

void AppController::setupTray() {
    status_action_ = tray_menu_.addAction(QStringLiteral("Engine: Initializing..."));
    status_action_->setEnabled(false);

    toggle_record_action_ = tray_menu_.addAction(QStringLiteral("Start / Stop Dictation"));
    connect(toggle_record_action_, &QAction::triggered, this, [this]() {
        if (recorder_.isRecording()) {
            endRecordingAndTranscribe();
        } else {
            beginRecording();
        }
    });

    tray_menu_.addSeparator();

    // Hotkey selector submenu
    QMenu* hotkey_menu = tray_menu_.addMenu(QStringLiteral("Hotkey"));
    auto* hk_group = new QActionGroup(this);
    auto addHk = [&](const QString& label, HotkeyChoice choice) {
        QAction* act = hotkey_menu->addAction(label);
        act->setCheckable(true);
        act->setChecked(options_.hotkey == choice);
        hk_group->addAction(act);
        connect(act, &QAction::triggered, this, [this, choice]() {
            options_.hotkey = choice;
            prev_key_down_ = false;
            setTrayState(model_ready_.load() ? TrayState::Ready : TrayState::Loading);
        });
    };
    addHk(QStringLiteral("Right Alt (Recommended)"), HotkeyChoice::RightAlt);
    addHk(QStringLiteral("F9"), HotkeyChoice::F9);
    addHk(QStringLiteral("F8"), HotkeyChoice::F8);
    addHk(QStringLiteral("Right Ctrl"), HotkeyChoice::RightCtrl);

    QAction* mode_act = tray_menu_.addAction(QStringLiteral("Toggle Mode (Tap instead of Hold)"));
    mode_act->setCheckable(true);
    mode_act->setChecked(options_.toggle_mode);
    connect(mode_act, &QAction::toggled, this, [this](bool checked) {
        options_.toggle_mode = checked;
        setTrayState(model_ready_.load() ? TrayState::Ready : TrayState::Loading);
    });

    QAction* paste_act = tray_menu_.addAction(QStringLiteral("Auto-Paste into Active App"));
    paste_act->setCheckable(true);
    paste_act->setChecked(options_.auto_paste);
    connect(paste_act, &QAction::toggled, this, [this](bool checked) {
        options_.auto_paste = checked;
    });

    // Language submenu
    QMenu* lang_menu = tray_menu_.addMenu(QStringLiteral("Language"));
    auto* lang_group = new QActionGroup(this);
    auto addLang = [&](const QString& label, const std::string& code) {
        QAction* act = lang_menu->addAction(label);
        act->setCheckable(true);
        act->setChecked(options_.language == code);
        lang_group->addAction(act);
        connect(act, &QAction::triggered, this, [this, code]() {
            options_.language = code;
        });
    };
    addLang(QStringLiteral("Auto Detect"), "");
    addLang(QStringLiteral("Chinese"), "Chinese");
    addLang(QStringLiteral("English"), "English");
    addLang(QStringLiteral("Japanese"), "Japanese");

    tray_menu_.addSeparator();

    QAction* hist_act = tray_menu_.addAction(QStringLiteral("Dictation History..."));
    connect(hist_act, &QAction::triggered, this, [this]() {
        history_.show();
        history_.raise();
        history_.activateWindow();
    });

    tray_menu_.addSeparator();
    QAction* quit_act = tray_menu_.addAction(QStringLiteral("Quit"));
    connect(quit_act, &QAction::triggered, qApp, &QApplication::quit);

    tray_.setContextMenu(&tray_menu_);
    connect(&tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) {
            history_.show();
            history_.raise();
            history_.activateWindow();
        }
    });
    setTrayState(TrayState::Loading);
}

void AppController::pollHotkey() {
    if (!x11_.isAvailable()) return;
    const bool down = x11_.isKeyPressed(options_.hotkey);

    if (options_.toggle_mode) {
        if (down && !prev_key_down_) {
            if (recorder_.isRecording()) {
                endRecordingAndTranscribe();
            } else if (!busy_transcribing_.load()) {
                beginRecording();
            }
        }
    } else {
        if (down && !prev_key_down_) {
            if (!recorder_.isRecording() && !busy_transcribing_.load()) {
                beginRecording();
            }
        } else if (!down && prev_key_down_) {
            if (recorder_.isRecording()) {
                endRecordingAndTranscribe();
            }
        }
    }
    prev_key_down_ = down;
}

void AppController::beginRecording() {
    if (!model_ready_.load()) {
        overlay_.showError(load_error_.isEmpty()
                               ? QStringLiteral("Model still loading...")
                               : (QStringLiteral("Model error: ") + load_error_));
        return;
    }
    const bool started = recorder_.start(
        options_.audio_device,
        [this](float rms, float elapsed_sec) {
            QMetaObject::invokeMethod(
                this,
                [this, rms, elapsed_sec]() { overlay_.updateAudioLevel(rms, elapsed_sec); },
                Qt::QueuedConnection);
        });
    if (!started) {
        overlay_.showError(QStringLiteral("Failed to open microphone"));
        return;
    }
    setTrayState(TrayState::Listening);
    overlay_.showListening();
}

void AppController::endRecordingAndTranscribe() {
    std::vector<int16_t> pcm = recorder_.stop();
    const std::string rec_err = recorder_.lastError();
    if (!rec_err.empty()) {
        setTrayState(TrayState::Ready);
        overlay_.showError(QString::fromStdString(rec_err));
        return;
    }

    // Ignore accidental ultra-short taps (< 180 ms)
    constexpr size_t kMinSamples = AudioRecorder::kSampleRate * 180 / 1000;
    if (pcm.size() < kMinSamples) {
        setTrayState(TrayState::Ready);
        overlay_.hidePill();
        return;
    }

    busy_transcribing_.store(true);
    setTrayState(TrayState::Transcribing);
    overlay_.showTranscribing();

    const std::string lang = options_.language;
    std::thread([this, pcm = std::move(pcm), lang]() {
        const qwen_asr::EngineResult res = engine_.transcribe(pcm, AudioRecorder::kSampleRate, lang);
        QMetaObject::invokeMethod(
            this,
            [this, res]() { onTranscriptionReady(res); },
            Qt::QueuedConnection);
    }).detach();
}

void AppController::onTranscriptionReady(const qwen_asr::EngineResult& result) {
    busy_transcribing_.store(false);
    setTrayState(TrayState::Ready);

    if (!result.ok) {
        overlay_.showError(QString::fromStdString(result.error));
        return;
    }

    const QString text = QString::fromStdString(result.text).trimmed();
    if (text.isEmpty()) {
        overlay_.showDone(QString(), result.elapsed_ms);
        return;
    }

    // Put text into X11 clipboard immediately
    QApplication::clipboard()->setText(text, QClipboard::Clipboard);
    QApplication::clipboard()->setText(text, QClipboard::Selection);

    const QString ts = QDateTime::currentDateTime().toString("HH:mm:ss");
    history_.addEntry(ts, QString::fromStdString(result.language), result.elapsed_ms, text);
    overlay_.showDone(text, result.elapsed_ms);

    std::cout << "[" << ts.toStdString() << " | " << result.language
              << " | " << result.audio_sec << "s -> " << result.elapsed_ms << "ms] "
              << result.text << std::endl;

    if (options_.auto_paste && x11_.isAvailable()) {
        // Delay slightly so clipboard ownership settles before XTest sends Ctrl+V
        QTimer::singleShot(55, this, [this]() {
            x11_.sendPaste(false);
        });
    }
}

}  // namespace typeless
