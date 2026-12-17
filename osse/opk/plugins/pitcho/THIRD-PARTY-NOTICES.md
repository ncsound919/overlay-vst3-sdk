# Third-party notices - PitchO (OPK edition)

PitchO is licensed under the GNU Affero General Public License v3.0 (see `LICENSE`).
This build is the OPK port of the PitchO JUCE plugin. It is built on and bundles
the following third-party components:

## Runtime components

| Component | License | Use |
|-----------|---------|-----|
| OPK framework (https://github.com/Overlay365/opk) | MIT - full text in `licenses/MIT-OPK.txt` | Plugin, parameter, event, meter and WebView2 UI host infrastructure |
| Steinberg VST3 SDK (https://github.com/steinbergmedia/vst3sdk) | MIT (since October 2025) | VST3 adapter only |
| React / ReactDOM (https://react.dev) | MIT - full text in `licenses/MIT-React.txt` | Web UI |
| JetBrains Mono (https://www.jetbrains.com/lp/mono/) | SIL Open Font License 1.1 - full text in `licenses/OFL-1.1-JetBrainsMono.txt` | UI monospace font |
| Microsoft Edge WebView2 runtime | Microsoft OS component | Renders the UI on Windows; not bundled - installed by Microsoft Edge/Windows Update |

## Development-only components (not shipped inside the plugin)

| Component | License |
|-----------|---------|
| TypeScript | Apache-2.0 |
| Vite | MIT |
| esbuild | MIT |
| Rollup | MIT |
| Catch2 | BSL-1.0 |
| nlohmann/json | MIT |

## Source availability

PitchO is licensed under the AGPL-3.0: if you distribute a modified version,
you must make its complete corresponding source available. The source of this
release is the project this notice ships with.
