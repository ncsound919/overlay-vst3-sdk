# Ambios fixtures

Current state: plain APVTS XML via `getStateInformation/setStateInformation`.
Capture before upgrade:
- `legacy-default.xml`
- `legacy-edited.xml` (non-default layers/LFO/pad/macro routes)

Expected migration: wrap with explicit schema version; preserve all existing ParamModCore param values.