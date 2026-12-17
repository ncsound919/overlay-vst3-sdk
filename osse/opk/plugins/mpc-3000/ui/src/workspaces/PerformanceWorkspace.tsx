import { useEffect, useMemo, useRef, useState } from 'react';
import { ChevronLeft, ChevronRight } from 'lucide-react';
import { LcdCanvas } from '../components/machine/LcdCanvas';
import { PadGrid } from '../components/pads/PadGrid';
import { ParamKnob } from '../components/controls/Knob';
import { Show, ShowAny } from '../components/layout/Visibility';
import { TimingCorrect } from '../components/sequencer/TimingCorrect';
import { StepGrid } from '../components/sequencer/StepGrid';
import { PadGroovePop } from '../components/sequencer/PadGroovePop';
import { SongRowActions, type SongSessionOpts } from '../components/sequencer/SongRowActions';
import { applyGrooveDelta, applyGrooveDeltaAll, clampGroove, nudgeBeatsToTicks, nudgeTicksToBeats, NUDGE_RANGE_BEATS, PAD_GROOVE_DEFAULT, TICKS_PER_BEAT, type PadGroove } from '../lib/padGroove';
import { sessionSummaryFor, sessionTakeInfo } from '../lib/sessionTakes';
import { allPadSounds, lastPadSound, savePadSound, setPendingBrowserQuery, soundSearchHint } from '../lib/padSoundMemory';
import { resolveMixerChannelId } from '../lib/routing';
import {
  buildChopRows,
  buildPadRows,
  buildSongRows,
  grooveKey,
  stepRowMode,
  type StepRowMode,
  type StepRowTarget,
} from '../lib/stepRows';
import { ParamFader } from '../components/controls/Fader';
import { engineActions } from '../hooks/useEngine';
import { padLabel } from '../lib/pads';
import { clamp } from '../lib/format';
import { padNoteName } from '../lib/notes';
import { bankOffset } from '../lib/pads';
import { toggleStepNote } from '../lib/steps';
import { getState, useEngineState } from '../state/store';
import { denormalise, PAD_PARAM_DEFS, padParamId, PARAM_BY_ID, type PadFilterType } from '../types/protocol';

const SOFT_KEYS = ['F1', 'F2', 'F3', 'F4', 'F5', 'F6'];

/**
 * Role of the step sequencer. One grid, three sources: drum pads, the loaded
 * sample's chops, or programs + VST instruments (FL-style channel rack).
 */
const STEP_ROW_ROLES: { id: StepRowMode; label: string; hint: string }[] = [
  { id: 'pads', label: 'PADS', hint: 'Drum program: one row per pad sound' },
  { id: 'chops', label: 'CHOPS', hint: 'Loaded sample: one row per chop, plays like the pads' },
  { id: 'song', label: 'SONG', hint: 'Programs and VST instruments as rows — build song patterns' },
];

const ROW_ROLE_KEY = 'mpc-step-rows';

function uid(): string { return `s-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 7)}`; }

function useKnobSize(ref: React.RefObject<HTMLElement | null>) {
  const [size, setSize] = useState(44);

  useEffect(() => {
    const element = ref.current;
    if (!element) return;
    const observer = new ResizeObserver((entries) => {
      const width = entries[0]?.contentRect.width ?? 0;
      setSize(width >= 660 ? 56 : width >= 520 ? 50 : width >= 420 ? 44 : 40);
    });
    observer.observe(element);
    return () => observer.disconnect();
  }, [ref]);

  return size;
}

