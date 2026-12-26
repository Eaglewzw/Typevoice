#include "hud.h"

#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace typevoice {
namespace {

using namespace Gdiplus;
constexpr float width = 396, height = 88;
const Color blue(37, 99, 235);
const Color slate(100, 116, 139);

void capsule(Graphics& g, RectF r, Color color, bool outline = false) {
    GraphicsPath path;
    path.AddArc(r.X, r.Y, r.Height, r.Height, 90, 180);
    path.AddArc(r.GetRight() - r.Height, r.Y, r.Height, r.Height, 270, 180);
    path.CloseFigure();
    SolidBrush brush(color);
    g.FillPath(&brush, &path);
    if (outline) {
        Pen border(Color(226, 232, 240), 1.f);
        g.DrawPath(&border, &path);
    }
}

void paint(Graphics& g, Hud::Mode mode, const std::wstring& message,
           const std::array<float, 12>& levels, float elapsed, bool hover = false) {
    g.SetPageUnit(UnitPixel);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    Font font(L"Microsoft YaHei UI", 14.f, FontStyleRegular, UnitPixel);
    StringFormat format;
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetLineAlignment(StringAlignmentCenter);

    const bool idle = mode == Hud::Mode::Idle;
    const bool recording = mode == Hud::Mode::Recording;
    RectF bounds;
    g.MeasureString(message.c_str(), -1, &font, PointF(), &format, &bounds);
    const float w = idle ? 88.f : recording ? 276.f : std::clamp(std::ceil(bounds.Width) + 64.f, 116.f, width - 36.f);
    const float h = idle ? 36.f : recording ? 48.f : 40.f;
    const float x = std::floor((width - w) / 2) + .5f, cy = 40.5f;
    const float y = cy - h / 2;

    // Feather the shadow on a premultiplied alpha surface, leaving the corners transparent.
    for (int i = 13; i > 0; --i) {
        float d = static_cast<float>(i);
        capsule(g, RectF(x - d, y - d + 5, w + 2*d, h + 2*d), Color((15 - i) / 3, 15, 23, 42));
    }
    capsule(g, RectF(x, y, w, h), idle && hover ? Color(239, 246, 255) : Color(255, 255, 255), true);

    if (idle) {
        // Compact idle action: microphone and a static waveform, never a fake meter.
        const float mx = x + 23;
        capsule(g, RectF(mx-3.5f, cy-9, 7, 12), blue);
        Pen pen(blue, 1.7f);
        pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawArc(&pen, mx-6.5f, cy-7, 13.f, 13.f, 0.f, 180.f);
        g.DrawLine(&pen, mx, cy+6, mx, cy+9);
        g.DrawLine(&pen, mx-3, cy+9, mx+3, cy+9);
        pen.SetWidth(2.5f);
        constexpr float bars[] = {2, 4, 7, 3, 6, 4, 2};
        for (int i = 0; i < 7; ++i) {
            const float bx = x + 41 + 5*i;
            pen.SetColor(Color(static_cast<BYTE>(80 + bars[i]*24), 37, 99, 235));
            g.DrawLine(&pen, bx, cy-bars[i], bx, cy+bars[i]);
        }
        return;
    }

    const float cx = x + 24;
    SolidBrush label(Color(15, 23, 42));
    g.DrawString(message.c_str(), -1, &font, RectF(x + 39, y, recording ? 55.f : w - 55, h),
                 &format, &label);
    if (recording) {
        const float pulse = .5f + .5f * std::sin(elapsed * 5.2f);
        const float r = 7 + 2 * pulse;
        SolidBrush halo(Color(static_cast<BYTE>(48 - 27*pulse), 239, 68, 68));
        SolidBrush red(Color(239, 68, 68));
        g.FillEllipse(&halo, cx-r, cy-r, 2*r, 2*r);
        g.FillEllipse(&red, cx-4.5f, cy-4.5f, 9.f, 9.f);

        const int sec = static_cast<int>(elapsed);
        wchar_t time[16];
        std::swprintf(time, 16, L"%02d:%02d", sec / 60, sec % 60);
        Font mono(L"Consolas", 14.f, FontStyleRegular, UnitPixel);
        SolidBrush gray(slate);
        g.DrawString(time, -1, &mono, RectF(x + 94, y, 62.f, h), &format, &gray);

        Pen bar(blue, 2.5f);
        bar.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        for (size_t i = 0; i < levels.size(); ++i) {
            const float weight = 1.f - .5f * std::abs((float(i)-5.5f)/5.5f);
            const float amplitude = weight * levels[i];
            const float half = 1.5f + amplitude * 10.5f;
            const float bx = x + 186 + 6 * float(i);
            bar.SetColor(Color(static_cast<BYTE>(75 + 180 * amplitude), 37, 99, 235));
            g.DrawLine(&bar, bx, cy-half, bx, cy+half);
        }
    } else if (mode == Hud::Mode::Processing) {
        Pen arc(Color(49, 37, 99, 235), 2.f);
        g.DrawEllipse(&arc, cx-6, cy-6, 12.f, 12.f);
        arc.SetColor(blue);
        arc.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawArc(&arc, cx-6, cy-6, 12.f, 12.f, elapsed*410.f, 150.f);
    } else {
        const bool error = mode == Hud::Mode::Error;
        const bool cancel = message.find(L"取消") != std::wstring::npos;
        const Color color = error ? Color(217, 119, 6) : cancel ? slate : Color(5, 150, 105);
        SolidBrush tint(Color(30, color.GetR(), color.GetG(), color.GetB()));
        g.FillEllipse(&tint, cx-9, cy-9, 18.f, 18.f);
        Pen pen(color, 2.f);
        pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        if (error) {
            g.DrawLine(&pen, cx, cy-4, cx, cy+.5f);
            g.DrawLine(&pen, cx, cy+3.5f, cx, cy+4);
        } else if (cancel) {
            g.DrawLine(&pen, cx-3, cy-3, cx+3, cy+3);
            g.DrawLine(&pen, cx-3, cy+3, cx+3, cy-3);
        } else {
            g.DrawLine(&pen, cx-4, cy, cx-1, cy+3);
            g.DrawLine(&pen, cx-1, cy+3, cx+4, cy-3);
        }
    }
}

}  // namespace

