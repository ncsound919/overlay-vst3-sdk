# SuperComp dynamics engine (adopted)

Pinned copy of the JUCE-free DSP library from
`C:\Users\Asus\Downloads\SuperComp\src\dsp` (namespace `supercomp::dsp`).

- Upstream: the user's SuperComp compressor project.
- Copied: 2026-12-11.
- Modified: nothing. The files are byte copies of upstream; the strip links
  them as a static library (`overlay_strip_supercomp`).

The strip drives the models from `OverlayChannelStripPlugin.h`; calibration
profiles are the neutral defaults (empty trims) until a calibration bundle is
wired.
