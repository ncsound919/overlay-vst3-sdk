#pragma once

// windows.h defines min/max macros that break std::max in any consumer.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wrl.h>
#include <WebView2.h>

#include <memory>

#include "opk/ui_host.h"

namespace opk::win {

inline constexpr int kWebViewDefaultWidth = 720;
inline constexpr int kWebViewDefaultHeight = 480;
inline constexpr int kWebViewMinWidth = 320;
inline constexpr int kWebViewMinHeight = 240;
inline constexpr int kWebViewMaxWidth = 3840;
inline constexpr int kWebViewMaxHeight = 2160;

// Embeds a WebView2 in a child HWND and bridges JSON messages to a UiHost.
// The React bundle is served from memory, never from disk or the network.
//
// WebView2 creation is asynchronous and may outlive this object: the
// destructor cancels it and the pending COM callbacks release the last shared
// state. Shared by the VST3 IPlugView and the CLAP GUI.
class WebView2Host {
  public:
    explicit WebView2Host(opk::UiHost* host) noexcept;
    ~WebView2Host() noexcept;

    WebView2Host(const WebView2Host&) = delete;
    WebView2Host& operator=(const WebView2Host&) = delete;

    bool attach(HWND parent, int width, int height);
    void detach() noexcept;

    void resize(int width, int height) noexcept;
    void setVisible(bool visible) noexcept;
    void focus() noexcept;

    bool attached() const noexcept;

  private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace opk::win
