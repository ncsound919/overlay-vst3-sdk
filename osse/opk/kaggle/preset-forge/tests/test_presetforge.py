from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

OPK_ROOT = Path(__file__).resolve().parents[3]


class SchemaTests(unittest.TestCase):
    def test_loads_all_three_engines(self) -> None:
        from presetforge.schema import load_opk_engines

        engines = load_opk_engines(OPK_ROOT)
        self.assertEqual(set(engines), {"wavechip", "overlay80", "perry"})
        self.assertEqual(len(engines["wavechip"]), 110)
        self.assertEqual(len(engines["overlay80"]), 374)
        self.assertEqual(len(engines["perry"]), 68)

    def test_defaults_are_valid(self) -> None:
        from presetforge.schema import load_opk_engines

        for engine in load_opk_engines(OPK_ROOT).values():
            self.assertEqual(engine.validate(engine.defaults()), [], engine.id)

    def test_normalize_round_trips_with_skew(self) -> None:
        from presetforge.schema import load_engine

        engine = load_engine(OPK_ROOT, "wavechip")
        skewed = [p for p in engine if p.skew not in (0.0, 1.0) and p.kind == "continuous"]
        self.assertTrue(skewed)
        for param in skewed[:20]:
            for position in (0.0, 0.25, 0.5, 0.9, 1.0):
                value = param.denormalize(position)
                self.assertAlmostEqual(param.normalize(value), position, places=3)

    def test_unknown_engine_raises(self) -> None:
        from presetforge.schema import load_engine

        with self.assertRaises(FileNotFoundError):
            load_engine(OPK_ROOT, "nope")

    def test_families_cover_the_core(self) -> None:
        from presetforge.schema import load_engine

        engine = load_engine(OPK_ROOT, "overlay80")
        families = engine.families()
        for expected in ("filter", "envelope", "fx", "modulation", "output"):
            self.assertGreater(families.get(expected, 0), 0, expected)


class RngTests(unittest.TestCase):
    def test_reproducible(self) -> None:
        from presetforge.rng import Rng

        left = [Rng(1234).next() for _ in range(1)]
        right = [Rng(1234).next() for _ in range(1)]
        self.assertEqual(left, right)

    def test_stream_is_stable_and_bounded(self) -> None:
        from presetforge.rng import Rng

        stream = Rng(0xC0FFEE)
        first = [stream.next() for _ in range(50)]
        replay = Rng(0xC0FFEE)
        second = [replay.next() for _ in range(50)]
        self.assertEqual(first, second)

        rng = Rng(0xC0FFEE)
        values = [rng.next() for _ in range(1000)]
        self.assertTrue(all(0.0 <= value < 1.0 for value in values))
        self.assertGreater(len(set(values)), 990)

    def test_fork_is_independent(self) -> None:
        from presetforge.rng import Rng

        parent = Rng(7)
        a = parent.fork(1)
        b = parent.fork(2)
        self.assertNotEqual([a.next() for _ in range(5)], [b.next() for _ in range(5)])


class ArchiveTests(unittest.TestCase):
    def _descriptor(self, **values: float):
        from presetforge.descriptors import ALL_DIMS, Descriptor

        base = {dim: 0.5 for dim in ALL_DIMS}
        base.update(values)
        return Descriptor(base)

    def test_offer_keeps_the_best_per_cell(self) -> None:
        from presetforge.archive import Archive

        archive: Archive[str] = Archive(buckets=4)
        low = self._descriptor(brightness=0.1)
        better = self._descriptor(brightness=0.12)
        self.assertTrue(archive.offer(low, 0.4, "low"))
        self.assertTrue(archive.offer(better, 0.8, "better"))
        self.assertFalse(archive.offer(self._descriptor(brightness=0.11), 0.5, "worse"))
        self.assertEqual(len(archive), 1)

    def test_novelty_drops_as_cells_fill(self) -> None:
        from presetforge.archive import Archive

        archive: Archive[str] = Archive(buckets=4)
        query = self._descriptor(brightness=0.85)
        before = archive.novelty(query)
        archive.offer(self._descriptor(brightness=0.1), 0.5, "a")
        middle = archive.novelty(query)
        archive.offer(self._descriptor(brightness=0.9), 0.5, "b")
        after = archive.novelty(query)
        self.assertLess(middle, before)
        self.assertLess(after, middle)

    def test_coverage_and_axis_coverage(self) -> None:
        from presetforge.archive import Archive

        archive: Archive[str] = Archive(buckets=4)
        archive.offer(self._descriptor(brightness=0.1), 0.5, "a")
        archive.offer(self._descriptor(brightness=0.9), 0.5, "b")
        self.assertAlmostEqual(archive.coverage(), 2 / archive.capacity)
        self.assertEqual(archive.axis_coverage()["brightness"], 2)


