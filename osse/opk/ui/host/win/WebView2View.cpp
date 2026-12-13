#include "WebView2View.h"

#include <algorithm>
#include <cstring>

namespace opk::win {

WebView2View::WebView2View(opk::UiHost* host) noexcept
    : host_(host)
{
    rect.left = 0;
    rect.top = 0;
    rect.right = kWebViewDefaultWidth;
    rect.bottom = kWebViewDefaultHeight;
}

WebView2View::~WebView2View() noexcept = default;

Steinberg::tresult PLUGIN_API
WebView2View::isPlatformTypeSupported(Steinberg::FIDString type)
{
    return (type && std::strcmp(type, Steinberg::kPlatformTypeHWND) == 0)
               ? Steinberg::kResultTrue
               : Steinberg::kResultFalse;
}

Steinberg::tresult PLUGIN_API
WebView2View::attached(void* parent, Steinberg::FIDString type)
{
    if (!parent || !type) return Steinberg::kResultFalse;
    if (std::strcmp(type, Steinberg::kPlatformTypeHWND) != 0) return Steinberg::kResultFalse;
    if (host_.attached()) return Steinberg::kResultOk;

    if (rect.right <= rect.left || rect.bottom <= rect.top) {
        rect.right = kWebViewDefaultWidth;
        rect.bottom = kWebViewDefaultHeight;
    }
    if (!host_.attach(static_cast<HWND>(parent), rect.getWidth(), rect.getHeight())) {
        return Steinberg::kResultFalse;
    }

    systemWindow = parent;
    attachedToParent();
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API WebView2View::removed()
{
    host_.detach();
    systemWindow = nullptr;
    removedFromParent();
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API WebView2View::getSize(Steinberg::ViewRect* size)
{
    if (!size) return Steinberg::kInvalidArgument;
    if (rect.right <= rect.left || rect.bottom <= rect.top) {
        rect.right = kWebViewDefaultWidth;
        rect.bottom = kWebViewDefaultHeight;
    }
    *size = rect;
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API WebView2View::onSize(Steinberg::ViewRect* newSize)
{
    if (!newSize) return Steinberg::kInvalidArgument;
    rect = *newSize;
    host_.resize(rect.getWidth(), rect.getHeight());
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API WebView2View::onFocus(Steinberg::TBool state)
{
    if (state) host_.focus();
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API WebView2View::canResize()
{
    return Steinberg::kResultTrue;
}

Steinberg::tresult PLUGIN_API WebView2View::checkSizeConstraint(Steinberg::ViewRect* size)
{
    if (!size) return Steinberg::kInvalidArgument;
    const Steinberg::int32 width =
        std::clamp(size->getWidth(), kWebViewMinWidth, kWebViewMaxWidth);
    const Steinberg::int32 height =
        std::clamp(size->getHeight(), kWebViewMinHeight, kWebViewMaxHeight);
    size->right = size->left + width;
    size->bottom = size->top + height;
    return Steinberg::kResultTrue;
}

} // namespace opk::win
