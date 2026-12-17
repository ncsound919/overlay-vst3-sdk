#!/usr/bin/env python3
"""Local CLI for the preset forge.

Examples:
  python forge.py --opk-root ../../.. --engine all --count 64 --seed 20261214
  python forge.py --engine wavechip --count 32 --styles chip-lead,vector-pad
  python forge.py --engine overlay80 --count 8 --out out --quiet
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from presetforge.brief import parse_brief
from presetforge.catalog import (
    build_catalog,
    build_profile,
    catalog_markdown,
    catalog_prompt,
    catalog_to_dict,
    resolve_instrument,
)
from presetforge.design import EngineStyles
from presetforge.forge import ForgeConfig, forge
from presetforge.report import bank_markdown, summary_markdown
from presetforge.schema import OPK_ENGINE_DIRS, load_engine
from presetforge.transfer import transfer


def _default_opk_root() -> Path:
    # preset-forge lives at <opk>/kaggle/preset-forge
    return HERE.parent.parent


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate diverse OPK presets")
    parser.add_argument("--opk-root", default=str(_default_opk_root()), help="OPK source tree")
    parser.add_argument("--engine", default="all", help=f"all | {', '.join(OPK_ENGINE_DIRS)}")
    parser.add_argument("--instrument", default="", help="any OPK plugin by name (fuzzy), comma separated, or 'all'")
    parser.add_argument("--brief", default="", help="natural-language brief, e.g. 'warm wide evolving pad'")
    parser.add_argument("--recourse-track", default="", help="Recourse composer Track JSON to derive the brief from")
    parser.add_argument("--count", type=int, default=64, help="presets per instrument")
    parser.add_argument("--seed", type=lambda s: int(s, 0), default=0xC0FFEE)
    parser.add_argument("--buckets", type=int, default=4, help="archive buckets per descriptor axis")
    parser.add_argument("--styles", default="", help="comma-separated style ids to restrict to")
    parser.add_argument("--candidates", type=int, default=14, help="candidates scored per archive slot")
    parser.add_argument("--out", default="out", help="output directory")
    parser.add_argument("--catalog", action="store_true", help="write the instrument catalog files")
    parser.add_argument("--list", action="store_true", help="print the instrument catalog and exit")
    parser.add_argument("--transfer-to", default="", help="transfer every generated preset to this instrument")
    parser.add_argument("--transfer-strength", type=float, default=0.85)
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args(argv)

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    opk_root = Path(args.opk_root)

    needs_catalog = bool(args.instrument or args.list or args.transfer_to or args.catalog)
    catalog = build_catalog(opk_root) if needs_catalog else None

    if args.list:
        print(catalog_markdown(catalog or build_catalog(opk_root)))
        return 0
    if args.catalog and catalog is not None:
        (out_dir / "catalog.json").write_text(json.dumps(catalog_to_dict(catalog), indent=2), encoding="utf-8")
        (out_dir / "catalog.md").write_text(catalog_markdown(catalog), encoding="utf-8")
        (out_dir / "catalog-prompt.txt").write_text(catalog_prompt(catalog), encoding="utf-8")

    brief = parse_brief(args.brief) if args.brief.strip() else None
    if args.recourse_track:
        from presetforge.recourse import brief_from_track, phrase_summary
        from presetforge.brief import merge_briefs

        track = json.loads(Path(args.recourse_track).read_text(encoding="utf-8"))
        recourse_brief = brief_from_track(track)
        brief = merge_briefs(brief, recourse_brief) if brief else recourse_brief
        (out_dir / "phrase.json").write_text(
            json.dumps(phrase_summary(track), indent=2), encoding="utf-8"
        )
        if not args.quiet:
            print(f"[recourse] {phrase_summary(track)['style']} -> {brief.describe()}")

    if args.instrument:
        if catalog is None:
            catalog = build_catalog(opk_root)
        queries = [q.strip() for q in args.instrument.split(",") if q.strip()]
        if queries == ["all"]:
            profiles = list(catalog.values())
        else:
            profiles = [resolve_instrument(catalog, query) for query in queries]
    else:
        wanted = list(OPK_ENGINE_DIRS) if args.engine == "all" else [args.engine]
        profiles = [build_profile(load_engine(opk_root, engine_id), engine_id) for engine_id in wanted]

    styles_filter = tuple(s.strip() for s in args.styles.split(",") if s.strip())
    banks = []
    transfers = []
    for index, profile in enumerate(profiles):
        style_table = profile.styles
        if brief and brief.style_hint:
            matching = [style for style in style_table.styles if style.archetype == brief.style_hint]
            if matching:
                style_table = EngineStyles(profile.engine, tuple(matching))
        bank = forge(
            profile.schema,
            ForgeConfig(
                engine=profile.engine,
                count=args.count,
                seed=(args.seed + index * 0x9E3779B1) & 0xFFFFFFFF,
                buckets=args.buckets,
                candidates=args.candidates,
                styles=styles_filter,
                trait_bias=brief.bias if brief else {},
                style_table=style_table,
            ),
        )
        banks.append(bank)
        path = out_dir / f"{profile.engine}-bank.json"
        path.write_text(json.dumps(bank.to_dict(), indent=2), encoding="utf-8")
        (out_dir / f"{profile.engine}-bank.md").write_text(bank_markdown(bank), encoding="utf-8")
        if not args.quiet:
            report = bank.report
            print(
                f"[{profile.engine}] {report['generated']}/{report['requested']} presets, "
                f"archive {report['archiveCoverage'] * 100:.1f}%, "
                f"musicality {report['musicality']['mean']:.3f}, "
                f"novelty {report['novelty']['mean']:.3f}, "
                f"invalid {report['invalidPresets']} -> {path}"
            )

        if args.transfer_to:
            if catalog is None:
                catalog = build_catalog(opk_root)
            target = resolve_instrument(catalog, args.transfer_to)
            payload = {
                "schemaVersion": 1,
                "format": "opk.preset.transfer",
                "source": profile.engine,
                "target": target.engine,
                "strength": args.transfer_strength,
                "presets": [
                    {
                        "name": preset.name,
                        "style": preset.style,
                        **transfer(
                            profile.schema,
                            preset.params,
                            target.schema,
                            strength=args.transfer_strength,
                        ).to_dict(),
                    }
                    for preset in bank.presets
                ],
            }
            transfers.append(payload)
            transfer_path = out_dir / f"{profile.engine}-to-{target.engine}-transfer.json"
            transfer_path.write_text(json.dumps(payload, indent=2), encoding="utf-8")
            if not args.quiet:
                print(f"[{profile.engine} -> {target.engine}] {len(payload['presets'])} presets -> {transfer_path}")

    if len(banks) > 1:
        (out_dir / "summary.md").write_text(summary_markdown(banks), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
