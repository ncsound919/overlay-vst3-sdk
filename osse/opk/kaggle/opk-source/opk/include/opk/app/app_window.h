#pragma once

#include <memory>
#include <string>

#include "opk/ui_host.h"

namespace opk::app {

struct AppWindowConfig {
    std::string title = "OPK App";
    int width = 1280;
    int height = 800;
    bool resizable = true;
    // React bundle served to the WebView. Empty uses the embedded default.
    std::string uiBundlePath;
};

// Native application window hosting the React UI. The WebView forwards UI
// messages to the opk::UiHost exactly like the plugin adapters do, so the same
// React components work in both contexts.
class AppWindow {
  public:
    virtual ~AppWindow() = default;

    virtual bool open(const AppWindowConfig& config, UiHost& uiHost, std::string* error) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const noexcept = 0;
};

// Platform factory. The app shell links exactly one implementation.
std::unique_ptr<AppWindow> createAppWindow();

} // namespace opk::app
