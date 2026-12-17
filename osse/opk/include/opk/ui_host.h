#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace opk {

// Implemented by the format adapter and called by the platform WebView host
// on the UI thread. The WebView owns no parameter logic: it forwards gestures
// and asks for the initial state.
class UiHost {
  public:
    virtual ~UiHost() = default;

    // Full init message (JSON) sent when the UI reports ui.ready.
    virtual std::string uiInitMessage() const = 0;

    // Periodic snapshot (JSON) polled by the WebView timer at 30-60 Hz:
    // meters, scope, response and any host parameter changes since the last
    // tick (`changed`), so host automation reaches the UI.
    virtual std::string uiTickMessage() = 0;

    // Gesture lifecycle from the UI. Values are normalised 0..1.
    virtual void uiParamBegin(std::string_view paramId) = 0;
    virtual void uiParamSet(std::string_view paramId, float normalizedValue) = 0;
    virtual void uiParamEnd(std::string_view paramId) = 0;

    // Note input from on-screen keys. Queued to the audio thread.
    virtual void uiNoteOn(int note, float velocity) = 0;
    virtual void uiNoteOff(int note) = 0;

    // Action from the UI (button, file widget or custom panel). wantsFile
    // asks the adapter to show a native file chooser first and forward the
    // chosen path as the payload.
    virtual void uiAction(std::string_view actionId, std::string_view payload,
                          bool wantsFile) = 0;

    // Optional plugin-specific UI protocol. When uiCustomProtocol() is true
    // the WebView host forwards raw page JSON to uiHandleRawMessage() instead
    // of parsing the generic OPK bridge messages, and drains outbound messages
    // through uiPumpRawMessages().
    virtual bool uiCustomProtocol() const { return false; }
    virtual bool uiHandleRawMessage(std::string_view json) {
        (void)json;
        return false;
    }
    virtual void uiPumpRawMessages(std::vector<std::string>& out) { (void)out; }
};

} // namespace opk