Hud::~Hud() {
    if (window_) DestroyWindow(window_);
}

void Hud::pin(HWND owner, UINT toggleMessage, bool enabled) {
    owner_ = owner;
    toggle_ = toggleMessage;
    pinned_ = enabled;
    if (enabled && !visible_) show(Mode::Idle);
    else if (!enabled && mode_ != Mode::Recording) hide();
    else if (window_) update_input();
}

void Hud::update_input() {
    if (GetCapture() == window_) ReleaseCapture();
    LONG_PTR style = GetWindowLongPtrW(window_, GWL_EXSTYLE);
    bool interactive = pinned_ && mode_ != Mode::Processing;
    SetWindowLongPtrW(window_, GWL_EXSTYLE, interactive ? style & ~WS_EX_TRANSPARENT
                                                      : style | WS_EX_TRANSPARENT);
}

LRESULT CALLBACK Hud::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<Hud*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_LBUTTONDOWN:
            GetCursorPos(&self->down_);
            self->anchor_ = self->center_;
            self->dragging_ = false;
            SetCapture(hwnd);
            return 0;
        case WM_MOUSEMOVE:
            if (!self->hovering_) {
                TRACKMOUSEEVENT e{sizeof(e), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&e);
                self->hovering_ = self->dirty_ = true;
            }
            if (GetCapture() == hwnd && (wp & MK_LBUTTON)) {
                POINT cursor{};
                GetCursorPos(&cursor);
                LONG dx = cursor.x - self->down_.x, dy = cursor.y - self->down_.y;
                if (self->dragging_ || std::abs(dx) + std::abs(dy) > 5) {
                    self->dragging_ = self->dirty_ = true;
                    self->center_ = {self->anchor_.x + dx, self->anchor_.y + dy};
                }
            }
            return 0;
        case WM_MOUSELEAVE:
            self->hovering_ = false;
            self->dirty_ = true;
            return 0;
        case WM_LBUTTONUP:
            if (GetCapture() == hwnd) {
                ReleaseCapture();
                if (self->pinned_ && !self->dragging_ && self->mode_ != Mode::Processing)
                    PostMessageW(self->owner_, self->toggle_, 0, 0);
            }
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            self->dirty_ = true;
            return 0;
        case WM_CLOSE: return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Hud::show(Mode mode, const std::wstring& message) {
    // In the default mode the overlay is strictly a live microphone indicator.
    // File import, startup, cancellation and transcription must not bring it back.
    if (!pinned_ && mode != Mode::Recording) return hide();
    if (!visible_) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &info)) return;
        work_ = info.rcWork;
        // No owner: minimizing the main window must never hide an active recording.
        if (!window_) {
            WNDCLASSW cls{};
            cls.lpfnWndProc = proc;
            cls.hInstance = GetModuleHandleW(nullptr);
            cls.hCursor = LoadCursorW(nullptr, IDC_HAND);
            cls.lpszClassName = L"Typevoice.Hud";
            if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
            window_ = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                                      WS_EX_LAYERED | WS_EX_TRANSPARENT, cls.lpszClassName, L"Typevoice HUD",
                                      WS_POPUP, work_.left, work_.top, 1, 1, nullptr, nullptr,
                                      cls.hInstance, this);
            if (!window_) return;
        }
        SetWindowPos(window_, HWND_TOPMOST, work_.left, work_.top, 1, 1, SWP_NOACTIVATE);
        center_ = {(work_.left + work_.right) / 2, work_.bottom - MulDiv(80, GetDpiForWindow(window_), 96)};
    }
    mode_ = mode;
    dirty_ = true;
    update_input();
    message_ = message;
    if (message_.empty()) {
        switch (mode) {
            case Mode::Idle: break;
            case Mode::Recording: message_ = L"录音中"; break;
            case Mode::Processing: message_ = L"识别中"; break;
            case Mode::Done: message_ = L"已输入"; break;
            case Mode::Error: message_ = L"识别失败"; break;
        }
    }
    levels_.fill(0);
    started_ = GetTickCount64();
    entering_ = !visible_;
    visible_ = true;
    tick(0);
    ShowWindow(window_, SW_SHOWNOACTIVATE);
}

