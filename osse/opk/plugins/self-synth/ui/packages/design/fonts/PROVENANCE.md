# Font provenance

Bundled with the UI so the plugin and app make **no runtime network requests**.
Both families are the brand's canonical choices (`brand/typography/typography.md`).

| Family | File | Role | Licence |
|---|---|---|---|
| Plus Jakarta Sans (variable, wght 200–800) | `PlusJakartaSans-variable.ttf` | Body / UI | SIL Open Font License 1.1 (`OFL-PlusJakartaSans.txt`) |
| JetBrains Mono (variable, wght 100–800) | `JetBrainsMono-variable.ttf` | All technical values (seeds, bars, BPM, ids) | SIL Open Font License 1.1 (`OFL-JetBrainsMono.txt`) |

## Source

Pinned to **google/fonts** commit `2fe1e8c6b137fb13041a7cfca6fdcd8a910ea4dc`:

- `ofl/plusjakartasans/PlusJakartaSans[wght].ttf` + `OFL.txt`
- `ofl/jetbrainsmono/JetBrainsMono[wght].ttf` + `OFL.txt`

Fetched 2026-11-03. Variable fonts keep the bundle small (≈363 KB total) while
covering every weight the UI uses. The OFL permits embedding and redistribution;
the licence files travel with the fonts.

No Overlay365 logo files are committed: `brand/README.md` marks the marks as
internal brand assets, not open-source. The endorsed-family lockup is set in type
(`OVERLAY365` → `SELF-SYNTH`).
