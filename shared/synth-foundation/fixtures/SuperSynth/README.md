# SuperSynth fixtures

Capture before P2 param additions:
- `v1-wrapper-default.xml` - full `SUPERSYNTH_STATE` wrapper (version=1) with default APVTS + engine states.
- `v1-wrapper-edited.xml` - non-default macros/engine/program.
- `legacy-apvts.xml` - plain APVTS XML (backward-compat path in `setStateInformation`).

Expected migration: load all, preserve known params/engine states, add new params at defaults, save as current schema.