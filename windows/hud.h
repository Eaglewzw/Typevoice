#pragma once

#include <windows.h>
#include <array>
#include <string>

namespace typevoice {

class Hud {
public:
    enum class Mode { Recording, Processing, Done, Error, Idle };

    Hud() = default;
    Hud(const Hud&) = delete;
    Hud& operator=(const Hud&) = delete;
    ~Hud();

    void pin(HWND owner, UINT toggleMessage, bool enabled);
    void show(Mode mode, const std::wstring& message = L"");
    void tick(float rms);
    void hide();

private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    void update_input();

    HWND window_ = nullptr;
    HWND owner_ = nullptr;
    UINT toggle_ = 0;
    bool pinned_ = false;
    bool hovering_ = false;
    bool dragging_ = false;
    bool dirty_ = true;
    POINT down_{}, anchor_{}, center_{};
    RECT work_{};
    Mode mode_ = Mode::Recording;
    bool cancelled_ = false;
    ULONGLONG started_ = 0;
    bool visible_ = false;
    bool entering_ = false;
    std::array<float, 7> levels_{};
};

}  // namespace typevoice