class DescriptorTests(unittest.TestCase):
    def test_ranges_and_bass_shape(self) -> None:
        from presetforge.descriptors import ALL_DIMS, describe
        from presetforge.schema import load_engine

        engine = load_engine(OPK_ROOT, "perry")
        values = engine.defaults()
        descriptor = describe(engine, values)
        for dim in ALL_DIMS:
            self.assertGreaterEqual(descriptor[dim], 0.0)
            self.assertLessEqual(descriptor[dim], 1.0)

    def test_default_is_low_complexity(self) -> None:
        from presetforge.descriptors import describe
        from presetforge.schema import load_engine

        engine = load_engine(OPK_ROOT, "wavechip")
        self.assertLess(describe(engine, engine.defaults())["complexity"], 0.1)


class ForgeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        from presetforge.forge import ForgeConfig, forge
        from presetforge.schema import load_engine

        cls.schema = load_engine(OPK_ROOT, "wavechip")
        config = ForgeConfig(engine="wavechip", count=4, seed=42, candidates=4, max_attempts=200)
        cls.bank = forge(cls.schema, config)

    def test_bank_is_complete_and_valid(self) -> None:
        self.assertEqual(len(self.bank.presets), 4)
        for preset in self.bank.presets:
            self.assertEqual(self.schema.validate(preset.params), [], preset.id)

    def test_ids_and_names_are_unique(self) -> None:
        ids = [preset.id for preset in self.bank.presets]
        names = [preset.name for preset in self.bank.presets]
        self.assertEqual(len(set(ids)), len(ids))
        self.assertEqual(len(set(names)), len(names))

    def test_presets_differ(self) -> None:
        first, second = self.bank.presets[0].params, self.bank.presets[1].params
        changed = sum(1 for key in first if first[key] != second[key])
        self.assertGreater(changed, 10)

    def test_deterministic_for_a_seed(self) -> None:
        from presetforge.forge import ForgeConfig, forge

        again = forge(
            self.schema,
            ForgeConfig(engine="wavechip", count=4, seed=42, candidates=4, max_attempts=200),
        )
        self.assertEqual(
            [preset.params for preset in self.bank.presets],
            [preset.params for preset in again.presets],
        )

    def test_different_seed_differs(self) -> None:
        from presetforge.forge import ForgeConfig, forge

        other = forge(
            self.schema,
            ForgeConfig(engine="wavechip", count=4, seed=43, candidates=4, max_attempts=200),
        )
        self.assertNotEqual(self.bank.presets[0].params, other.presets[0].params)

    def test_styles_are_respected(self) -> None:
        from presetforge.forge import ForgeConfig, forge

        bank = forge(
            self.schema,
            ForgeConfig(
                engine="wavechip", count=3, seed=7, candidates=3,
                max_attempts=100, styles=("chip-bass",),
            ),
        )
        self.assertTrue(bank.presets)
        self.assertTrue(all(preset.style == "chip-bass" for preset in bank.presets))

    def test_report_is_populated(self) -> None:
        report = self.bank.report
        self.assertEqual(report["generated"], 4)
        self.assertEqual(report["invalidPresets"], 0)
        self.assertGreater(report["parameterCoverage"]["fraction"], 0.0)
        self.assertEqual(set(report["styles"]) - {s.id for s in self.bank_styles()}, set())

    def bank_styles(self):
        from presetforge.design import styles_for

        return styles_for("wavechip").styles


class NamingTests(unittest.TestCase):
    def test_names_never_repeat(self) -> None:
        from presetforge.design import styles_for
        from presetforge.naming import name_for
        from presetforge.rng import Rng

        style = styles_for("perry").styles[0]
        rng = Rng(99)
        used: set[str] = set()
        names = {name_for("perry", style, rng, used) for _ in range(40)}
        self.assertEqual(len(names), 40)


