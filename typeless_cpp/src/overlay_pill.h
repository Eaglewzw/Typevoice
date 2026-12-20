#pragma once

#include <QString>
#include <QTimer>
#include <QWidget>

#include <array>

namespace typeless {

class OverlayPill : public QWidget {
    Q_OBJECT

public:
    enum class State {
        Hidden,
        Listening,
        Transcribing,
        Done,
        Error,
    };

    explicit OverlayPill(QWidget* parent = nullptr);

    void showListening();
    void updateAudioLevel(float rms, float elapsed_sec);
    void showTranscribing();
    void showDone(const QString& preview_text, double elapsed_ms);
    void showError(const QString& message);
    void hidePill();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void repositionBottomCenter(int width, int height);

    State state_ = State::Hidden;
    QString message_;
    float elapsed_sec_ = 0.0f;
    float current_rms_ = 0.0f;
    int anim_tick_ = 0;
    std::array<float, 12> bars_{};
    QTimer anim_timer_;
    QTimer hide_timer_;
};

}  // namespace typeless