void Hud::hide() {
    if (pinned_) return show(Mode::Idle);
    visible_ = false;
    if (window_) ShowWindow(window_, SW_HIDE);
}

void Hud::tick(float rms) {
    if (!visible_) return;
    const auto ms = GetTickCount64() - started_;
    const unsigned duration = mode_ == Mode::Done ? 1300 : mode_ == Mode::Error ? 2400 : 0;
    if (duration && ms >= duration) return hide();
    if (mode_ == Mode::Idle && !dirty_ && !entering_) return;
    dirty_ = false;
    if (ms >= 110) entering_ = false;
    if (mode_ == Mode::Recording) {
        std::move(levels_.begin()+1, levels_.end(), levels_.begin());
        levels_.back() = std::pow(std::clamp(15.f * rms, 0.f, 1.f), .72f);
    }

    const float opacity = !pinned_ && duration && ms > duration - 170 ? float(duration-ms)/170.f :
                          entering_ && ms < 110 ? .25f + .75f * float(ms)/110.f : 1.f;
    const float dpi = GetDpiForWindow(window_) / 96.f;
    SIZE size{std::lround(width*dpi), std::lround(height*dpi)};
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromPoint(center_, MONITOR_DEFAULTTONEAREST), &monitor))
        work_ = monitor.rcWork;
    // Leave room for the full recording pill when the idle button is dragged to an edge.
    const LONG mx = (std::min)((work_.right - work_.left) / 2, std::lround(148*dpi));
    const LONG my = (std::min)((work_.bottom - work_.top) / 2, std::lround(32*dpi));
    center_.x = std::clamp(center_.x, work_.left + mx, work_.right - mx);
    center_.y = std::clamp(center_.y, work_.top + my, work_.bottom - my);
    POINT origin{center_.x - size.cx / 2, center_.y - std::lround(40*dpi)};
    POINT source{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, static_cast<BYTE>(opacity * 255), AC_SRC_ALPHA};

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size.cx;
    info.bmiHeader.biHeight = -size.cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    void* pixels = nullptr;
    HBITMAP dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (dib) {
        HGDIOBJ old = SelectObject(dc, dib);
        {
            Gdiplus::Bitmap surface(size.cx, size.cy, size.cx*4, PixelFormat32bppPARGB,
                                    static_cast<BYTE*>(pixels));
            Gdiplus::Graphics g(&surface);
            g.Clear(Gdiplus::Color(0, 0, 0, 0));
            g.ScaleTransform(dpi, dpi);
            paint(g, mode_, message_, levels_, float(ms) / 1000.f, hovering_);
        }
        UpdateLayeredWindow(window_, nullptr, &origin, &size, dc, &source, 0, &blend, ULW_ALPHA);
        SelectObject(dc, old);
        DeleteObject(dib);
    }
    DeleteDC(dc);
}

}  // namespace typevoice
