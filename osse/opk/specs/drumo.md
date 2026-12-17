# Spec: DrumO

OPK plugin `plugins/drumo`: an old-school 16-pad drum machine / rompler.
DrumO is OPK-native - no JUCE source project was ported (none exists in the
workspace; `C:\Users\Asus\Downloads\pitch o\DrumO` is a junction to this same
directory). The plugin is `opk::Plugin` C++ (engine, parameters, state) with a
React editor served by the OPK WebView2 host through the OPK bridge.

## Adopted engines

- Mic preamp (10 models): `src/drumo/preamp/` copied from
  `plugins/overlay-lo-fi/src/preamp/`, itself re-expressed JUCE-free from
  `E:\VST PLUGINS\VocalPrep\Source\Dsp\Preamp.*`. 4x oversampled halfband
  (`Halfband.h`, adopted from the fleet's JUCE-free dyneq iteration). The local
  `gearbase/AnalogCore.hpp` copy lives in namespace `drumo_analog` to avoid an
  ODR clash with OPK's pinned `third_party/analog/AnalogCore.hpp`.
- Lo-fi drum-bus FX: adapted from Overlay Lo-Fi
  (`E:\VST PLUGINS\Overlay-Lo-Fi\source\overlay_lo-fi\Source\LoFiDsp.h`, vendored
  JUCE-free at `plugins/overlay-lo-fi/src/dsp/`); provenance note in
  `src/drumo/LoFiFx.h`.
- Editor: SuperSynth's hardware UI components (`ui/src/supersynth/`), its
  `index.css` and locally bundled fonts; the parameter model is the shared
  declarative surface (`surface.json`).
- Samples: curated from the author's personal `drums` library (`samples/kits.json`,
  owned) plus the commercial Beat Butcha "Filth Vol.7" FX bank
  (`samples/fx.json`); embedded at build time as chunked raw string literals
  because OPK has no binary-resource mechanism. The drums library is the
  author's own set; the FX pack's redistribution terms must be recorded before
  distribution (see PROVENANCE.md).

## Deviations

- No JUCE: the VST3 entry point is `vst3/DrumoVst3.cpp` on the OPK VST3 adapter.
- The editor is DrumO's own SuperSynth-based React bundle (`UI_BUNDLE`) rather
  than the shared OPK surface; without a WebView the bridge runs a mock so the
  UI previews in a browser.
- Hi-hat choke and FX self-choke live in the DrumO voice pool
  (`src/drumo/DrumEngine.h`), not in the host.
- The pattern/velocity grid is plugin state, not host parameters; it travels in
  the versioned `DRMO` state payload (v7: steps, accents, folders, per-channel
  swing/nudge, embedded user samples; v1-v6 migrate).
- Plugin-owned state has its own undo/redo stack and reports changes to the
  host via `IComponentHandler2::setDirty`; factory presets are built in and
  user presets use the adapter's `.opkpreset` files.
- User samples are resampled band-limited to the host rate when the bank is
  published (also after a host sample-rate change in `prepare`).
- The 16 drum pads and the 8 FX pads can play user one-shots from folders the
  user picks (the chooser is a `file` UI action with the payload `folder`, or
  the remembered FX folder for per-slot picks): WAV files are decoded on the
  message thread and installed as immutable bank generations at an idle
  audio-thread moment. Both folder paths are part of the state.
- The shipped build embeds no FX audio (`-DDRUMO_EMBED_FX=OFF`): the FX slots
  stay labelled and silent until the user loads their own WAVs. Personal builds
  embed the Beat Butcha pack with `-DDRUMO_EMBED_FX=ON`.
