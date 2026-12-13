#pragma once

namespace opk::ui {

// The HTML bundle served by the WebView host. Exactly one bundle library is
// linked into each plugin binary: the shared OPK UI by default, or a
// plugin-specific bundle passed to opk_add_vst3_plugin(UI_BUNDLE ...).
const char* bundleHtml() noexcept;

} // namespace opk::ui
