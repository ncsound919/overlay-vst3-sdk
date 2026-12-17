# Real-DAW automation pass (Lemon Studio)

Automates the pass in `docs/DAW-AUTOMATION-PASS.md` through a real DAW:
Lemon Studio's control plane builds a project, its offline renderer writes the
audio, and this tool compares a flat automation against a ramp.

It loads the OPK VST3 bundles straight from `opk/build/msvc-release` through a
generated `plugin_cache.json` in an isolated Lemon user folder, so nothing is
installed system-wide and the real Lemon settings are untouched.

## Run

```powershell
python tools/opk-daw-pass/lemon_pass.py `
  --plugin "KR-106" --param "VCF Cutoff" `
  --json reports/lemon-daw-pass.json
```

Defaults: `lemonstudio.exe` at
`C:\Users\Asus\Lemon-Studio\target\release\lemonstudio.exe` (override with
`--lemon` or `LEMON_STUDIO_EXE`), build tree `opk/build/msvc-release`, 48 kHz,
5 seconds, work files under `%TEMP%\opk-lemon-pass`.

Exit code 0 means the flat and ramp renders are both audible and differ. The
report keeps the host exit codes: Lemon Studio 0.0.1 panics while shutting its
render threads down after a render (also with its own built-in plugins), so its
exit code can be non-zero even when a complete WAV was written. The tool only
accepts that when the WAV parses and the audio checks pass.
