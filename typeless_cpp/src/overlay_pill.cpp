#include "overlay_pill.h"

#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>

#include <algorithm>
#include <cmath>

namespace typeless {

OverlayPill::OverlayPill(QWidget* parent) : QWidget(parent) {
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
                   Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setFocusPolicy(Qt::NoFocus);

    bars_.fill(0.15f);

    anim_timer_.setInterval(33);  // ~30 FPS smooth animation
    connect(&anim_timer_, &QTimer::timeout, this, [this]() {
        ++anim_tick_;
        if (state_ == State::Listening) {
            const float norm = std::clamp(current_rms_ * 9.5f, 0.08f, 1.0f);
            for (size_t i = 0; i < bars_.size(); ++i) {
                const float phase = 0.5f + 0.5f * std::sin(anim_tick_ * 0.28f + i * 0.72f);
                const float center_weight = 1.0f - 0.35f * std::abs(static_cast<float>(i) - 5.5f) / 5.5f;
                const float target = std::clamp(norm * (0.45f + 0.55f * phase) * center_weight, 0.12f, 1.0f);
                bars_[i] = bars_[i] * 0.55f + target * 0.45f;
            }
        }
        update();
    });

    hide_timer_.setSingleShot(true);
    connect(&hide_timer_, &QTimer::timeout, this, &OverlayPill::hidePill);
}

void OverlayPill::repositionBottomCenter(int width, int height) {
    setFixedSize(width, height);
    QScreen* screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect geo = screen->availableGeometry();
    const int x = geo.x() + (geo.width() - width) / 2;
    const int y = geo.y() + geo.height() - height - 48;
    move(x, y);
}

void OverlayPill::showListening() {
    hide_timer_.stop();
    state_ = State::Listening;
    elapsed_sec_ = 0.0f;
    current_rms_ = 0.0f;
    bars_.fill(0.15f);
    repositionBottomCenter(260, 48);
    show();
    raise();
    anim_timer_.start();
    update();
}

void OverlayPill::updateAudioLevel(float rms, float elapsed_sec) {
    current_rms_ = rms;
    elapsed_sec_ = elapsed_sec;
}

void OverlayPill::showTranscribing() {
    hide_timer_.stop();
    state_ = State::Transcribing;
    message_ = QStringLiteral("Transcribing...");
    repositionBottomCenter(230, 48);
    show();
    raise();
    anim_timer_.start();
    update();
}

void OverlayPill::showDone(const QString& preview_text, double elapsed_ms) {
    anim_timer_.stop();
    state_ = State::Done;
    QString clean = preview_text;
    clean.replace('\n', ' ');
    if (clean.isEmpty()) {
        message_ = QStringLiteral("(No speech detected)");
    } else {
        message_ = QString("%1  (%2 ms)").arg(clean).arg(static_cast<int>(elapsed_ms));
    }
    const int w = std::clamp(120 + static_cast<int>(message_.size()) * 9, 240, 460);
    repositionBottomCenter(w, 48);
    show();
    raise();
    update();
    hide_timer_.start(1800);
}

void OverlayPill::showError(const QString& message) {
    anim_timer_.stop();
    state_ = State::Error;
    message_ = message;
    const int w = std::clamp(100 + static_cast<int>(message_.size()) * 8, 250, 440);
    repositionBottomCenter(w, 48);
    show();
    raise();
    update();
    hide_timer_.start(2600);
}

void OverlayPill::hidePill() {
    anim_timer_.stop();
    hide_timer_.stop();
    state_ = State::Hidden;
    hide();
}

void OverlayPill::paintEvent(QPaintEvent*) {
    if (state_ == State::Hidden) return;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Frosted dark Typeless-style pill background
    QRectF r = rect().adjusted(1.5, 1.5, -1.5, -1.5);
    QPainterPath path;
    path.addRoundedRect(r, r.height() / 2.0, r.height() / 2.0);
    p.fillPath(path, QColor(24, 24, 28, 236));
    p.setPen(QPen(QColor(255, 255, 255, 36), 1.2));
    p.drawPath(path);

    const double cy = r.center().y();

    if (state_ == State::Listening) {
        // Pulsing coral-red recording indicator
        const float pulse = 0.65f + 0.35f * std::sin(anim_tick_ * 0.25f);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(244, 63, 94, static_cast<int>(70 * pulse)));
        p.drawEllipse(QPointF(26, cy), 10.5, 10.5);
        p.setBrush(QColor(244, 63, 94, 255));
        p.drawEllipse(QPointF(26, cy), 5.5, 5.5);

        // Live 12-bar audio waveform
        const double start_x = 50.0;
        const double bar_w = 4.0;
        const double gap = 5.5;
        const double max_h = 24.0;
        p.setBrush(QColor(248, 250, 252, 235));
        for (size_t i = 0; i < bars_.size(); ++i) {
            const double bh = std::max(4.0, bars_[i] * max_h);
            QRectF br(start_x + i * (bar_w + gap), cy - bh / 2.0, bar_w, bh);
            p.drawRoundedRect(br, 2.0, 2.0);
        }

        // Elapsed time on right
        QFont f("Sans", 10, QFont::Medium);
        p.setFont(f);
        p.setPen(QColor(180, 184, 194));
        const QString t_str = QString("%1s").arg(elapsed_sec_, 0, 'f', 1);
        p.drawText(QRectF(width() - 62, 0, 48, height()), Qt::AlignVCenter | Qt::AlignRight, t_str);
    } else if (state_ == State::Transcribing) {
        // Spinning arc indicator
        QPen arc_pen(QColor(96, 165, 250), 2.4, Qt::SolidLine, Qt::RoundCap);
        p.setPen(arc_pen);
        QRectF arc_rect(18, cy - 8, 16, 16);
        const int start_angle = -(anim_tick_ * 14) % 360;
        p.drawArc(arc_rect, start_angle * 16, 230 * 16);

        QFont f("Sans", 10, QFont::Medium);
        p.setFont(f);
        p.setPen(QColor(240, 244, 248));
        p.drawText(QRectF(46, 0, width() - 62, height()), Qt::AlignVCenter | Qt::AlignLeft, message_);
    } else if (state_ == State::Done) {
        // Green check dot
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(34, 197, 94));
        p.drawEllipse(QPointF(24, cy), 5.5, 5.5);

        QFont f("Sans", 10);
        p.setFont(f);
        p.setPen(QColor(240, 244, 248));
        const QFontMetrics fm(f);
        const QString elided = fm.elidedText(message_, Qt::ElideRight, width() - 56);
        p.drawText(QRectF(40, 0, width() - 56, height()), Qt::AlignVCenter | Qt::AlignLeft, elided);
    } else if (state_ == State::Error) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(239, 68, 68));
        p.drawEllipse(QPointF(24, cy), 5.5, 5.5);

        QFont f("Sans", 10);
        p.setFont(f);
        p.setPen(QColor(254, 202, 202));
        const QFontMetrics fm(f);
        const QString elided = fm.elidedText(message_, Qt::ElideRight, width() - 56);
        p.drawText(QRectF(40, 0, width() - 56, height()), Qt::AlignVCenter | Qt::AlignLeft, elided);
    }
}

}  // namespace typeless