class CatalogTests(unittest.TestCase):
    def test_catalog_covers_the_fleet(self) -> None:
        from presetforge.catalog import build_catalog

        catalog = build_catalog(OPK_ROOT)
        self.assertGreaterEqual(len(catalog), 30)
        for engine in ("wavechip", "overlay80", "perry"):
            self.assertIn(engine, catalog)
            self.assertEqual(catalog[engine].category, "synth", engine)
            self.assertIn("filter", catalog[engine].capabilities)
        wavechip = catalog["wavechip"]
        self.assertIn("chip", wavechip.capabilities)
        self.assertIn("wavetable", wavechip.capabilities)
        self.assertIn("reverb", wavechip.fx_ids())
        self.assertGreater(len(wavechip.styles.styles), 4)

    def test_effect_instruments_get_unit_styles(self) -> None:
        from presetforge.catalog import build_catalog

        catalog = build_catalog(OPK_ROOT)
        reverb = next(p for p in catalog.values() if "reverb" in p.name.lower())
        self.assertEqual(reverb.category, "effect")
        self.assertIn("reverb", reverb.fx_ids())
        self.assertTrue(any(style.id.startswith("reverb") for style in reverb.styles.styles))

    def test_fuzzy_resolution(self) -> None:
        from presetforge.catalog import build_catalog, resolve_instrument

        catalog = build_catalog(OPK_ROOT)
        self.assertEqual(resolve_instrument(catalog, "overlay 80").engine, "overlay80")
        self.assertEqual(resolve_instrument(catalog, "wavechip").engine, "wavechip")
        self.assertEqual(resolve_instrument(catalog, "Perry").engine, "perry")
        with self.assertRaises(KeyError):
            resolve_instrument(catalog, "no such synth")

    def test_transfer_maps_semantics_not_raw_numbers(self) -> None:
        from presetforge.schema import load_engine
        from presetforge.transfer import transfer

        source = load_engine(OPK_ROOT, "overlay80")
        target = load_engine(OPK_ROOT, "perry")
        values = source.defaults()
        values["synth.a.cutoff"] = 40.0
        values["synth.a.attack"] = 60.0
        values["synth.a.release"] = 70.0
        result = transfer(source, values, target)
        self.assertEqual(target.validate(result.values), [])
        self.assertGreater(result.values["cutoff"], 100)
        self.assertLess(result.values["cutoff"], 3000)
        self.assertGreater(result.values["amp_a"], 0.001)
        self.assertGreater(result.values["amp_r"], result.values["amp_a"])
        self.assertTrue(result.matches)

    def test_brief_parses_into_style_and_bias(self) -> None:
        from presetforge.brief import parse_brief

        brief = parse_brief("warm wide evolving pad")
        self.assertEqual(brief.style_hint, "pad")
        self.assertGreater(brief.bias["width"], 0)
        self.assertGreater(brief.bias["motion"], 0)
        self.assertLess(brief.bias["brightness"], 0)
        self.assertEqual(parse_brief("nothing here").style_hint, None)


class PreferenceTests(unittest.TestCase):
    def test_elo_moves_toward_the_winner(self) -> None:
        from presetforge.preference import Comparison, PreferenceTable

        table = PreferenceTable().run([Comparison("a", "b", "A")])
        self.assertGreater(table.standings["a"].rating, table.standings["b"].rating)
        self.assertAlmostEqual(
            table.standings["a"].rating + table.standings["b"].rating, 2000.0, places=6
        )

    def test_bradley_terry_rewards_the_frequent_winner(self) -> None:
        from presetforge.preference import Comparison, PreferenceTable

        comparisons = (
            [Comparison("a", "b", "A")] * 5
            + [Comparison("a", "c", "A")] * 3
            + [Comparison("b", "c", "B")]
        )
        table = PreferenceTable().run(comparisons)
        self.assertEqual(table.ranked()[0].id, "a")
        self.assertGreater(
            table.standings["a"].bradley_terry, table.standings["c"].bradley_terry
        )

    def test_bank_ranking_selects_heard_parents(self) -> None:
        from presetforge.preference import Comparison, rank_bank, select_parents

        presets = [{"id": "p1"}, {"id": "p2"}, {"id": "p3"}]
        table = rank_bank(presets, [Comparison("p1", "p2", "A"), Comparison("p1", "p3", "A")])
        parents = select_parents(table, 1)
        self.assertEqual(len(parents), 1)
        self.assertEqual(parents[0].id, "p1")
        self.assertEqual(len(table.standings), 3)

    def test_ranking_is_reproducible(self) -> None:
        from presetforge.preference import Comparison, PreferenceTable

        comparisons = [Comparison("a", "b", "A"), Comparison("b", "c", "A")]
        first = PreferenceTable().run(comparisons).to_dict()
        second = PreferenceTable().run(comparisons).to_dict()
        self.assertEqual(first, second)


class RecourseBridgeTests(unittest.TestCase):
    def test_track_becomes_a_forge_brief(self) -> None:
        from presetforge.recourse import brief_from_track, phrase_summary

        track = {
            "style": "ambient",
            "bars": 8,
            "bpm": 90,
            "major": False,
            "chords": [{"rootPc": 0, "quality": "m"}, {"rootPc": 5, "quality": "maj"}],
            "events": [{"pitch": 60}] * 64,
        }
        brief = brief_from_track(track)
        self.assertEqual(brief.style_hint, "texture")
        self.assertGreater(brief.bias["motion"], 0.2)
        self.assertGreater(brief.bias["space"], 0)
        self.assertLess(brief.bias["brightness"], 0)
        self.assertEqual(phrase_summary(track)["chords"], ["0:m", "5:maj"])

    def test_unknown_style_falls_back_to_keys(self) -> None:
        from presetforge.recourse import brief_from_track

        self.assertEqual(brief_from_track({"style": "polka"}).style_hint, "keys")


if __name__ == "__main__":
    unittest.main()
