// Factories for platforms (and subsystems) without a native implementation.
// The Windows backends in src/app/win define these themselves; this file only
// fills the gaps so the host library still links elsewhere.

#include "opk/app/app_window.h"
#include "opk/app/audio_device.h"
#include "opk/app/midi_input.h"
#include "opk/app/plugin_host.h"
#include "opk/app/settings_store.h"

namespace opk::app {

#if !defined(_WIN32)
std::unique_ptr<AudioDevice> createAudioDevice() { return nullptr; }
std::unique_ptr<MidiInput> createMidiInput() { return nullptr; }
#endif

// Subsystems whose native backends land in later blueprint steps.
#if !defined(_WIN32) || !defined(_MSC_VER)
// The Windows WebView2 backend (src/app/win/AppWindowWin.cpp) defines this.
std::unique_ptr<AppWindow> createAppWindow() { return nullptr; }
#endif
std::unique_ptr<SettingsStore> createSettingsStore(std::string) { return nullptr; }

} // namespace opk::app
