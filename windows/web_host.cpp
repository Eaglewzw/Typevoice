#include "web_host.h"
#include "data_path.h"

#include <wrl/client.h>
#include <WebView2.h>
#include <atomic>
#include <utility>

namespace typevoice {
using Microsoft::WRL::ComPtr;
namespace {

// MinGW provides ComPtr but not WRL::Callback. Infer each event's Invoke signature
// from the SDK and use the explicit IID constants supported by both compilers.
template<class T, class A, class B, class F>
ComPtr<T> handler(REFIID iid, HRESULT (STDMETHODCALLTYPE T::*)(A, B), F fn) {
    struct Callback final : T {
        IID id;
        F invoke;
        std::atomic<ULONG> refs{1};

        Callback(REFIID iid, F callback) : id(iid), invoke(std::move(callback)) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** obj) override {
            if (!obj) return E_POINTER;
            *obj = nullptr;
            if (riid != IID_IUnknown && riid != id) return E_NOINTERFACE;
            *obj = static_cast<T*>(this);
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override {
            ULONG remaining = --refs;
            if (!remaining) delete this;
            return remaining;
        }
        HRESULT STDMETHODCALLTYPE Invoke(A a, B b) override {
            try { return invoke(a, b); }
            catch (...) { return E_FAIL; }
        }
    };
    ComPtr<T> result;
    result.Attach(new Callback(iid, std::move(fn)));
    return result;
}

bool local_uri(LPWSTR uri, bool initial_navigation = false) {
    // NavigateToString can expose the document as a data URL during navigation
    // and then report about:blank as the source of its WebMessage events.
    const bool allowed = uri && (wcscmp(uri, L"about:blank") == 0 ||
        (initial_navigation && wcsstr(uri, L"data:text/html;charset=utf-8;base64,") == uri));
    CoTaskMemFree(uri);
    return allowed;
}

}  // namespace

struct WebHost::View : std::enable_shared_from_this<View> {
    HWND parent = nullptr;
    std::wstring html;
    std::function<void(const std::wstring&)> message;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;

    ~View() {
        if (controller) controller->Close();
    }

    void resize() {
        RECT bounds{};
        if (controller && GetClientRect(parent, &bounds)) controller->put_Bounds(bounds);
    }

    bool configure(ICoreWebView2Controller* created) {
        controller = created;
        resize();
        ComPtr<ICoreWebView2Settings> settings;
        ComPtr<ICoreWebView2Settings3> keys;
        if (FAILED(controller->get_CoreWebView2(&web)) ||
            FAILED(web->get_Settings(&settings)) ||
            FAILED(settings->put_AreDefaultContextMenusEnabled(FALSE)) ||
            FAILED(settings->put_AreDevToolsEnabled(FALSE)) ||
            FAILED(settings->put_AreDefaultScriptDialogsEnabled(FALSE)) ||
            FAILED(settings->put_AreHostObjectsAllowed(FALSE)) ||
            FAILED(settings->put_IsStatusBarEnabled(FALSE)) ||
            FAILED(settings->put_IsZoomControlEnabled(FALSE)) ||
            FAILED(settings->QueryInterface(IID_ICoreWebView2Settings3, &keys)) ||
            FAILED(keys->put_AreBrowserAcceleratorKeysEnabled(FALSE))) return false;

        // The only navigable document is our embedded HTML. No external links,
        // drops, iframes, popups, or other origins may access native commands.
        auto navigate = handler(IID_ICoreWebView2NavigationStartingEventHandler,
            &ICoreWebView2NavigationStartingEventHandler::Invoke,
            [first = true](auto*, auto* args) mutable {
                LPWSTR uri = nullptr;
                args->get_Uri(&uri);
                bool allow = local_uri(uri, true) && std::exchange(first, false);
                return args->put_Cancel(!allow);
            });
        auto frame = handler(IID_ICoreWebView2NavigationStartingEventHandler,
            &ICoreWebView2NavigationStartingEventHandler::Invoke,
            [](auto*, auto* args) { return args->put_Cancel(TRUE); });
        auto popup = handler(IID_ICoreWebView2NewWindowRequestedEventHandler,
            &ICoreWebView2NewWindowRequestedEventHandler::Invoke,
            [](auto*, auto* args) { return args->put_Handled(TRUE); });
        auto incoming = handler(IID_ICoreWebView2WebMessageReceivedEventHandler,
            &ICoreWebView2WebMessageReceivedEventHandler::Invoke,
            [weak = weak_from_this()](auto*, auto* args) {
                LPWSTR uri = nullptr;
                args->get_Source(&uri);
                if (!local_uri(uri)) return S_OK;
                LPWSTR value = nullptr;
                if (SUCCEEDED(args->TryGetWebMessageAsString(&value)) && value) {
                    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> text(value, CoTaskMemFree);
                    if (auto view = weak.lock()) view->message(text.get());
                }
                return S_OK;
            });

        // Controller::Close releases the event subscriptions. No handler keeps
        // the view alive while the WebView runtime is starting or shutting down.
        EventRegistrationToken token{};
        if (FAILED(web->add_NavigationStarting(navigate.Get(), &token)) ||
            FAILED(web->add_FrameNavigationStarting(frame.Get(), &token)) ||
            FAILED(web->add_NewWindowRequested(popup.Get(), &token)) ||
            FAILED(web->add_WebMessageReceived(incoming.Get(), &token)) ||
            FAILED(controller->put_IsVisible(TRUE)) ||
            FAILED(web->NavigateToString(html.c_str()))) return false;
        html.clear();
        return true;
    }

    HRESULT create_controller(ICoreWebView2Environment* env) {
        auto created = handler(IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
            &ICoreWebView2CreateCoreWebView2ControllerCompletedHandler::Invoke,
            [weak = weak_from_this()](HRESULT status, ICoreWebView2Controller* controller) {
                if (auto view = weak.lock()) {
                    if (FAILED(status) || !controller || !view->configure(controller))
                        view->message(L"webview-failed");
                } else if (controller) {
                    controller->Close();
                }
                return S_OK;
            });
        return env->CreateCoreWebView2Controller(parent, created.Get());
    }
};

bool WebHost::start(HWND parent, const std::wstring& html,
                    std::function<void(const std::wstring&)> onMessage) {
    close();
    if (!parent || html.empty() || !onMessage) return false;
    view_ = std::make_shared<View>();
    view_->parent = parent;
    view_->html = html;
    view_->message = std::move(onMessage);
    auto created = handler(IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
        &ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler::Invoke,
        [weak = view_->weak_from_this()](HRESULT status, ICoreWebView2Environment* env) {
            if (auto view = weak.lock()) {
                if (FAILED(status) || !env || FAILED(view->create_controller(env)))
                    view->message(L"webview-failed");
            }
            return S_OK;
        });
    const auto folder = data_directory() / L"WebView2";
    if (SUCCEEDED(CreateCoreWebView2EnvironmentWithOptions(nullptr, folder.c_str(), nullptr, created.Get())))
        return true;
    close();
    return false;
}

void WebHost::send(const std::wstring& json) {
    if (view_ && view_->web) view_->web->PostWebMessageAsJson(json.c_str());
}

void WebHost::resize() { if (view_) view_->resize(); }
void WebHost::close() { view_.reset(); }
WebHost::~WebHost() { close(); }

}  // namespace typevoice
