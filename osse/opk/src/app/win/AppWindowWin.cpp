// Native application window for OPK standalone apps (Windows).
//
// A plain Win32 top-level window that owns the shared WebView2 UI host. The
// React bundle is served from memory by opk::win::WebView2Host, and UI
// messages reach the app's opk::UiHost exactly like in the VST3/CLAP adapters,
// so the same surface renders in both contexts.
//
// The window runs on the calling thread's message loop; the app owns the loop
// (GetMessage/DispatchMessage) and calls close() or lets the user close it.

#include "opk/app/app_window.h"

#include <windows.h>

#include <memory>
#include <string>

#include "WebView2Host.h"

namespace opk::app {
namespace {

std::wstring toWide(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

constexpr wchar_t kWindowClass[] = L"OpkAppWindow";

class AppWindowWin final : public AppWindow {
  public:
    ~AppWindowWin() override { close(); }

    bool open(const AppWindowConfig& config, UiHost& uiHost, std::string* error) override {
        if (window_ != nullptr) return true;

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &AppWindowWin::windowProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kWindowClass;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW, wide
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        RegisterClassExW(&wc); // Already registered on a second window: fine.

        RECT rect{0, 0, config.width, config.height};
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

        const std::wstring title = toWide(config.title);
        window_ = CreateWindowExW(0, kWindowClass, title.c_str(), WS_OVERLAPPEDWINDOW,
                                  CW_USEDEFAULT, CW_USEDEFAULT,
                                  rect.right - rect.left, rect.bottom - rect.top,
                                  nullptr, nullptr, wc.hInstance, this);
        if (window_ == nullptr) {
            if (error != nullptr) *error = "could not create the app window";
            return false;
        }

        host_ = std::make_unique<opk::win::WebView2Host>(&uiHost);
        ShowWindow(window_, SW_SHOW);
        UpdateWindow(window_);

        if (!host_->attach(window_, config.width, config.height)) {
            if (error != nullptr) *error = "could not attach the WebView2 UI";
            close();
            return false;
        }
        return true;
    }

    void close() override {
        if (host_ != nullptr) {
            host_->detach();
            host_.reset();
        }
        if (window_ != nullptr) {
            HWND window = window_;
            window_ = nullptr; // WM_DESTROY must not recurse through close()
            DestroyWindow(window);
        }
    }

    bool isOpen() const noexcept override { return window_ != nullptr; }

  private:
    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<AppWindowWin*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self != nullptr) {
            switch (message) {
                case WM_SIZE:
                    if (self->host_ != nullptr) self->host_->resize(LOWORD(lParam), HIWORD(lParam));
                    return 0;
                case WM_SETFOCUS:
                    if (self->host_ != nullptr) self->host_->focus();
                    break;
                case WM_CLOSE:
                    self->close();
                    return 0;
                case WM_DESTROY:
                    PostQuitMessage(0);
                    return 0;
                default:
                    break;
            }
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    HWND window_ = nullptr;
    std::unique_ptr<opk::win::WebView2Host> host_;
};

} // namespace

std::unique_ptr<AppWindow> createAppWindow() { return std::make_unique<AppWindowWin>(); }

} // namespace opk::app