export function PerformanceWorkspace() {
  const selectedPad = useEngineState((s) => s.selectedPad);
  const pads = useEngineState((s) => s.pads);
  const bank = useEngineState((s) => s.project.bank);
  const sample = useEngineState((s) => s.sample);
  const slices = useEngineState((s) => s.slices);
  const programMode = useEngineState((s) => s.project.programMode);
  const transposeNorm = useEngineState((s) => s.params['program.transpose'] ?? 0);
  const perf = useEngineState((s) => s.performance);
  const patterns = useEngineState((s) => s.sequencer.patterns);
  const sessionPlayerResult = useEngineState((s) => s.sessionPlayerResult);
  const selectedPatternId = useEngineState((s) => s.sequencer.selectedPatternId);
  const transport = useEngineState((s) => s.transport);
  const queuedPatternId = transport.queuedPatternId;

  // Hand in hand with the pads: the step grid writes into the same active
  // pattern the pads play, so tapping a step and tapping a pad are two doors
  // into one groove (FL rack + MPC pads, one pattern).
  const activePattern = useMemo(() =>
    patterns.find((p) => p.id === (transport.activePatternId ?? selectedPatternId)) ?? patterns[0],
  [patterns, transport.activePatternId, selectedPatternId]);
  const activeIsDrum = (activePattern?.laneKind ?? 'drum') === 'drum';
  const stepLengthBeats = activePattern?.lengthBeats ?? 16;
  const selectedWithinBank = selectedPad - bankOffset(bank);
  const pluginHosted = useEngineState((s) => s.pluginHost.hosted);

  // WHAT the step rows are: pad sounds (drum program), chops (sliced
  // sample), or programs + VST instruments (song mode). The transport still
  // suggests a default (song play mode → song rows, slices present → chops),
  // but the PADS / CHOPS / SONG keys above the grid win once the user picks
  // one — shifting the sequencer's role is one click, no setup.
  const autoRowMode = stepRowMode(transport.playMode, slices.length);
  const [rowModeChoice, setRowModeChoice] = useState<StepRowMode | null>(() => {
    try {
      const stored = localStorage.getItem(ROW_ROLE_KEY);
      return stored === 'pads' || stored === 'chops' || stored === 'song' ? stored : null;
    } catch {
      return null;
    }
  });
  const rowMode = rowModeChoice ?? autoRowMode;
  const chooseRowMode = (next: StepRowMode) => {
    setRowModeChoice(next);
    try { localStorage.setItem(ROW_ROLE_KEY, next); } catch { /* prefs are optional */ }
  };
  const instruments = useMemo(
    () => pluginHosted.filter((h) => h.role === 'instrument'),
    [pluginHosted],
  );
  const padNames = useMemo(() => {
    const all = allPadSounds();
    const map: Record<number, string> = {};
    for (const [key, ref] of Object.entries(all)) map[Number(key)] = ref.name;
    return map;
  }, [pads, bank]);
  const focusPadInBank = clamp(selectedWithinBank, 0, 15);
  const rows: StepRowTarget[] = useMemo(() => {
    if (rowMode === 'chops') return buildChopRows(bank, slices, sample?.sampleRate ?? null);
    if (rowMode === 'song') {
      return buildSongRows({ patterns, instruments, focusPadInBank, focusPadAbs: selectedPad });
    }
    return buildPadRows(bank, pads, padNames);
  }, [rowMode, bank, pads, padNames, slices, sample, patterns, instruments, focusPadInBank, selectedPad]);
  const rowsByPitch = useMemo(() => new Map(rows.map((r) => [r.gridPitch, r])), [rows]);
  // Reflect pad activity in the grid: a row lights whenever its pad is held or
  // still ringing, so pad hits, step auditions, MIDI and playback all show up.
  const soundingPitches = useMemo(() => {
    const sounding = new Set<number>();
    for (const row of rows) {
      if (row.kind === 'program' || row.soundPad == null) continue;
      const padState = pads[row.soundPad];
      if (padState && (padState.active || padState.voices > 0)) sounding.add(row.gridPitch);
    }
    return sounding;
  }, [pads, rows]);
  const patternIds = useMemo(() => patterns.map((p) => p.id), [patterns]);
  const targetOf = (gridPitch: number) => rowsByPitch.get(gridPitch);
  // Highlight the selected pad's row (pads/chops) or the active pattern's
  // row (song programs).
  const activePitch = rowMode === 'song'
    ? rows.find((r) => r.patternId != null && r.patternId === (transport.activePatternId ?? selectedPatternId))?.gridPitch
    : (selectedWithinBank >= 0 && selectedWithinBank < 16 ? selectedWithinBank : undefined);

  // Step-tap audition: on = tapping a step also triggers the pad;
  // off = silent step entry for programming without sound.
  const [audition, setAudition] = useState(() => {
    try { return localStorage.getItem('mpc-audition-fx') !== '0'; } catch { return true; }
  });
  const setAuditionPersist = (on: boolean) => {
    setAudition(on);
    try { localStorage.setItem('mpc-audition-fx', on ? '1' : '0'); } catch { /* ignore */ }
  };

  const auditionTarget = (target: StepRowTarget) => {
    // Chops preview straight from the sample: no bake needed to hear them.
    if (target.auditionSlice != null) {
      engineActions.auditionSlice(target.auditionSlice);
      return;
    }
    if (target.auditionPad != null) {
      engineActions.triggerPad(target.auditionPad, 100);
      return;
    }
    if (target.auditionNote) {
      const { note, channelId } = target.auditionNote;
      engineActions.synthNote(note, 100, true, channelId);
      window.setTimeout(() => engineActions.synthNote(note, 0, false, channelId), 120);
    }
  };

  /**
   * Resolve which pattern a row's steps write into (own or active). Null when
   * the row has nowhere to write: shared-lane rows need the active drum
   * pattern (pads/chops/unbound instruments on a melodic pattern can't).
   */
  const resolveRow = (gridPitch: number) => {
    const target = targetOf(gridPitch);
    if (!target) return null;
    if (!target.patternId && !activeIsDrum) return null;
    const patternId = target.patternId ?? activePattern?.id ?? null;
    if (!patternId) return null;
    const pattern = target.patternId
      ? patterns.find((p) => p.id === target.patternId) ?? null
      : activePattern;
    if (!pattern) return null;
    return { target, pattern, patternId };
  };

  const toggleStep = (gridPitch: number, startBeat: number) => {
    const r = resolveRow(gridPitch);
    if (!r) return;
    const { notes: next, added } = toggleStepNote(r.pattern.notes, r.target.notePitch, startBeat, uid);
    engineActions.setPatternNotes(r.patternId, next);
    // Hear it the moment it lands, like tapping the pad itself.
    if (added && audition) auditionTarget(r.target);
  };

  // Per-row groove popup: swing + nudge, applied as reversible deltas so the
  // knobs can be dragged live without compounding. Keyed per pattern lane.
  const [groovePitch, setGroovePitch] = useState<number | null>(null);
  const [grooves, setGrooves] = useState<Record<string, PadGroove>>({});
  const changeGroove = (gridPitch: number, next: PadGroove) => {
    const r = resolveRow(gridPitch);
    if (!r) return;
    // Hosted instrument rows hide the groove knobs (bare audition menu):
    // block keyboard nudges from editing the shared drum lane behind them.
    if (r.target.hostInstanceId != null) return;
    const key = grooveKey(r.target.patternId, gridPitch);
    const prev = grooves[key] ?? PAD_GROOVE_DEFAULT;
    // Keep the stored groove inside the same range the popup offers.
    const clamped = clampGroove(next);
    setGrooves((g) => ({ ...g, [key]: clamped }));
    // Program rows span pitches: swing/nudge the whole program, not one lane.
    const shifted = r.target.patternId
      ? applyGrooveDeltaAll(r.pattern.notes, prev, clamped)
      : applyGrooveDelta(r.pattern.notes, r.target.notePitch, prev, clamped);
    if (shifted !== r.pattern.notes) engineActions.setPatternNotes(r.patternId, shifted);
  };
  const eraseRow = (gridPitch: number) => {
    const r = resolveRow(gridPitch);
    if (!r) return;
    // Same guard as changeGroove: the bare instrument menu hides Erase row.
    if (r.target.hostInstanceId != null) return;
    engineActions.setPatternNotes(r.patternId, r.pattern.notes.filter((n) => n.pitch !== r.target.notePitch));
  };
  const auditionRow = (gridPitch: number) => {
    const target = targetOf(gridPitch);
    if (target) auditionTarget(target);
  };
  const goToBrowserForRow = (gridPitch: number) => {
    const target = targetOf(gridPitch);
    const absPad = target?.soundPad;
    if (absPad == null) return;
    const last = lastPadSound(absPad);
    if (last) setPendingBrowserQuery(soundSearchHint(last));
    setGroovePitch(null);
    engineActions.selectPad(absPad);
    engineActions.selectWorkspace('browser');
  };
  const dropSampleOnRow = (gridPitch: number, paths: string[]) => {
    const first = paths[0];
    const absPad = targetOf(gridPitch)?.soundPad;
    if (!first || absPad == null) return;
    engineActions.selectPad(absPad);
    engineActions.importSampleToPad(first, absPad);
    const name = first.split(/[\\/]/).pop() || first;
    savePadSound(absPad, { name, path: first });
  };
  const reloadLastForRow = (gridPitch: number) => {
    const absPad = targetOf(gridPitch)?.soundPad;
    if (absPad == null) return;
    const last = lastPadSound(absPad);
    if (!last) return;
    engineActions.selectPad(absPad);
    engineActions.importSampleToPad(last.path, absPad);
  };
  /** Song mini-menu: duplicate a program without leaving Perform. */
  const duplicateRowPattern = (patternId: string) => {
    const pat = patterns.find((p) => p.id === patternId);
    if (!pat) return;
    const stamp = Date.now().toString(36);
    const id = `pat-${stamp}`;
    engineActions.upsertPattern({
      ...pat,
      id,
      name: `${pat.name} Copy`,
      notes: pat.notes.map((nn, i) => ({ ...nn, id: `n-${stamp}-${i}` })),
    });
    engineActions.selectPattern(id);
    setGroovePitch(null);
  };
  /** Song mini-menu: session-musician generate / take from a program row. */
  const runRowSession = (sourceId: string, opts: SongSessionOpts) => {
    const info = sessionTakeInfo(patternIds, sourceId);
    const srcPat = patterns.find((p) => p.id === sourceId);
    const generatedId = opts.take ? info.nextTakeId : info.base;
    engineActions.applySessionPlayer({
      generatedPatternId: generatedId,
      sourcePatternId: info.baseSrc,
      styleId: opts.styleId,
      seed: opts.take ? opts.seed + info.maxN + 1 : opts.seed,
      role: opts.role,
      registerMin: 48,
      registerMax: 84,
      velocity: 96,
      progressionLengthBeats: srcPat?.lengthBeats ?? 16,
    });
    // Close the loop: the fresh lane appears in the grid and becomes active.
    engineActions.selectPattern(generatedId);
  };
  /** Song mini-menu: comp the latest take into its generated lane. */
  const promoteRowTake = (sourceId: string) => {
    const info = sessionTakeInfo(patternIds, sourceId);
    if (!info.latestTakeId) return;
    engineActions.promoteGeneratedTake(info.latestTakeId, info.base);
    engineActions.selectPattern(info.base);
  };
  /** Song instrument rows skip the menu: click opens the VST editor. */
  const openInstrumentEditor = (instanceId: string) => {
    engineActions.setVst3Editor(instanceId, true);
    engineActions.selectWorkspace('fx');
  };
  const openFxForRow = (gridPitch: number) => {
    const routeId = targetOf(gridPitch)?.routeChannelId;
    setGroovePitch(null);
    if (routeId) {
      const resolved = resolveMixerChannelId(routeId, getState().mixer);
      if (resolved) engineActions.selectMixerChannel(resolved);
    }
    engineActions.selectWorkspace('fx');
  };

  // Song program rows read their own pattern's lane; shared-lane rows read
  // the active pattern like before.
  const getRowNotes = (gridPitch: number) => resolveRow(gridPitch)?.pattern.notes ?? [];
  const notePitchFor = (gridPitch: number) => targetOf(gridPitch)?.notePitch ?? gridPitch;

  // Song filter: long take lists stay legible without leaving Perform.
  const [songFilter, setSongFilter] = useState('');
  const visibleRows = useMemo(() => {
    if (rowMode !== 'song') return rows;
    const q = songFilter.trim().toLowerCase();
    if (!q) return rows;
    return rows.filter((r) => r.label.toLowerCase().includes(q));
  }, [rows, rowMode, songFilter]);
  const visiblePitches = useMemo(() => visibleRows.map((r) => r.gridPitch), [visibleRows]);

  const stepsSubtitle = rowMode === 'song'
    ? `Song · ${rows.length} program${rows.length === 1 ? '' : 's'}`
    : rowMode === 'chops'
      ? slices.length > 0
        ? `${sample?.name ?? 'sample'} · ${slices.length} chop${slices.length === 1 ? '' : 's'} → pads ${bank}`
        : 'no chops — detect slices in the Editor'
      : activePattern ? `${activePattern.name} · ${stepLengthBeats}b · 16ths` : 'no pattern';
  const canShowGrid = visibleRows.length > 0 && (rowMode === 'song' ? true : !!(activePattern && activeIsDrum));

  // Keyboard-first grid: Left/Right nudge the open row (±1 tick, Shift ±10),
  // Up/Down walk the menu across rows, Enter auditions the open row.
  // (Arrows, not N: discoverable, no Alt-negative, no menu conflicts.)
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight' && e.key !== 'ArrowUp' && e.key !== 'ArrowDown' && e.key !== 'Enter') return;
      const t = e.target as HTMLElement | null;
      if (t && (t.tagName === 'INPUT' || t.tagName === 'TEXTAREA' || t.tagName === 'SELECT' || t.isContentEditable)) return;
      if (e.key === 'Enter' && t && t.tagName === 'BUTTON') return;
      if ((e.key === 'ArrowUp' || e.key === 'ArrowDown') && visiblePitches.length > 0) {
        e.preventDefault();
        const idx = groovePitch == null ? -1 : visiblePitches.indexOf(groovePitch);
        const next = e.key === 'ArrowDown'
          ? visiblePitches[(idx + 1 + visiblePitches.length) % visiblePitches.length]
          : visiblePitches[(idx - 1 + visiblePitches.length) % visiblePitches.length];
        setGroovePitch(next);
        return;
      }
      if (groovePitch === null) return;
      if (e.key === 'Enter') {
        e.preventDefault();
        auditionRow(groovePitch);
        return;
      }
      if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight') return;
      e.preventDefault();
      const delta = (e.key === 'ArrowRight' ? 1 : -1) * (e.shiftKey ? 10 : 1);
      const pitch = groovePitch;
      const target = targetOf(pitch);
      const key = grooveKey(target?.patternId ?? null, pitch);
      const prev = grooves[key] ?? PAD_GROOVE_DEFAULT;
      const maxTicks = NUDGE_RANGE_BEATS * TICKS_PER_BEAT;
      const ticks = Math.max(-maxTicks, Math.min(maxTicks, nudgeBeatsToTicks(prev.nudgeBeats) + delta));
      changeGroove(pitch, { swing: prev.swing, nudgeBeats: nudgeTicksToBeats(ticks) });
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [groovePitch, grooves, activePattern, patterns, rowsByPitch, visiblePitches]);
  const [filterType, setFilterType] = useState<PadFilterType>('lowpass');
  const [filterCutoffHz, setFilterCutoffHz] = useState(18000);
  const [filterRes, setFilterRes] = useState(0);

  const voiceRef = useRef<HTMLDivElement | null>(null);
  const knobSize = useKnobSize(voiceRef);

  const transposeSpec = PARAM_BY_ID['program.transpose'];
  const transpose = transposeSpec ? Math.round(denormalise(transposeSpec, transposeNorm)) : 0;

  const pad = pads[selectedPad];
  const bankLabel = padLabel(selectedPad);
  const sliceLabel =
    pad?.sliceIndex === null || pad?.sliceIndex === undefined
      ? '—'
      : String(pad.sliceIndex + 1).padStart(2, '0');
  const selectedNote = padNoteName(selectedPad % 16, transpose);

  return (
    <div className="flex h-full min-h-0 flex-col gap-2">
      {/* Header */}
      <div className="instrument-panel relative flex shrink-0 items-center gap-4 overflow-hidden rounded-lg px-4 py-2">
        <div className="hw-screw pointer-events-none absolute left-2 top-1/2 -translate-y-1/2 opacity-50" />
        <div className="hw-screw pointer-events-none absolute right-2 top-1/2 -translate-y-1/2 opacity-50" />
        <div className="flex items-baseline gap-2 pl-4">
          <span className="silkscreen text-[11px] text-[var(--mpc-faint)]">selected pad</span>
          <span className="font-mono-tech text-[20px] font-semibold tracking-[0.04em] text-[var(--mpc-text)] [text-shadow:0_1px_0_rgba(0,0,0,0.6)]">
            {bankLabel}
          </span>
        </div>
        <div className="h-5 w-px bg-[var(--mpc-border)]" />
        <div className="flex min-w-0 items-center gap-4 font-mono-tech text-[11px] text-[var(--mpc-muted)]">
          <span className="shrink-0">
            <span className="text-[var(--mpc-faint)]">{programMode === 'sample' ? 'note ' : 'slice '}</span>
            {programMode === 'sample' ? selectedNote : sliceLabel}
          </span>
          <span className="shrink-0">
            <span className="text-[var(--mpc-faint)]">voices </span>
            <span className="tnum">{pad?.voices ?? 0}</span>
          </span>
          <span className="hidden min-w-0 truncate lg:inline">
            <span className="text-[var(--mpc-faint)]">sample </span>
            {sample?.name ?? '—'}
          </span>
          <span className="hidden shrink-0 xl:inline">
            <span className="text-[var(--mpc-faint)]">slices </span>
            <span className="tnum">{slices.length}</span>
          </span>
        </div>

        <div className="hidden min-w-0 items-center gap-2 md:flex">
          <span className="silkscreen shrink-0 text-[9px] text-[var(--mpc-faint)]">prog pitch</span>
          <div className="w-[78px]">
            <ParamFader id="program.transpose" compact />
          </div>
          <div className="w-[78px]">
            <ParamFader id="program.tune" compact />
          </div>
        </div>

        <div className="ml-auto flex shrink-0 items-center gap-3 pr-4">
          <div className="vent-grille hidden h-5 w-14 md:block" aria-hidden />
          <span className="nameplate flex items-center gap-1.5 rounded px-2 py-1 silkscreen text-[11px] text-[var(--mpc-muted)]">
            <span
              aria-hidden
              className="h-1.5 w-1.5 rounded-full"
              style={{
                backgroundColor: programMode === 'sample' ? 'var(--mpc-lcd)' : 'var(--mpc-ok)',
                boxShadow:
                  programMode === 'sample'
                    ? '0 0 6px rgba(64,140,250,0.6)'
                    : '0 0 6px rgba(111,207,151,0.6)',
              }}
            />
            {programMode === 'sample' ? 'sample prog' : 'drum prog'}
          </span>
        </div>
      </div>

      {/* Performance controls */}
      <Show section="performance.controls">
      <div className="instrument-panel flex shrink-0 flex-wrap items-center gap-2 rounded-lg px-3 py-2">
        <div className="flex items-center gap-2">
          <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">play</span>
          <button
            type="button"
            className={`hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] ${perf.noteRepeatEnabled ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`}
            onClick={() => engineActions.setPerformance({ noteRepeatEnabled: !perf.noteRepeatEnabled })}
            title="Hold pads to repeat notes at the selected rate"
          >
            NOTE REPEAT{perf.noteRepeatEnabled ? ` · ${perf.noteRepeatRate}` : ''}
          </button>
          <select
            className="rounded border border-[var(--mpc-border)] bg-black/20 px-1 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)]"
            value={perf.noteRepeatRate}
            onChange={(e) => engineActions.setPerformance({ noteRepeatRate: e.target.value as any })}
            aria-label="Note repeat rate"
          >
            {['1/4','1/8','1/16','1/32','1/8T','1/16T','1/32T'].map((r) => <option key={r} value={r}>{r}</option>)}
          </select>
          <button
            type="button"
            className={`hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] ${perf.halfLevel ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`}
            onClick={() => engineActions.setPerformance({ halfLevel: !perf.halfLevel, fullLevel: false })}
            title="Half level: pads play at reduced velocity"
          >
            HALF
          </button>
          <button
            type="button"
            className={`hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] ${perf.fullLevel ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`}
            onClick={() => engineActions.setPerformance({ fullLevel: !perf.fullLevel, halfLevel: false })}
            title="Full level: pads play at max velocity"
          >
            FULL
          </button>
          <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">16L</span>
          <select
            className="rounded border border-[var(--mpc-border)] bg-black/20 px-1 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)]"
            value={perf.sixteenLevelsMode}
            onChange={(e) => engineActions.setPerformance({ sixteenLevelsMode: e.target.value as any, sixteenLevelsPad: selectedPad })}
            aria-label="16 levels mode"
            title="16 levels: map pads across velocity/tune/filter/decay"
          >
            {['off','velocity','tune','filter','decay'].map((m) => <option key={m} value={m}>{m}</option>)}
          </select>
          {perf.sixteenLevelsMode !== 'off' && (
            <span className="font-mono-tech text-[10px] text-[var(--mpc-accent)]">src {String(perf.sixteenLevelsPad % 16 + 1).padStart(2,'0')}</span>
          )}
        </div>
        <div className="h-4 w-px bg-[var(--mpc-border)]" />
        <div className="flex items-center gap-2">
          <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">mute/erase</span>
          <button
            type="button"
            className={`hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] ${perf.padMuteMode ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`}
            onClick={() => engineActions.setPerformance({ padMuteMode: !perf.padMuteMode })}
            title="Pad mute mode: click pads to mute/unmute"
          >
            PAD MUTE{perf.mutedPads.length > 0 ? ` · ${perf.mutedPads.length}` : ''}
          </button>
          <button
            type="button"
            className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
            onClick={() => engineActions.eraseEvents(selectedPad)}
            title="Erase events for selected pad in active pattern loop region"
          >
            ERASE PAD
          </button>
          <button
            type="button"
            className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-danger)]"
            onClick={() => engineActions.clearPad(selectedPad)}
            title="Clear sample assignment from selected pad"
          >
            CLEAR PAD
          </button>
        </div>
        <div className="h-4 w-px bg-[var(--mpc-border)]" />
        <div className="flex items-center gap-2">
          <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">sequence</span>
          <span className="font-mono-tech text-[10px] text-[var(--mpc-muted)]">Next</span>
          <select
            className="rounded border border-[var(--mpc-border)] bg-black/20 px-1 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)]"
            value={queuedPatternId ?? ''}
            onChange={(e) => engineActions.queueSequence(e.target.value || null)}
            title="Queue next pattern for pattern/song playback"
          >
            <option value="">(none)</option>
            {patterns.map((p) => <option key={p.id} value={p.id}>{p.name || p.id}</option>)}
          </select>
          {queuedPatternId && <span className="font-mono-tech text-[10px] text-[var(--mpc-accent)]">queued</span>}
        </div>
        <div className="h-4 w-px bg-[var(--mpc-border)]" />
        <div className="flex items-center gap-2">
          <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">timing</span>
          <TimingCorrect />
          <button
            type="button"
            aria-pressed={audition}
            onClick={() => setAuditionPersist(!audition)}
            title={audition ? 'Step taps audition the pad (click for silent entry)' : 'Silent step entry (click to audition steps)'}
            className={`hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] ${audition ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`}
          >
            AUD
          </button>
        </div>
      </div>
      </Show>

      {/* Main deck */}
      <div className="flex min-h-0 flex-1 gap-2.5">
        {/* Display + machine controls + voice */}
        <ShowAny sections={['performance.display', 'performance.voice']}>
        <div className="flex min-h-0 min-w-0 flex-[1.35] flex-col gap-2.5">
          <Show section="performance.display">
          <section className="instrument-panel flex min-h-0 flex-1 flex-col rounded-lg p-2.5">
            <div className="mb-1.5 flex shrink-0 items-center gap-2">
              <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">display</div>
              <div className="etched-line flex-1" />
              <span className="font-mono-tech text-[10px] tracking-[0.08em] text-[var(--mpc-faint)]">
                HD61830 · MODERN
              </span>
            </div>

            <div className="min-h-0 flex-1">
              <LcdCanvas chrome={false} />
            </div>

            <div className="mt-1.5 flex shrink-0 items-center gap-2">
              <button
                type="button"
                aria-label="Previous field"
                onClick={() => engineActions.machineKey(0)}
                className="hardware-btn grid h-7 w-7 shrink-0 place-items-center rounded-md text-[var(--mpc-faint)]"
              >
                <ChevronLeft size={13} />
              </button>
              <div className="instrument-panel-inset relative flex h-7 flex-1 items-center justify-center overflow-hidden rounded-md">
                <div
                  className="pointer-events-none absolute inset-x-0 top-1/2 h-4 -translate-y-1/2 opacity-70"
                  style={{
                    backgroundImage:
                      "url(\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='5' height='8'%3E%3Crect width='1' height='8' fill='%23ffffff' fill-opacity='0.055'/%3E%3C/svg%3E\")",
                    backgroundSize: '5px 8px',
                  }}
                />
                <div className="pointer-events-none absolute inset-x-0 top-0 h-px bg-white/10" />
                <div className="pointer-events-none absolute inset-x-0 bottom-0 h-px bg-black/50" />
                <span className="silkscreen relative text-[9px] text-[var(--mpc-faint)]">data wheel</span>
              </div>
              <button
                type="button"
                aria-label="Next field"
                onClick={() => engineActions.machineKey(1)}
                className="hardware-btn grid h-7 w-7 shrink-0 place-items-center rounded-md text-[var(--mpc-faint)]"
              >
                <ChevronRight size={13} />
              </button>
            </div>

            <div className="mt-1 grid shrink-0 grid-cols-6 gap-1">
              {SOFT_KEYS.map((label, index) => (
                <button
                  key={label}
                  type="button"
                  onClick={() => engineActions.machineKey(index + 2)}
                  className="hardware-btn rounded-md py-1 font-mono-tech text-[9px] text-[var(--mpc-muted)] hover:text-[var(--mpc-accent)]"
                >
                  {label}
                </button>
              ))}
            </div>
          </section>
          </Show>

          <Show section="performance.voice">
          <section ref={voiceRef} className="instrument-panel shrink-0 rounded-lg px-3 py-2">
            <div className="mb-1 flex items-center gap-2">
              <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">voice · {bankLabel}</div>
              <div className="etched-line flex-1" />
              <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">pad program filter</span>
            </div>
            <div className="mb-2 flex flex-wrap items-center gap-2">
              <label className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">type</label>
              <select
                className="rounded border border-[var(--mpc-border)] bg-black/20 px-1 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)]"
                value={filterType}
                onChange={(e) => { const v = e.target.value as PadFilterType; setFilterType(v); engineActions.setPadProgram(selectedPad, { filterType: v }); }}
              >
                {(['lowpass','highpass','bandpass','off'] as PadFilterType[]).map((t) => <option key={t} value={t}>{t}</option>)}
              </select>
              <label className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">cutoff</label>
              <input type="range" min={20} max={18000} step={1} value={filterCutoffHz} className="w-28" onChange={(e) => { const v = Number(e.target.value); setFilterCutoffHz(v); engineActions.setPadProgram(selectedPad, { filterCutoffHz: v }); }} />
              <span className="font-mono-tech text-[10px] text-[var(--mpc-muted)]">{Math.round(filterCutoffHz)}Hz</span>
              <label className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">res</label>
              <input type="range" min={0} max={1} step={0.01} value={filterRes} className="w-20" onChange={(e) => { const v = Number(e.target.value); setFilterRes(v); engineActions.setPadProgram(selectedPad, { filterRes: v }); }} />
              <span className="font-mono-tech text-[10px] text-[var(--mpc-muted)]">{filterRes.toFixed(2)}</span>
            </div>
            <div className="grid grid-cols-7 justify-items-center gap-x-0.5">
              {PAD_PARAM_DEFS.map((def) => (
                <ParamKnob
                  key={def.key}
                  id={padParamId(selectedPad, def.key)}
                  size={knobSize}
                  shortLabel
                />
              ))}
            </div>
          </section>
          </Show>
        </div>
        </ShowAny>

        {/* Pads + steps share the right column side by side: play a pad, see
            its row light; tap a step, hear the pad. One pattern, two doors. */}
        <div className="flex min-h-0 min-w-0 flex-[1.8] gap-2.5">
        <Show section="performance.pads">
        <section className="instrument-panel flex min-h-0 min-w-[240px] flex-[1] flex-col rounded-lg p-3">
          <div className="mb-2 flex shrink-0 items-center gap-2">
            <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">pads</div>
            <div className="etched-line flex-1" />
            <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">
              {programMode === 'sample' ? 'chromatic · 4 banks' : `${slices.length} slices · 4 banks`}
            </span>
          </div>
          <PadGrid fill />
        </section>
        </Show>
        <Show section="performance.steps">
        <section aria-label="Steps" className="instrument-panel relative flex min-h-0 min-w-0 flex-[1.6] flex-col rounded-lg p-3">
          <div className="mb-2 flex shrink-0 items-center gap-2">
            <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">steps</div>
            <div className="etched-line flex-1" />
            <span className="truncate font-mono-tech text-[10px] text-[var(--mpc-faint)]" title={stepsSubtitle}>
              {stepsSubtitle}
            </span>
            {rowMode === 'song' && rows.length > 1 && (
              <input
                aria-label="Filter song programs"
                placeholder="filter"
                value={songFilter}
                onChange={(e) => setSongFilter(e.target.value)}
                className="w-20 shrink-0 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-px font-mono-tech text-[10px] text-[var(--mpc-text)] focus-ring"
                title="Filter song rows by name"
              />
            )}
            <button type="button" onClick={() => engineActions.selectWorkspace('browser')} title="Add sounds: open browser, then Send to Pad or drag onto a pad" className="hardware-btn rounded px-2 py-0.5 font-mono-tech text-[10px] text-[var(--mpc-accent)]">＋ Sound</button>
          </div>
          {/* The role switch: what each grid row means, one key away. */}
          <div className="mb-2 flex shrink-0 flex-wrap items-center gap-1" role="group" aria-label="Step row source">
            <span className="silkscreen mr-1 text-[9px] text-[var(--mpc-faint)]">rows</span>
            {STEP_ROW_ROLES.map((role) => {
              const active = rowMode === role.id;
              const auto = rowModeChoice === null && autoRowMode === role.id;
              return (
                <button
                  key={role.id}
                  type="button"
                  aria-pressed={active}
                  onClick={() => chooseRowMode(role.id)}
                  title={`${role.hint}${auto ? ' (auto)' : ''}`}
                  className={[
                    'hardware-btn rounded px-2 py-0.5 font-mono-tech text-[10px] uppercase tracking-[0.06em]',
                    active ? 'hardware-btn-active text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]',
                  ].join(' ')}
                >
                  {role.label}
                  {auto && <span aria-hidden className="ml-1 text-[8px] text-[var(--mpc-faint)]">auto</span>}
                </button>
              );
            })}
          </div>
          {groovePitch !== null && (() => {
            const r = resolveRow(groovePitch);
            if (!r) return null;
            const { target, pattern: rowPattern, patternId: pid } = r;
            const last = target.soundPad != null ? lastPadSound(target.soundPad) : null;
            const canAud = target.auditionPad != null || target.auditionNote != null || target.auditionSlice != null;
            // Hosted instruments get the bare audition menu: groove knobs and
            // erase would edit an empty shared lane, so they stay hidden.
            const isInstrument = !target.patternId && target.hostInstanceId != null;
            const isSongRow = rowMode === 'song';
            const songPid = target.patternId;
            const songTakes = songPid ? sessionTakeInfo(patternIds, songPid) : null;
            const sessionSummary = sessionSummaryFor(sessionPlayerResult, songTakes?.base ?? null);
            return (
            <PadGroovePop
              label={target.label}
              groove={grooves[grooveKey(target.patternId, groovePitch)] ?? PAD_GROOVE_DEFAULT}
              onChange={(next) => changeGroove(groovePitch, next)}
              onAudition={() => auditionRow(groovePitch)}
              onAddSound={() => goToBrowserForRow(groovePitch)}
              onEraseRow={() => eraseRow(groovePitch)}
              onClearPad={() => { if (target.soundPad != null) engineActions.clearPad(target.soundPad); }}
              onOpenFx={() => (isInstrument && target.hostInstanceId ? openInstrumentEditor(target.hostInstanceId) : openFxForRow(groovePitch))}
              onClose={() => setGroovePitch(null)}
              lastSoundName={last?.name ?? null}
              onReloadLast={last && target.soundPad != null ? () => reloadLastForRow(groovePitch) : undefined}
              showSoundActions={target.soundPad != null}
              showAudition={canAud}
              minimal={isInstrument}
            >
              {isInstrument && target.bypassed && target.hostInstanceId && (
                <div className="mb-2 border-b border-[var(--mpc-border)] pb-2 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
                  Bypassed — audition stays silent while bypass is on.
                  <div className="mt-1">
                    <button
                      type="button"
                      onClick={() => { if (target.hostInstanceId) engineActions.setVst3Bypass(target.hostInstanceId, false); }}
                      title="Un-bypass this instrument so the row can be heard"
                      className="hardware-btn rounded px-2 py-1 text-[var(--mpc-accent)]"
                    >
                      Un-bypass to hear
                    </button>
                  </div>
                </div>
              )}
              {isSongRow && songPid && (
                <SongRowActions
                  isActive={pid === (transport.activePatternId ?? selectedPatternId)}
                  noteCount={rowPattern?.notes.length ?? 0}
                  onSelect={() => engineActions.selectPattern(pid)}
                  onOpenPianoRoll={() => { engineActions.selectPattern(pid); setGroovePitch(null); engineActions.selectWorkspace('piano-roll'); }}
                  onDuplicate={() => duplicateRowPattern(pid)}
                  onQuantize={() => engineActions.quantizePattern(pid, 0.25, 1)}
                  sourceId={songPid}
                  onSession={(opts) => runRowSession(songPid, opts)}
                  sessionSummary={sessionSummary}
                  promote={songTakes && songTakes.maxN > 0 ? { n: songTakes.maxN, onPromote: () => promoteRowTake(songPid) } : null}
                />
              )}
            </PadGroovePop>
            );
          })()}
          {canShowGrid ? (
            <div className="min-h-0 flex-1 overflow-auto pr-1">
              <StepGrid
                notes={activePattern?.notes ?? []}
                pitches={visiblePitches}
                lengthBeats={stepLengthBeats}
                rowLabel={(pitch) => targetOf(pitch)?.label ?? ''}
                currentBeat={transport.positionBeats}
                playing={transport.playing}
                onToggle={toggleStep}
                activePitch={activePitch}
                soundingPitches={soundingPitches}
                onRowOptions={(pitch) => setGroovePitch((cur) => (cur === pitch ? null : pitch))}
                onRowAudition={auditionRow}
                onRowErase={eraseRow}
                onRowDrop={rowMode === 'song' ? undefined : dropSampleOnRow}
                getRowNotes={getRowNotes}
                notePitchFor={notePitchFor}
                rowTitleFor={(pitch) => targetOf(pitch)?.title}
              />
            </div>
          ) : rows.length > 0 && visibleRows.length === 0 ? (
            <div className="flex flex-1 items-center justify-center rounded-md border border-dashed border-[rgba(255,255,255,0.08)] p-3 text-center font-mono-tech text-[10px] leading-relaxed text-[var(--mpc-faint)]">
              No programs match “{songFilter}” — clear the filter to see all rows.
            </div>
          ) : rows.length === 0 ? (
            <div className="flex flex-1 items-center justify-center rounded-md border border-dashed border-[rgba(255,255,255,0.08)] p-3 text-center font-mono-tech text-[10px] leading-relaxed text-[var(--mpc-faint)]">
              {rowMode === 'chops'
                ? 'No chops yet — open the Editor, detect slices, then play them here.'
                : rowMode === 'song'
                  ? 'No programs yet — add a pattern or load a VST instrument.'
                  : 'No pad rows in this bank yet — load a sound to start one.'}
            </div>
          ) : (
            <div className="flex flex-1 items-center justify-center rounded-md border border-dashed border-[rgba(255,255,255,0.08)] p-3 text-center font-mono-tech text-[10px] leading-relaxed text-[var(--mpc-faint)]">
              Steps follow the drum pattern — select one to write steps beside the pads.
            </div>
          )}
        </section>
        </Show>
        </div>
      </div>
    </div>
  );
}
