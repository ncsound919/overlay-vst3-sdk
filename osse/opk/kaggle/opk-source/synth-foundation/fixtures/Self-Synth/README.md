# Self-Synth fixtures

Current state: explicit v1/v2 state guard in `setStateInformation`; v2 written by `getStateInformation`.
Capture before upgrade:
- `v1-session.json|xml` (legacy session restore payload)
- `v2-session.json|xml` (current payload)
- `v2-edited-session.json|xml` (non-default macros/master strip/feel/part sounds)

Expected migration: preserve v1->v2 compatibility; add new sound-design controls as additive fields with defaults; never break generative session restore.