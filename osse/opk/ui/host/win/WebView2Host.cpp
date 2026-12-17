#include "WebView2Host.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "OpkUiBundle.h"

namespace opk::win {
namespace {

// Meter polling: 30 Hz on the UI thread, never on the audio thread.
constexpr UINT_PTR kMeterTimerId = 1;
constexpr UINT kMeterIntervalMs = 33;

std::wstring widen(const std::string& text)
{
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                        static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        wide.data(), size);
    return wide;
}

std::string narrow(const std::wstring& text)
{
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                        static_cast<int>(text.size()), nullptr, 0,
                                        nullptr, nullptr);
    std::string utf8(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        utf8.data(), size, nullptr, nullptr);
    return utf8;
}

// One COM apartment for the process. Plugins run inside a host that usually
// already initialised STA; this call then returns S_FALSE and changes nothing.
void ensureComInitialized()
{
    static const HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    (void) result;
}

std::wstring userDataFolder()
{
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    std::filesystem::path base =
        (length > 0 && length < MAX_PATH) ? std::filesystem::path(std::wstring(buffer, length))
                                         : std::filesystem::temp_directory_path();
    base /= L"Overlay";
    base /= L"OPK";
    base /= L"WebView2";
    // One profile per process: several DAWs can run OPK plugins at the same
    // time, and sharing a user data folder across browser processes is the
    // reported cause of WebView2 crashes in that scenario.
    base /= std::to_wstring(GetCurrentProcessId());
    std::error_code error;
    std::filesystem::create_directories(base, error);
    return base.wstring();
}

// One environment per process: many controllers share one browser process.
// All calls happen on the UI thread, so no locking is needed.
class EnvironmentProvider {
  public:
    using Callback = std::function<void(HRESULT, ICoreWebView2Environment*)>;

    static EnvironmentProvider& instance()
    {
        static EnvironmentProvider provider;
        return provider;
    }

    void get(Callback callback)
    {
        if (environment_) {
            callback(S_OK, environment_.Get());
            return;
        }
        if (FAILED(result_)) {
            callback(result_, nullptr);
            return;
        }
        pending_.push_back(std::move(callback));
        if (!started_) start();
    }

  private:
    void start()
    {
        started_ = true;
        const std::wstring folder = userDataFolder();
        const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
            nullptr, folder.c_str(), nullptr,
            Microsoft::WRL::Callback<
                ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [this](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                    result_ = result;
                    if (SUCCEEDED(result) && environment) environment_ = environment;
                    auto pending = std::move(pending_);
                    pending_.clear();
                    for (auto& callback : pending) callback(result_, environment_.Get());
                    return S_OK;
                })
                .Get());
        if (FAILED(hr)) {
            result_ = hr;
            auto pending = std::move(pending_);
            pending_.clear();
            for (auto& callback : pending) callback(hr, nullptr);
        }
    }

    Microsoft::WRL::ComPtr<ICoreWebView2Environment> environment_;
    std::vector<Callback> pending_;
    HRESULT result_ = S_OK;
    bool started_ = false;
};

} // namespace

