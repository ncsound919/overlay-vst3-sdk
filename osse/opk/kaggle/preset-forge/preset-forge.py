"""OPK preset forge - Kaggle kernel.

Generates diverse preset banks for the OPK synths (Wavechip, Overlay 80,
Perry Synth) from each plugin's ``params.json`` schema, using a MAP-Elites
archive over perceptual descriptors so a batch covers the sound space instead
of repeating one region.

The `presetforge` package and the plugin sources come from the mounted
`opk-source` dataset. Outputs:

  /kaggle/working/out/banks/<engine>-bank.json
  /kaggle/working/out/report.md
  /kaggle/working/out/summary.md
"""

from __future__ import annotations

import json
import os
import pathlib
import sys
import tarfile
import zipfile

WORK = pathlib.Path(os.environ.get("FORGE_WORK", "/kaggle/working"))
OUT = WORK / "out"
ENGINES = ("wavechip", "overlay80", "perry")


def log(message: str) -> None:
    print(f"[preset-forge] {message}", flush=True)


def dataset_roots() -> list[pathlib.Path]:
    base = pathlib.Path("/kaggle/input")
    if not base.exists():
        return []
    return [p for p in sorted(base.iterdir()) if p.name.startswith("opk-source")]


def materialize_input() -> pathlib.Path:
    """The dataset is uploaded with --dir-mode zip; extract it once."""
    roots = dataset_roots()
    archives: list[pathlib.Path] = []
    for root in roots:
        archives.extend(sorted(root.glob("*.zip")))
        archives.extend(sorted(root.glob("*.tar")))
        archives.extend(sorted(root.glob("*.tar.gz")))
    if not archives:
        return roots[0] if roots else pathlib.Path("/kaggle/input/opk-source")
    target = WORK / "input"
    target.mkdir(parents=True, exist_ok=True)
    for archive in archives:
        log(f"extracting {archive.name}")
        if archive.suffix == ".zip":
            with zipfile.ZipFile(archive) as bundle:
                bundle.extractall(target)
        else:
            with tarfile.open(archive) as bundle:
                bundle.extractall(target)
    return target


def find_source_root() -> pathlib.Path:
    override = os.environ.get("FORGE_SOURCE_ROOT")
    if override:
        root = pathlib.Path(override)
        for opk in (root / "opk", root):
            if (opk / "plugins").is_dir():
                return opk
        raise SystemExit(f"FORGE_SOURCE_ROOT has no opk/plugins: {root}")
    direct = materialize_input()
    candidates = [direct]
    if direct.exists():
        candidates.extend(sorted(direct.glob("*")))
    for candidate in candidates:
        for opk in (candidate / "opk", candidate):
            if (opk / "plugins").is_dir():
                return opk
    base = pathlib.Path("/kaggle/input")
    if base.exists():
        for path in base.rglob("params.json"):
            if path.parent.name in ("wavechip", "overlay-80", "perry-synth"):
                return path.parent.parent.parent
    raise SystemExit("OPK source not found under /kaggle/input/opk-source")


def find_forge_package(opk_root: pathlib.Path) -> pathlib.Path:
    for candidate in (
        opk_root / "kaggle" / "preset-forge",
        opk_root.parent / "kaggle" / "preset-forge",
        pathlib.Path(__file__).resolve().parent,
    ):
        if (candidate / "presetforge" / "__init__.py").exists():
            return candidate
    for path in pathlib.Path("/kaggle/input").rglob("presetforge/__init__.py"):
        return path.parent.parent
    raise SystemExit("presetforge package not found under /kaggle/input/opk-source")


def main() -> int:
    opk_root = find_source_root()
    forge_root = find_forge_package(opk_root)
    sys.path.insert(0, str(forge_root))
    log(f"opk source: {opk_root}")
    log(f"presetforge: {forge_root}")

    from presetforge.catalog import build_catalog, catalog_markdown, catalog_prompt, catalog_to_dict
    from presetforge.forge import ForgeConfig, forge
    from presetforge.report import bank_markdown, summary_markdown

    count = int(os.environ.get("FORGE_COUNT", "64"))
    seed = int(os.environ.get("FORGE_SEED", "20261214"))
    buckets = int(os.environ.get("FORGE_BUCKETS", "4"))
    requested = tuple(
        e.strip() for e in os.environ.get("FORGE_ENGINES", ",".join(ENGINES)).split(",") if e.strip()
    )
    catalog = build_catalog(opk_root)
    wanted = [engine_id for engine_id in requested if engine_id in catalog]

    banks_dir = OUT / "banks"
    banks_dir.mkdir(parents=True, exist_ok=True)
    (OUT / "catalog.json").write_text(json.dumps(catalog_to_dict(catalog), indent=2), encoding="utf-8")
    (OUT / "catalog.md").write_text(catalog_markdown(catalog), encoding="utf-8")
    (OUT / "catalog-prompt.txt").write_text(catalog_prompt(catalog), encoding="utf-8")

    banks = []
    for index, engine_id in enumerate(wanted):
        profile = catalog[engine_id]
        bank = forge(
            profile.schema,
            ForgeConfig(
                engine=engine_id,
                count=count,
                seed=(seed + index * 0x9E3779B1) & 0xFFFFFFFF,
                buckets=buckets,
                style_table=profile.styles,
            ),
        )
        banks.append(bank)
        (banks_dir / f"{engine_id}-bank.json").write_text(
            json.dumps(bank.to_dict(), indent=2), encoding="utf-8"
        )
        log(
            f"{engine_id}: {len(bank.presets)}/{count} presets, "
            f"archive {bank.report['archiveCoverage'] * 100:.1f}%, "
            f"musicality {bank.report['musicality']['mean']:.3f}, "
            f"invalid {bank.report['invalidPresets']}"
        )

    (OUT / "report.md").write_text("\n\n".join(bank_markdown(bank) for bank in banks), encoding="utf-8")
    summary = summary_markdown(banks)
    (OUT / "summary.md").write_text(summary, encoding="utf-8")
    print(summary, flush=True)
    return 0 if all(bank.report["invalidPresets"] == 0 for bank in banks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
