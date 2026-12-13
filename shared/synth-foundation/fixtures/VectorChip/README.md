# VectorChip fixtures (pilot)

Current state: plain APVTS XML; automation state also stored via processor state paths (verify).
Capture before upgrade:
- `legacy-default.xml`
- `legacy-edited.xml` (vector/chip/fuse/fx/automation non-default)
- `legacy-automation.json` or embedded state if automation is separate

Expected migration: preserve all existing param IDs/values; add new macros/mod slots/FX params at defaults.