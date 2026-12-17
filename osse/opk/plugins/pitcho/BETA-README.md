# PitchO 0.1.0 Beta 1 - Windows x64

Real-time pitch shifter and harmonizer for Windows - VST3 plugin with a
React/WebView2 editor. This is the OPK edition: the same DSP and UI as the
JUCE build, running on the OPK plugin framework.

## Install

1. Close your DAW.
2. Copy `PitchO.vst3` to `C:\Program Files\Common Files\VST3\` (or the VST3
   folder your DAW scans).
3. Rescan plugins in your DAW and insert PitchO on an audio track.

## Requirements

- Windows 10 or 11, 64-bit
- A VST3 host (DAW)
- Microsoft Edge WebView2 runtime for the editor - preinstalled on current
  Windows; otherwise install it from
  https://developer.microsoft.com/microsoft-edge/webview2/ . The audio still
  works without it, but the editor shows an install hint instead of the UI.
- Microsoft Visual C++ 2015-2022 Redistributable (x64) - this build links the
  MSVC runtime dynamically. Most DAW machines already have it;
  https://aka.ms/vs/17/release/vc_redist.x64.exe if not.

## First run

The binaries are not code-signed, so Windows SmartScreen may warn:
choose **More info -> Run anyway**.

## Controls

- Drag a knob vertically; hold **Shift** for fine adjustment.
- **Alt-click** or double-click a knob resets it; click the value to type one.
- **Right-click** a control for MIDI learn.
- The A/B button compares two full parameter snapshots; undo/redo live in the
  preset menu.

## Feedback

Please report crashes, lost state or host-specific behaviour together with the
DAW name and version. See `BETA-NOTES.md` for the known limitations.
