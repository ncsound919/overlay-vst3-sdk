#pragma once

#include "WebView2Host.h"
#include "public.sdk/source/common/pluginview.h"

namespace opk::win {

// VST3 IPlugView over the shared WebView2Host. The React bundle is served
// from memory, never from disk or the network.
class WebView2View final : public Steinberg::CPluginView {
  public:
    explicit WebView2View(opk::UiHost* host) noexcept;
    ~WebView2View() noexcept override;

    //--- IPlugView
    Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString type) override;
    Steinberg::tresult PLUGIN_API attached(void* parent, Steinberg::FIDString type) override;
    Steinberg::tresult PLUGIN_API removed() override;
    Steinberg::tresult PLUGIN_API getSize(Steinberg::ViewRect* size) override;
    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect* newSize) override;
    Steinberg::tresult PLUGIN_API onFocus(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API canResize() override;
    Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect* rect) override;

    OBJ_METHODS(WebView2View, CPluginView)
    REFCOUNT_METHODS(CPluginView)

  private:
    WebView2Host host_;
};

} // namespace opk::win
