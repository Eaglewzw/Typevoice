#pragma once

#include <windows.h>
#include <functional>
#include <memory>
#include <string>

namespace typevoice {

// All calls belong to the UI STA. Queue modal UI work outside onMessage.
class WebHost {
public:
    WebHost() = default;
    ~WebHost();
    WebHost(const WebHost&) = delete;
    WebHost& operator=(const WebHost&) = delete;

    bool start(HWND parent, const std::wstring& html,
               std::function<void(const std::wstring&)> onMessage);
    void send(const std::wstring& json);
    void resize();
    void close();

private:
    struct View;
    std::shared_ptr<View> view_;
};

}  // namespace typevoice