// ---------------------------------------------------------------------------
// Impl: everything WebView2. Kept alive by the async callbacks via shared_ptr.
// ---------------------------------------------------------------------------
struct WebView2Host::Impl {
    explicit Impl(opk::UiHost* uiHost) : host(uiHost) {}

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam,
                                      LPARAM lParam)
    {
        if (message == WM_TIMER && wParam == kMeterTimerId) {
            auto* impl = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
            if (impl) impl->onTimer();
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    bool createChildWindow(HWND parent)
    {
        WNDCLASSEXW windowClass {};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = &Impl::windowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = L"OpkWebView2Host";
        RegisterClassExW(&windowClass); // already registered on the second instance

        child = CreateWindowExW(
            0, L"OpkWebView2Host", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
            0, 0, width, height, parent, nullptr, windowClass.hInstance, nullptr);
        if (!child) return false;

        SetWindowLongPtrW(child, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        return true;
    }

    void resizeWebView() noexcept
    {
        if (child) {
            SetWindowPos(child, nullptr, 0, 0, width, height,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (!controller) return;

        const RECT bounds { 0, 0, width, height };
        controller->put_Bounds(bounds);

        // RasterizationScale lives on Controller3; older runtimes skip it.
        Microsoft::WRL::ComPtr<ICoreWebView2Controller3> controller3;
        if (SUCCEEDED(controller.As(&controller3)) && controller3) {
            const UINT dpi = child ? GetDpiForWindow(child) : 96;
            controller3->put_RasterizationScale(static_cast<double>(dpi) / 96.0);
        }
    }

    void postToUi(const std::string& json)
    {
        if (!webview) return;
        const std::wstring wide = widen(json);
        webview->PostWebMessageAsJson(wide.c_str());
    }

    void pumpRawMessages()
    {
        if (!host || !webview) return;
        std::vector<std::string> messages;
        host->uiPumpRawMessages(messages);
        for (const auto& message : messages) postToUi(message);
    }

    void onTimer()
    {
        if (!uiReady || !host || !webview) return;
        if (host->uiCustomProtocol()) {
            pumpRawMessages();
            return;
        }
        postToUi(host->uiTickMessage());
    }

    void onWebMessage(const std::wstring& message)
    {
        const std::string text = narrow(message);
        if (host && host->uiCustomProtocol()) {
            if (!uiReady) {
                uiReady = true;
                if (child) SetTimer(child, kMeterTimerId, kMeterIntervalMs, nullptr);
            }
            host->uiHandleRawMessage(text);
            // Answer immediately instead of waiting for the next timer tick:
            // UI_READY wants its snapshot before the page finishes mounting.
            pumpRawMessages();
            return;
        }
        const auto parsed = nlohmann::json::parse(text, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) return;

        const std::string type = parsed.value("type", std::string());
        const std::string id = parsed.value("id", std::string());

        if (type == "ui.ready") {
            uiReady = true;
            postToUi(host->uiInitMessage());
            if (child) SetTimer(child, kMeterTimerId, kMeterIntervalMs, nullptr);
        } else if (type == "param.begin") {
            host->uiParamBegin(id);
        } else if (type == "param.set") {
            host->uiParamSet(id, parsed.value("value", 0.0f));
        } else if (type == "param.end") {
            host->uiParamEnd(id);
        } else if (type == "note.on") {
            host->uiNoteOn(parsed.value("note", 60), parsed.value("velocity", 0.8f));
        } else if (type == "note.off") {
            host->uiNoteOff(parsed.value("note", 60));
        } else if (type == "action") {
            host->uiAction(id, parsed.value("payload", std::string()),
                           parsed.value("file", false));
        }
    }

    void onControllerCreated(HRESULT result, ICoreWebView2Controller* created)
    {
        if (cancelled || FAILED(result) || !created) return;

        controller = created;
        if (FAILED(controller->get_CoreWebView2(&webview)) || !webview) return;

        resizeWebView();
        controller->put_IsVisible(TRUE);

        webview->add_WebMessageReceived(
            Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args)
                    -> HRESULT {
                    LPWSTR raw = nullptr;
                    if (SUCCEEDED(args->TryGetWebMessageAsString(&raw)) && raw) {
                        const std::wstring message(raw);
                        CoTaskMemFree(raw);
                        onWebMessage(message);
                    }
                    return S_OK;
                })
                .Get(),
            &messageToken);

        const std::wstring html = widen(opk::ui::bundleHtml());
        // Serve the bundle with NavigateToString gives the document an opaque
        // origin, where localStorage throws a SecurityError. The React UI
        // reads it during mount, so install an in-memory fallback before any
        // page script runs. Real origins keep their real storage.
        static constexpr wchar_t kLocalStorageShim[] =
            L"(function(){try{window.localStorage;return;}catch(e){}"
            L"var s={};var f={"
            L"getItem:function(k){return Object.prototype.hasOwnProperty.call(s,k)?s[k]:null;},"
            L"setItem:function(k,v){s[String(k)]=String(v);},"
            L"removeItem:function(k){delete s[k];},"
            L"clear:function(){s={};},"
            L"key:function(i){var keys=Object.keys(s);return i<keys.length?keys[i]:null;},"
            L"get length(){return Object.keys(s).length;}};"
            L"Object.defineProperty(window,'localStorage',{value:f,configurable:true});})();";
        webview->AddScriptToExecuteOnDocumentCreated(kLocalStorageShim, nullptr);
        webview->NavigateToString(html.c_str());
    }

    void destroyWebView() noexcept
    {
        if (webview && messageToken.value != 0) {
            webview->remove_WebMessageReceived(messageToken);
            messageToken = {};
        }
        if (controller) {
            controller->Close();
            controller.Reset();
        }
        webview.Reset();
        environment.Reset();
    }

    opk::UiHost* host = nullptr;
    HWND child = nullptr;
    int width = kWebViewDefaultWidth;
    int height = kWebViewDefaultHeight;

    Microsoft::WRL::ComPtr<ICoreWebView2Environment> environment;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> webview;
    EventRegistrationToken messageToken {};

    bool cancelled = false;
    bool uiReady = false;
};

// ---------------------------------------------------------------------------
// WebView2Host
// ---------------------------------------------------------------------------
WebView2Host::WebView2Host(opk::UiHost* host) noexcept
    : impl_(std::make_shared<Impl>(host))
{
}

WebView2Host::~WebView2Host() noexcept
{
    detach();
}

bool WebView2Host::attach(HWND parent, int width, int height)
{
    if (!impl_ || !parent) return false;
    if (impl_->child) return true;

    impl_->width = std::max(1, width);
    impl_->height = std::max(1, height);

    ensureComInitialized();
    if (!impl_->createChildWindow(parent)) return false;

    auto impl = impl_;
    EnvironmentProvider::instance().get(
        [impl](HRESULT result, ICoreWebView2Environment* environment) {
            if (FAILED(result) || !environment || impl->cancelled || !impl->child) return;
            impl->environment = environment;
            const HRESULT hr = impl->environment->CreateCoreWebView2Controller(
                impl->child,
                Microsoft::WRL::Callback<
                    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [impl](HRESULT controllerResult,
                           ICoreWebView2Controller* controller) -> HRESULT {
                        impl->onControllerCreated(controllerResult, controller);
                        return S_OK;
                    })
                    .Get());
            (void) hr;
        });
    return true;
}

void WebView2Host::detach() noexcept
{
    if (!impl_) return;
    impl_->cancelled = true;
    impl_->uiReady = false;
    if (impl_->child) KillTimer(impl_->child, kMeterTimerId);
    impl_->destroyWebView();
    if (impl_->child) {
        DestroyWindow(impl_->child);
        impl_->child = nullptr;
    }
}

void WebView2Host::resize(int width, int height) noexcept
{
    if (!impl_) return;
    impl_->width = std::max(1, width);
    impl_->height = std::max(1, height);
    impl_->resizeWebView();
}

void WebView2Host::setVisible(bool visible) noexcept
{
    if (!impl_) return;
    if (impl_->child) ShowWindow(impl_->child, visible ? SW_SHOW : SW_HIDE);
    if (impl_->controller) impl_->controller->put_IsVisible(visible ? TRUE : FALSE);
}

void WebView2Host::focus() noexcept
{
    if (!impl_) return;
    if (impl_->child) SetFocus(impl_->child);
    if (impl_->controller) {
        impl_->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
}

bool WebView2Host::attached() const noexcept
{
    return impl_ && impl_->child != nullptr;
}

} // namespace opk::win
