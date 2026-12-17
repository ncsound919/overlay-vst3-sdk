import { useEffect, useMemo, useRef, useState } from 'react';
import { BankPadStrip } from '../components/editor/BankPadStrip';
import { EditorInspector } from '../components/editor/EditorInspector';
import { EditorToolbar } from '../components/editor/EditorToolbar';
import { SampleFxControls } from '../components/editor/SampleFxControls';
import { SliceStrip } from '../components/editor/SliceStrip';
import { WaveformCanvas, type SelectionRange, type ViewRange } from '../components/editor/WaveformCanvas';
import { WaveformMinimap } from '../components/editor/WaveformMinimap';
import { Panel } from '../components/layout/Panel';
import { Show, ShowAny } from '../components/layout/Visibility';
import { engineActions } from '../hooks/useEngine';
import { isTypingTarget } from '../lib/keymap';
import { clampCommitPad, nextCommitTarget, sliceSendNotes, splitSliceAtFrame, suggestFreeTarget, type SliceSendMode } from '../lib/chop';
import { commitSlicesToPads } from '../lib/commitSlices';
import { bankOffset } from '../lib/pads';
import { clamp } from '../lib/format';
import { fetchPeaks, type PeakLevel } from '../lib/peaks';
import { getState, useEngineState, setLocalSlices } from '../state/store';
import { setWorkflowPrefs, shouldEditorAutoCommit, useWorkflowPrefs } from '../lib/workflowPrefs';
import type { BankId, ChopMode } from '../types/protocol';

type SampleEditRange = { start: number; end: number };

export function EditorWorkspace() {
  const sample = useEngineState((s) => s.sample);
  const slices = useEngineState((s) => s.slices);
  const selectedSlice = useEngineState((s) => s.selectedSlice);
  const transport = useEngineState((s) => s.transport);
  const memory = useEngineState((s) => s.memory);
  const pads = useEngineState((s) => s.pads);
  const programMode = useEngineState((s) => s.project.programMode);

  const [peaks, setPeaks] = useState<PeakLevel | null>(null);
  const [view, setView] = useState<ViewRange>({ start: 0, end: 1 });
  const [mode, setMode] = useState<ChopMode>('threshold');
  const [regions, setRegions] = useState(8);
  const [gridDivisions, setGridDivisions] = useState(16);
  const [sensitivity, setSensitivity] = useState(50);
  const projectBank = useEngineState((s) => s.project.bank);
  const projectStartPad = useEngineState((s) => s.project.startPad ?? 0);
  const [commitBank, setCommitBank] = useState<BankId>(() => (getState().project.bank as BankId) || 'A');
  const [startPad, setStartPad] = useState(() => getState().project.startPad ?? 0);
  // The commit target follows project state (bank switches in Pads, project
  // loads, other workspaces committing) so the Inspector never shows a stale
  // bank/pad. The echo of our own commit is suppressed so the advance to the
  // next free target survives the engine's SNAPSHOT of the commit source.
  const suppressProjectSyncRef = useRef<{ bank: string; pad: number } | null>(null);
  useEffect(() => {
    const suppressed = suppressProjectSyncRef.current;
    if (suppressed && suppressed.bank === projectBank && suppressed.pad === projectStartPad) {
      suppressProjectSyncRef.current = null;
      return;
    }
    suppressProjectSyncRef.current = null;
    if ((commitBankRef.current as string) !== projectBank) setCommitBank(projectBank as BankId);
    if (startPadRef.current !== projectStartPad) setStartPad(projectStartPad);
  }, [projectBank, projectStartPad]);
  // Chop auto-commit / auto-route live in the shared workflow prefs (same
  // switches as Settings), so the Editor, bar, and automation can't diverge.
  // The switch below always reads/writes the shared pref (the override); the
  // automatic chop paths additionally require drum mode so sample programs
  // keep their chromatic keyboard map by default. Manual Build always works.
  const workflow = useWorkflowPrefs();
  const autoCommitPref = workflow.autoCommitAfterDetect;
  const autoCommit = shouldEditorAutoCommit(programMode, autoCommitPref);
  const autoRoute = workflow.autoRoute;
  const setAutoCommit = (next: boolean) => setWorkflowPrefs({ autoCommitAfterDetect: next });
  const setAutoRoute = (next: 'none' | 'by-bank' | 'by-pad-group' | 'single') =>
    setWorkflowPrefs({ autoRoute: next });
  const [commitToast, setCommitToast] = useState<{ title: string; message: string } | null>(null);
  const [snapToZero, setSnapToZero] = useState(false);
  const snapToZeroRef = useRef(false);
  snapToZeroRef.current = snapToZero;
  const autoCommitRef = useRef(autoCommit);
  autoCommitRef.current = autoCommit;
  const autoRouteRef = useRef(autoRoute);
  autoRouteRef.current = autoRoute;
  const commitBankRef = useRef(commitBank);
  commitBankRef.current = commitBank;
  const startPadRef = useRef(startPad);
  startPadRef.current = startPad;
  // H-full latch: a Build that fills H stays put instead of wrapping to A.
  // Only the built target (+ sample id) is stored; the block is derived so
  // it lapses when the sample, slice count, or target moves on.
  const [hFullTarget, setHFullTarget] = useState<{ bank: string; startPad: number; sampleId: string | null } | null>(null);
  const latchBlocks = (bank: string, pad: number): boolean => {
    if (!hFullTarget || hFullTarget.sampleId !== (sample?.id ?? null)) return false;
    // Compare on the clamped pad: a stale target past pad 16 names the pad the
    // commit actually writes, so the latch blocks that repeat Build too.
    const target = clampCommitPad(pad);
    if (hFullTarget.bank !== bank || hFullTarget.startPad !== target) return false;
    const stuck = nextCommitTarget(bank, target, slices.length);
    return stuck.bank === bank && stuck.startPad === target && stuck.mapped > 0;
  };
  const hFullActive = latchBlocks(commitBank, startPad);
  const hFullSuggestion = hFullActive ? suggestFreeTarget(pads, slices.length) : null;
  type CommitOpts = { navigateToPerform?: boolean; sliceCount?: number; bank?: BankId; pad?: number; route?: 'none' | 'by-bank' | 'by-pad-group' | 'single'; advanceStartPad?: boolean };
  const commitProgramToPadsRef = useRef<((opts?: CommitOpts) => boolean) | null>(null);
  const detectRef = useRef<(() => void) | null>(null);
  const fitViewRef = useRef<(() => void) | null>(null);

  const commitToastTimerRef = useRef<number | null>(null);
  const showToast = (title: string, message: string) => {
    setCommitToast({ title, message });
    if (commitToastTimerRef.current !== null) window.clearTimeout(commitToastTimerRef.current);
    commitToastTimerRef.current = window.setTimeout(() => {
      setCommitToast(null);
      commitToastTimerRef.current = null;
    }, 3200);
  };
  useEffect(() => () => {
    if (commitToastTimerRef.current !== null) window.clearTimeout(commitToastTimerRef.current);
  }, []);
  const [selection, setSelection] = useState<SelectionRange | null>(null);
  const selectionRef = useRef<SelectionRange | null>(null);
  selectionRef.current = selection;
  const auditionStopRef = useRef<number | null>(null);
  const auditionLoopRef = useRef(false);
  const auditionRangeRef = useRef<{ start: number; end: number } | null>(null);
  /** Re-arms the preview while loop audition is on. */
  const auditionLoopTimerRef = useRef<number | null>(null);
  const [auditionLoop, setAuditionLoop] = useState(false);
  const [auditioning, setAuditioning] = useState(false);
  useEffect(() => { auditionLoopRef.current = auditionLoop; }, [auditionLoop]);
  useEffect(() => () => {
    if (auditionStopRef.current !== null) window.clearTimeout(auditionStopRef.current);
    if (auditionLoopTimerRef.current !== null) window.clearTimeout(auditionLoopTimerRef.current);
  }, []);
  // Changing Loop mid-audition restarts the preview in the new mode.
  useEffect(() => {
    if (!auditioning) return;
    const range = auditionRangeRef.current;
    if (!range) return;
    auditionRangeFramesRef.current(range.start, range.end);
  }, [auditionLoop]);
  const [editGainDb, setEditGainDb] = useState(-6);
  const [editPitchSemi, setEditPitchSemi] = useState(0);
  const [editStretchRatio, setEditStretchRatio] = useState(1.0);
  const undoDepth = useEngineState((s) => s.sampleUndoDepth ?? 0);
  const redoDepth = useEngineState((s) => s.sampleRedoDepth ?? 0);
  const [sampleFx, setSampleFx] = useState<{ fxId: 've1' | 'tape' | null; previewActive: boolean; editorOpen: boolean; busy: boolean; progress: number; keepTail: boolean }>({ fxId: null, previewActive: false, editorOpen: false, busy: false, progress: 0, keepTail: true });
  const autoAssignRef = useRef(false);

  useEffect(() => {
    const onFx = (ev: Event) => {
      const d = (ev as CustomEvent).detail as { fxId?: string; previewActive?: boolean; editorOpen?: boolean; busy?: boolean; progress?: number; closed?: boolean };
      if (d?.closed) {
        setSampleFx((prev) => ({ ...prev, fxId: null, editorOpen: false, busy: false, progress: 0 }));
        return;
      }
      if (d?.fxId === 've1' || d?.fxId === 'tape') {
        setSampleFx((prev) => ({
          fxId: d.fxId as 've1' | 'tape',
          previewActive: d.previewActive ?? prev.previewActive,
          editorOpen: d.editorOpen ?? prev.editorOpen,
          busy: !!d.busy,
          progress: typeof d.progress === 'number' ? d.progress : (d.busy ? prev.progress : 0),
          keepTail: prev.keepTail,
        }));
      }
    };
    window.addEventListener('mpc:sample-fx-state', onFx as EventListener);
    return () => window.removeEventListener('mpc:sample-fx-state', onFx as EventListener);
  }, []);

  useEffect(() => {
    if (!sample || sample.frames <= 0) return;
    if (auditionStopRef.current !== null) { window.clearTimeout(auditionStopRef.current); auditionStopRef.current = null; }
    auditionRangeRef.current = null;
    setAuditioning(false);
    setView({ start: 0, end: sample.frames });
    setSelection(null);
  }, [sample?.id, sample?.frames]);

  useEffect(() => {
    if (!sample) {
      setPeaks(null);
      return;
    }
    let cancelled = false;
    setPeaks(null);
    fetchPeaks(sample.id, 0, 8192)
      .then((level) => {
        if (!cancelled) setPeaks(level);
      })
      .catch(() => {
        if (!cancelled) setPeaks(null);
      });
    return () => {
      cancelled = true;
    };
  }, [sample?.id, sample?.frames]);

  const playheadFrame = useMemo(() => {
    if (!sample || sample.frames <= 0) return 0;
    const durationSeconds = sample.frames / sample.sampleRate;
    const totalBeats = Math.max(0.25, durationSeconds * (transport.tempo / 60));
    const position = transport.positionBeats % totalBeats;
    return (position / totalBeats) * sample.frames;
  }, [sample, transport.positionBeats, transport.tempo]);

  const zoom = (factor: number) => {
    if (!sample) return;
    const span = Math.max(1, view.end - view.start);
    const centre = (view.start + view.end) / 2;
    const nextSpan = clamp(span * factor, 256, sample.frames);
    let start = centre - nextSpan / 2;
    let end = start + nextSpan;
    if (start < 0) {
      start = 0;
      end = nextSpan;
    }
    if (end > sample.frames) {
      end = sample.frames;
      start = Math.max(0, end - nextSpan);
    }
    setView({ start, end });
  };

  const selected = selectedSlice !== null ? slices[selectedSlice] : null;
  const activeRange = selection ?? (selected ? { start: selected.startFrame, end: selected.endFrame } : null);
  const activeStart = activeRange?.start ?? 0;
  const activeEnd = activeRange?.end ?? sample?.frames ?? 0;

  // Tap chop and the `S` shortcut share one split (see lib/chop.ts).
  // Returns the committed slice count (null when no cut) — notably the
  // first cut of a fresh sample commits 2 slices, not 1.
  const applySplit = (
    current: { index: number; startFrame: number; endFrame: number; confidence: number }[],
    frame: number,
    totalFrames: number,
    snap: boolean,
  ): number | null => {
    const { slices: nextSlices, boundaryIdx, selectIdx } = splitSliceAtFrame(current, frame, totalFrames);
    if (boundaryIdx < 0) return null;
    engineActions.commitSlices(nextSlices);
    engineActions.selectSlice(selectIdx);
    engineActions.auditionSlice(selectIdx);
    if (snap) engineActions.findZeroCrossing(Math.round(frame), 512, `slice.boundary.${boundaryIdx}`);
    return nextSlices.length;
  };
  const applySplitRef = useRef(applySplit);
  applySplitRef.current = applySplit;

  const tapChop = () => {
    if (!sample) return;
    const frame = Math.round(playheadFrame);
    const sliceCount = applySplit(slices.map((s) => ({ ...s })), frame, sample.frames, snapToZero);
    if (sliceCount === null) return;
    if (autoCommit) commitProgramToPads({ sliceCount });
  };

  const deleteSelectedSlice = () => {
    if (selectedSlice === null || slices.length === 0) return;
    const idx = selectedSlice;
    if (idx < 0 || idx >= slices.length) return;
    if (slices.length === 1) {
      engineActions.commitSlices([]);
      engineActions.selectSlice(null);
      return;
    }
    let next = slices.map((s) => ({ ...s }));
    if (idx < next.length - 1) {
      next[idx + 1] = { ...next[idx + 1], startFrame: next[idx].startFrame };
      next.splice(idx, 1);
    } else {
      next[idx - 1] = { ...next[idx - 1], endFrame: next[idx].endFrame };
      next.splice(idx, 1);
    }
    next = next.map((s, i) => ({ ...s, index: i }));
    engineActions.commitSlices(next);
    engineActions.selectSlice(Math.min(idx, next.length - 1));
  };

  const stopAudition = () => {
    if (auditionStopRef.current !== null) {
      window.clearTimeout(auditionStopRef.current);
      auditionStopRef.current = null;
    }
    auditionRangeRef.current = null;
    if (auditionLoopTimerRef.current !== null) {
      window.clearTimeout(auditionLoopTimerRef.current);
      auditionLoopTimerRef.current = null;
    }
    engineActions.stopPreview();
    setAuditioning(false);
  };

  const auditionRangeFrames = (start: number, end: number) => {
    const smp = getState().sample;
    if (!smp || smp.frames <= 0 || end <= start) return;
    if (auditionStopRef.current !== null) {
      window.clearTimeout(auditionStopRef.current);
      auditionStopRef.current = null;
    }
    if (auditionLoopTimerRef.current !== null) {
      window.clearTimeout(auditionLoopTimerRef.current);
      auditionLoopTimerRef.current = null;
    }
    const rangeStart = clamp(start, 0, smp.frames);
    const rangeEnd = clamp(end, rangeStart + 1, smp.frames);
    auditionRangeRef.current = { start: rangeStart, end: rangeEnd };

    engineActions.previewRange(rangeStart, rangeEnd);
    setAuditioning(true);
    const ms = Math.max(50, ((rangeEnd - rangeStart) / smp.sampleRate) * 1000);

    if (auditionLoopRef.current) {
      // Loop the audition in place: re-arm the preview when the range ends.
      // This used to hijack the sequencer transport loop, so auditioning with
      // Loop on started the song and rewrote the project's loop points.
      const arm = () => {
        const current = auditionRangeRef.current;
        if (!current || !auditionLoopRef.current) return;
        engineActions.previewRange(current.start, current.end);
        auditionLoopTimerRef.current = window.setTimeout(arm, ms);
      };
      auditionLoopTimerRef.current = window.setTimeout(arm, ms);
      return;
    }

    auditionStopRef.current = window.setTimeout(() => {
      auditionStopRef.current = null;
      auditionRangeRef.current = null;
      setAuditioning(false);
    }, ms);
  };
  const auditionRangeFramesRef = useRef(auditionRangeFrames);
  auditionRangeFramesRef.current = auditionRangeFrames;
  const stopAuditionRef = useRef(stopAudition);
  stopAuditionRef.current = stopAudition;

  const auditionSelection = () => {
    if (!activeRange) return;
    auditionRangeFrames(activeRange.start, activeRange.end);
  };

  const zoomToSelection = () => {
    if (!sample || !activeRange) return;
    const pad = Math.max(256, Math.round((activeRange.end - activeRange.start) * 0.1));
    setView({ start: Math.max(0, activeRange.start - pad), end: Math.min(sample.frames, activeRange.end + pad) });
  };

  const selectionToSlice = () => {
    if (!sample || !selection) return;
    const start = clamp(Math.round(selection.start), 0, sample.frames - 1);
    const end = clamp(Math.round(selection.end), start + 1, sample.frames);
    const next = [...slices.map((s) => ({ ...s })), { index: slices.length, startFrame: start, endFrame: end, confidence: 1 }]
      .sort((a, b) => a.startFrame - b.startFrame)
      .map((s, i) => ({ ...s, index: i }));
    engineActions.commitSlices(next);
    const idx = next.findIndex((s) => s.startFrame === start && s.endFrame === end);
    if (idx >= 0) engineActions.selectSlice(idx);
    setSelection(null);
  };

  // MPC applies a process the moment you press it and keeps it reversible with
  // Undo. An "are you sure?" in front of every Fade In is friction, not safety:
  // the undo stack (8 levels) is the safety net, and the toast says so.
  const runDestructiveEdit = (label: string, apply: (range: SampleEditRange) => void) => {
    if (!sample) return;
    apply({ start: activeStart, end: activeEnd });
    showToast(label, 'applied — Undo to revert');
  };

  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => {
      if (isTypingTarget(event.target)) return;
      if (event.metaKey || event.ctrlKey || event.altKey) return;
      const st = getState();
      if (event.key === 'Delete' || event.key === 'Backspace') {
        const idx = st.selectedSlice;
        const curSlices = st.slices;
        if (idx !== null && curSlices.length > 0) {
          event.preventDefault();
          if (curSlices.length === 1) {
            engineActions.commitSlices([]);
            engineActions.selectSlice(null);
            return;
          }
          let next = curSlices.map((s) => ({ ...s }));
          if (idx < next.length - 1) {
            next[idx + 1] = { ...next[idx + 1], startFrame: next[idx].startFrame };
            next.splice(idx, 1);
          } else {
            next[idx - 1] = { ...next[idx - 1], endFrame: next[idx].endFrame };
            next.splice(idx, 1);
          }
          next = next.map((s, i) => ({ ...s, index: i }));
          engineActions.commitSlices(next);
          engineActions.selectSlice(Math.min(idx, next.length - 1));
        }
      }
      if (event.key.toLowerCase() === 's' && !event.repeat) {
        const smp = st.sample;
        if (!smp || smp.frames <= 0) return;
        event.preventDefault();
        const durationSeconds = smp.frames / smp.sampleRate;
        const totalBeats = Math.max(0.25, durationSeconds * (st.transport.tempo / 60));
        const position = st.transport.positionBeats % totalBeats;
        const frame = Math.round((position / totalBeats) * smp.frames);
        // Same split as tap chop, same commit as Build — one path for both.
        const sliceCount = applySplitRef.current(st.slices.map((s) => ({ ...s })), frame, smp.frames, snapToZeroRef.current);
        if (sliceCount === null) return;
        if (autoCommitRef.current) {
          commitProgramToPadsRef.current?.({ sliceCount });
        }
      }
      if (event.key === 'Escape') {
        if (auditionRangeRef.current !== null) {
          event.preventDefault();
          stopAuditionRef.current();
          return;
        }
        if (selectionRef.current) {
          event.preventDefault();
          setSelection(null);
          return;
        }
      }
      if (event.key.toLowerCase() === 'd' && !event.repeat) {
        event.preventDefault();
        detectRef.current?.();
        return;
      }
      if (event.key.toLowerCase() === 'b' && !event.repeat) {
        event.preventDefault();
        commitProgramToPadsRef.current?.({ advanceStartPad: true });
        return;
      }
      if (event.key.toLowerCase() === 'f' && !event.repeat) {
        event.preventDefault();
        fitViewRef.current?.();
        return;
      }
      if (event.key.toLowerCase() === 'a' && !event.repeat) {
        const sel = selectionRef.current;
        const slice = st.selectedSlice !== null ? st.slices[st.selectedSlice] : null;
        const range = sel ?? (slice ? { start: slice.startFrame, end: slice.endFrame } : null);
        const smp = st.sample;
        if (range && smp && smp.frames > 0 && range.end > range.start) {
          event.preventDefault();
          if (auditionRangeRef.current !== null) {
            stopAuditionRef.current();
          } else {
            auditionRangeFramesRef.current(range.start, range.end);
          }
          return;
        }
      }
      if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
        const smp = st.sample;
        if (!smp) return;
        const step = Math.max(1, Math.round(smp.sampleRate * 0.005)); // ~5ms
        const dir = event.key === 'ArrowLeft' ? -1 : 1;
        const sel = selectionRef.current;
        if (sel) {
          event.preventDefault();
          if (event.shiftKey) {
            const nextEnd = clamp(sel.end + dir * step, sel.start + 1, smp.frames);
            setSelection({ start: sel.start, end: nextEnd });
          } else {
            const nextStart = clamp(sel.start + dir * step, 0, sel.end - 1);
            setSelection({ start: nextStart, end: sel.end });
          }
          return;
        }
        if (st.selectedSlice !== null && st.slices.length > 0) {
          event.preventDefault();
          const idx = st.selectedSlice;
          const cur = st.slices[idx];
          if (!cur) return;
          const next = st.slices.map((s) => ({ ...s }));
          if (event.shiftKey) {
            const minEnd = cur.startFrame + 1;
            const maxEnd = idx < next.length - 1 ? next[idx + 1].startFrame - 1 : smp.frames;
            next[idx].endFrame = clamp(cur.endFrame + dir * step, minEnd, maxEnd);
          } else {
            const minStart = idx > 0 ? next[idx - 1].endFrame + 1 : 0;
            const maxStart = cur.endFrame - 1;
            next[idx].startFrame = clamp(cur.startFrame + dir * step, minStart, maxStart);
          }
          engineActions.commitSlices(next);
        }
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, []);

  const applyHFullSuggestion = () => {
    if (!hFullSuggestion) return;
    setHFullTarget(null);
    setCommitBank(hFullSuggestion.bank as BankId);
    setStartPad(hFullSuggestion.startPad);
  };

  const commitProgramToPads = (opts?: CommitOpts) => {
    const count = opts?.sliceCount ?? slices.length;
    const bank = opts?.bank ?? commitBank;
    const pad = opts?.pad ?? startPad;
    const route = opts?.route ?? autoRoute;
    if (count === 0) return false;
    // Block a repeat Build that would overwrite the bank just filled.
    if (latchBlocks(bank, pad)) {
      showToast('Program built', `bank ${bank} full — pick a target`);
      return false;
    }
    setHFullTarget(null);
    const built = commitSlicesToPads(bank, pad, count, route);
    if (!built) return false;
    // Explicit builds advance so a second Build never overwrites the first;
    // tap/S auto-commits rewrite the same pads to stay in sync.
    if (opts?.advanceStartPad) {
      // Suppress the engine's SNAPSHOT echo of the commit source so the
      // advance below survives.
      suppressProjectSyncRef.current = { bank, pad: built.startPad };
      const next = nextCommitTarget(bank, built.startPad, count);
      setCommitBank(next.bank as BankId);
      setStartPad(next.startPad);
      if (next.bank === bank && next.startPad === built.startPad && next.mapped > 0) {
        const sug = suggestFreeTarget(pads, count);
        setHFullTarget({ bank, startPad: built.startPad, sampleId: sample?.id ?? null });
        const hint = sug ? ` — try ${sug.bank}${String(sug.startPad + 1).padStart(2, '0')}` : '';
        showToast('Program built', `${built.summary} · bank ${bank} full — pick a target${hint}`);
      } else {
        setHFullTarget(null);
        showToast('Program built', built.summary);
      }
    } else {
      showToast('Program built', built.summary);
    }
    if (opts?.navigateToPerform) engineActions.selectWorkspace('performance');
    return true;
  };
  commitProgramToPadsRef.current = commitProgramToPads;
  // Lemon-Slicer-style SEND: one drum note per slice on the committed pads
  // (absolute pads), either spread over the loop or at real time. Writes a
  // new pattern and selects it; stays in the Editor like automation does.
  const sendSlicesToPianoRoll = (sendMode: SliceSendMode) => {
    if (!sample || slices.length === 0) return;
    const tempo = getState().transport.tempo;
    const { notes, lengthBeats } = sliceSendNotes(
      slices,
      sample.frames,
      sample.sampleRate,
      tempo,
      bankOffset(commitBank) + startPad,
      sendMode,
    );
    if (notes.length === 0) return;
    const stamp = Date.now().toString(36);
    engineActions.upsertPattern({
      id: `pat-slices-${stamp}`,
      name: `${sample.name} slices`,
      color: '#e8a33d',
      lengthBeats,
      channelId: 'drums',
      laneKind: 'drum',
      absolutePads: true,
      notes: notes.map((n, i) => ({
        id: `n-${stamp}-${i}`,
        pitch: n.pitch,
        startBeat: n.startBeat,
        lengthBeat: n.lengthBeat,
        velocity: 100,
      })),
    });
    engineActions.selectPattern(`pat-slices-${stamp}`);
    showToast('Sent to piano roll', `${notes.length} slice note${notes.length === 1 ? '' : 's'} sent (${sendMode})`);
  };
  // Named regions: slice names are UI metadata carried on Slice.name.
  // They survive local splits (spread) and the mock echo; a re-detect or a
  // real-engine round-trip may drop them, so names are labels, not identity.
  const renameSlice = (index: number, name: string) => {
    const next = slices.map((s, i) => {
      if (i !== index) return s;
      const renamed = { ...s };
      if (name) renamed.name = name;
      else delete renamed.name;
      return renamed;
    });
    engineActions.commitSlices(next);
  };
  const fitView = () => {
    if (!sample || sample.frames <= 0) return;
    setView({ start: 0, end: sample.frames });
  };
  fitViewRef.current = fitView;

  const detect = () => {
    if (!sample) return;

    // Grid chopping is a pure UI layout operation: divide the sample into N
    // equal regions and commit them directly. This keeps the native engine's
    // existing threshold/regions/bpm detectors untouched.
    if (mode === 'grid') {
      const count = Math.max(2, Math.min(128, gridDivisions));
      const step = Math.floor(sample.frames / count);
      if (step < 1) return;
      const next = Array.from({ length: count }, (_, index) => ({
        index,
        startFrame: index * step,
        endFrame: index === count - 1 ? sample.frames : (index + 1) * step,
        confidence: 1,
      }));
      engineActions.commitSlices(next);
      return;
    }

    engineActions.detectSlices(mode, {
      regions,
      threshold: clamp(1 - sensitivity / 100, 0.02, 0.99),
      minTimeMs: 25,
    });
  };
  detectRef.current = detect;

  // Quick-build is an automatic commit path, not the explicit Build button:
  // with auto-commit opted out it only detects and leaves pads alone.
  const quickChopAssign = () => {
    if (!sample) return;
    if (!autoCommit) {
      if (slices.length === 0) {
        setMode('threshold');
        engineActions.detectSlices('threshold', { threshold: 0.5, minTimeMs: 25 });
      }
      return;
    }
    autoAssignRef.current = true;
    if (slices.length > 0) {
      autoAssignRef.current = false;
      commitProgramToPads({ navigateToPerform: true, advanceStartPad: true });
      return;
    }
    setMode('threshold');
    engineActions.detectSlices('threshold', { threshold: 0.5, minTimeMs: 25 });
    window.setTimeout(() => { autoAssignRef.current = false; }, 5000);
  };

  useEffect(() => {
    if (!autoAssignRef.current || slices.length === 0) return;
    autoAssignRef.current = false;
    commitProgramToPads({ navigateToPerform: true, advanceStartPad: true });
  }, [slices, commitBank, startPad, autoRoute]);

  if (!sample) {
    return (
      <div className="flex h-full flex-col items-center justify-center gap-4 text-center">
        <div className="instrument-panel rounded-lg px-8 py-7">
          <div className="silkscreen mb-2 text-[11px] text-[var(--mpc-faint)]">editor</div>
          <div className="font-mono-tech text-[14px] text-[var(--mpc-muted)]">no sample loaded</div>
          <div className="mt-4 flex flex-wrap justify-center gap-2">
            <button
              type="button"
              onClick={engineActions.importSample}
              className="hardware-btn rounded-md px-4 py-2 text-[11px] font-medium text-[var(--mpc-accent)]"
              style={{ borderColor: 'rgba(232,163,61,0.45)', background: 'linear-gradient(180deg,rgba(232,163,61,0.14),rgba(232,163,61,0.06))' }}
            >
              Import sample
            </button>
            <button type="button" className="hardware-btn rounded-md px-3 py-2 text-[11px] text-[var(--mpc-muted)]" onClick={() => engineActions.openSampleFx('ve1')}>VE-1</button>
            <button type="button" className="hardware-btn rounded-md px-3 py-2 text-[11px] text-[var(--mpc-muted)]" onClick={() => engineActions.openSampleFx('tape')}>Overlay Tape</button>
          </div>
          {sampleFx.fxId && (
            <div className="mt-4 w-full max-w-[460px] rounded-lg border border-[var(--line-soft)] bg-[var(--s-inset)] p-2.5 text-left">
              <div className="flex items-center gap-2">
                <span className="silkscreen text-[10px] text-[var(--a-hot)]">
                  {sampleFx.fxId === 've1' ? 'VE-1 VINYL ENGINE' : 'OVERLAY TAPE'}
                </span>
                <span className="font-mono-tech text-[10px] text-[var(--t-low)]">
                  {sampleFx.busy ? `loading ${sampleFx.progress}%` : 'ready — import a sample to process'}
                </span>
              </div>
              <SampleFxControls instanceId={`samplefx-${sampleFx.fxId}`} onClose={() => engineActions.closeSampleFx(sampleFx.fxId!, true)} />
              <div className="mt-2 flex gap-2">
                <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => engineActions.setVst3Editor(`samplefx-${sampleFx.fxId}`, true)}>Native Editor</button>
                <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => engineActions.closeSampleFx(sampleFx.fxId!, true)}>Close</button>
              </div>
            </div>
          )}
        </div>
      </div>
    );
  }

  return (
    <div className="relative flex h-full min-h-0 gap-3">
      <div className="flex min-w-0 flex-1 flex-col gap-2">
        <Show section="editor.externalFx">
        <div className="instrument-panel flex shrink-0 flex-wrap items-center gap-2 rounded-lg px-3 py-2">
          <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">external fx</span>
          <div className="h-4 w-px bg-[var(--mpc-border)]" />
          <button
            type="button"
            onClick={() => engineActions.openSampleFx('ve1')}
            className="group relative flex items-center gap-2 rounded-md border border-[var(--mpc-console-metal)] bg-[linear-gradient(180deg,var(--mpc-border)_0%,var(--mpc-panel-2)_100%)] px-3 py-2 shadow-[inset_0_1px_0_rgba(255,255,255,0.08),0_2px_6px_rgba(0,0,0,0.35)] hover:brightness-110"
            title="Open Vinyl Engine (VE-1) for sample processing"
          >
            <span className="absolute left-1.5 top-1.5 h-1.5 w-1.5 rounded-full bg-[var(--mpc-ok)] shadow-[0_0_6px_rgba(125,211,167,0.8)]" />
            <span className="font-mono-tech text-[10px] tracking-[0.12em] text-[var(--mpc-text)]">VE-1</span>
            <span className="font-mono-tech text-[9px] text-[var(--mpc-faint)]">VINYL</span>
          </button>
          <button
            type="button"
            onClick={() => engineActions.openSampleFx('tape')}
            className="group relative flex items-center gap-2 rounded-md border border-[var(--mpc-console-metal)] bg-[linear-gradient(180deg,var(--mpc-console-groove)_0%,var(--mpc-console-ink)_100%)] px-3 py-2 shadow-[inset_0_1px_0_rgba(255,255,255,0.08),0_2px_6px_rgba(0,0,0,0.35)] hover:brightness-110"
            title="Open Overlay Custom Tape for sample processing"
          >
            <span className="absolute left-1.5 top-1.5 h-1.5 w-1.5 rounded-full bg-[var(--mpc-accent)] shadow-[0_0_6px_rgba(232,163,61,0.8)]" />
            <span className="font-mono-tech text-[10px] tracking-[0.12em] text-[var(--mpc-text)]">TAPE</span>
            <span className="font-mono-tech text-[9px] text-[var(--mpc-faint)]">OVERLAY</span>
          </button>
        </div>
        </Show>

        {sampleFx.fxId && (
          <div className="instrument-panel flex shrink-0 flex-wrap items-center gap-2 rounded-lg border border-[var(--mpc-accent)]/30 px-3 py-2">
            <span className="silkscreen text-[10px] text-[var(--mpc-accent)]">{sampleFx.fxId === 've1' ? 'VE-1 VINYL ENGINE' : 'CUSTOM STUDIO TAPE'}</span>
            <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">{sampleFx.busy ? `processing ${sampleFx.progress}%` : sampleFx.previewActive ? 'preview active' : 'ready'}</span>
            <div className="h-4 w-px bg-[var(--mpc-border)]" />
            <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => engineActions.setVst3Editor(`samplefx-${sampleFx.fxId}`, true)} disabled={sampleFx.busy}>Native Editor</button>
            <button type="button" className={`hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] ${sampleFx.keepTail ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`} onClick={() => setSampleFx((p) => ({ ...p, keepTail: !p.keepTail }))} disabled={sampleFx.busy} title="Include plugin tail/reverb when rendering">{sampleFx.keepTail ? 'Keep Tail' : 'Trim Tail'}</button>
            <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-accent)]" onClick={() => engineActions.processSampleFx(sampleFx.fxId!, false, sampleFx.keepTail)} disabled={sampleFx.busy}>{sampleFx.busy ? `Working ${sampleFx.progress}%` : 'Audition'}</button>
            <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)]" onClick={() => engineActions.processSampleFx(sampleFx.fxId!, true, sampleFx.keepTail)} disabled={sampleFx.busy}>Apply to Editor</button>
            <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => engineActions.closeSampleFx(sampleFx.fxId!, true)} disabled={sampleFx.busy}>Cancel</button>
            <SampleFxControls instanceId={`samplefx-${sampleFx.fxId}`} onClose={() => engineActions.closeSampleFx(sampleFx.fxId!, true)} />
          </div>
        )}

        <Show section="editor.toolbar">
        <EditorToolbar
          mode={mode}
          onModeChange={setMode}
          slices={regions}
          onSlicesChange={setRegions}
          gridDivisions={gridDivisions}
          onGridDivisionsChange={setGridDivisions}
          sensitivity={sensitivity}
          onSensitivityChange={setSensitivity}
          onDetect={detect}
          onZoomOut={() => zoom(1.35)}
          onZoomIn={() => zoom(1 / 1.35)}
          onFit={fitView}
          snapToZero={snapToZero}
          onSnapToZeroChange={setSnapToZero}
          sample={sample}
          selected={selected}
          selection={selection}
          memory={memory}
        />
        </Show>

        <div className="min-h-0 flex-1">
          <WaveformCanvas
            sample={sample}
            peaks={peaks}
            slices={slices}
            view={view}
            playheadFrame={playheadFrame}
            selectedSlice={selectedSlice}
            selection={selection}
            snapToZero={snapToZero}
            onViewChange={setView}
            onSelectSlice={engineActions.selectSlice}
            onSelectionChange={setSelection}
            onPreviewSlices={setLocalSlices}
            onCommitSlices={engineActions.commitSlices}
            onAuditionSlice={engineActions.auditionSlice}
          />
        </div>

        <Show section="editor.minimap">
        <WaveformMinimap
          sample={sample}
          peaks={peaks}
          slices={slices}
          view={view}
          onViewChange={setView}
        />
        </Show>

        <Show section="editor.sliceStrip">
        <SliceStrip
          sample={sample}
          slices={slices}
          selected={selectedSlice}
          pads={pads}
          bank={commitBank}
          onSelect={engineActions.selectSlice}
          onAudition={engineActions.auditionSlice}
          onRotate={(direction) => {
            if (slices.length === 0) return;
            const current = selectedSlice ?? 0;
            const next = (current + direction + slices.length) % slices.length;
            engineActions.selectSlice(next);
            engineActions.auditionSlice(next);
          }}
        />
        </Show>

        <Show section="editor.bankStrip">
        <BankPadStrip
          bank={commitBank}
          pads={pads}
          commitStart={startPad}
          commitCount={slices.length}
          onSelectPad={engineActions.selectPad}
        />
        </Show>
      </div>

      <ShowAny sections={['editor.inspector', 'editor.chopPad', 'editor.sampleEdit']}>
      <div className="flex w-[300px] shrink-0 flex-col gap-2 overflow-y-auto pr-0.5">
        <Show section="editor.inspector">
        <EditorInspector
          slices={slices}
          commitBank={commitBank}
          startPad={startPad}
          programMode={programMode}
          autoCommit={autoCommitPref}
          autoRoute={autoRoute}
          onCommitBankChange={(b) => { setHFullTarget(null); setCommitBank(b); }}
          onStartPadChange={(p) => { setHFullTarget(null); setStartPad(p); }}
          onAutoCommitChange={setAutoCommit}
          onAutoRouteChange={setAutoRoute}
          onProgramModeChange={(mode) => engineActions.setProgramMode(mode)}
          onCommit={() => commitProgramToPads({ advanceStartPad: true })}
          onSendSlices={sendSlicesToPianoRoll}
          selectedSlice={selectedSlice}
          commitBlocked={hFullActive}
          commitBlockedMessage={hFullActive && hFullTarget ? `Bank ${hFullTarget.bank} full — pick a target` : undefined}
          commitSuggestion={hFullSuggestion}
          onApplySuggestion={applyHFullSuggestion}
          onRenameSlice={renameSlice}
        />
        </Show>

        <Show section="editor.chopPad">
        <div className="instrument-panel rounded-lg p-3">
          <button
            type="button"
            onPointerDown={tapChop}
            className="group relative flex h-32 w-full select-none flex-col items-center justify-center overflow-hidden rounded-xl border border-[var(--mpc-console-metal)] transition-[transform,box-shadow,filter] duration-75 focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-[var(--mpc-accent)]/70 active:translate-y-[1px] active:brightness-110"
            style={{
              background: 'radial-gradient(circle at 50% 35%, var(--mpc-border) 0%, var(--mpc-border) 45%, var(--mpc-elevated) 100%)',
              boxShadow: 'inset 0 1px 0 rgba(255,255,255,0.08), inset 0 -10px 24px rgba(0,0,0,0.35), 0 10px 24px rgba(0,0,0,0.25)',
            }}
            aria-label="Tap to chop at playhead"
            title="Tap to split at playhead. Each chop auto-assigns to the next pad in drum programs."
          >
            <div className="pointer-events-none absolute inset-x-8 top-2 h-px bg-white/10" />
            <span
              className="pointer-events-none absolute inset-0 opacity-[0.07] mix-blend-overlay"
              style={{
                backgroundImage:
                  "url(\"data:image/svg+xml,%3Csvg viewBox='0 0 120 120' xmlns='http://www.w3.org/2000/svg'%3E%3Cfilter id='n'%3E%3CfeTurbulence type='fractalNoise' baseFrequency='1.1' numOctaves='2' stitchTiles='stitch'/%3E%3C/filter%3E%3Crect width='100%25' height='100%25' filter='url(%23n)'/%3E%3C/svg%3E\")",
              }}
            />
            <span className="pointer-events-none absolute inset-2.5 rounded-lg border border-white/[0.04]" />
            <div className="silkscreen text-[11px] text-[var(--mpc-muted)]">tap</div>
            <div className="mt-1 font-mono-tech text-[28px] font-semibold tracking-[0.08em] text-[var(--mpc-text)] [text-shadow:0_2px_0_rgba(0,0,0,0.5)]">
              CHOP
            </div>
          </button>
          <div className="mt-2.5">
            <button
              type="button"
              onClick={quickChopAssign}
              disabled={!sample}
              className="hardware-btn w-full rounded-md py-2 text-[11px] font-medium text-[var(--mpc-accent)] disabled:opacity-40"
              style={{ borderColor: 'rgba(232,163,61,0.45)', background: 'linear-gradient(180deg,rgba(232,163,61,0.14),rgba(232,163,61,0.06))' }}
              title={autoCommit ? 'Detect slices if needed, build the program on pads, and open Perform' : 'Detect slices if needed (auto-commit is off — press Build to write pads)'}
            >
              Chop &amp; Build Program
            </button>
          </div>
        </div>
        </Show>

        <Show section="editor.sampleEdit">
        <Panel title="Sample edit" collapsible>
          <div className="mb-2 rounded border border-[rgba(255,255,255,0.06)] bg-[rgba(0,0,0,0.12)] p-2">
            <div className="flex items-center justify-between gap-2 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
              <span>Range: {selection ? 'selection' : selected ? `slice ${String(selected.index + 1).padStart(2, '0')}` : 'whole sample'}</span>
              <span>{Math.max(0, activeEnd - activeStart)} smp</span>
            </div>
            <div className="mt-1.5 grid grid-cols-2 gap-1.5">
              <label className="flex items-center gap-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
                start
                <input
                  type="number"
                  min={0}
                  max={Math.max(0, (sample?.frames ?? 1) - 1)}
                  value={Math.round(activeStart)}
                  disabled={!sample}
                  onChange={(e) => {
                    if (!sample) return;
                    const nextStart = clamp(Math.round(Number(e.target.value) || 0), 0, sample.frames - 1);
                    const nextEnd = Math.max(nextStart + 1, Math.round(activeEnd));
                    setSelection({ start: nextStart, end: Math.min(sample.frames, nextEnd) });
                  }}
                  className="w-full rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[10px] text-[var(--mpc-text)] focus-ring disabled:opacity-40"
                />
              </label>
              <label className="flex items-center gap-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
                end
                <input
                  type="number"
                  min={1}
                  max={sample?.frames ?? 1}
                  value={Math.round(activeEnd)}
                  disabled={!sample}
                  onChange={(e) => {
                    if (!sample) return;
                    const nextEnd = clamp(Math.round(Number(e.target.value) || 0), 1, sample.frames);
                    const nextStart = Math.min(nextEnd - 1, Math.round(activeStart));
                    setSelection({ start: Math.max(0, nextStart), end: nextEnd });
                  }}
                  className="w-full rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[10px] text-[var(--mpc-text)] focus-ring disabled:opacity-40"
                />
              </label>
            </div>
            <div className="mt-1.5 grid grid-cols-7 gap-1">
              <button type="button" disabled={!activeRange} onClick={() => auditioning ? stopAudition() : auditionSelection()} className={"hardware-btn rounded px-1 py-1 text-[10px] disabled:opacity-40 " + (auditioning ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]')}>{auditioning ? 'Stop' : 'Aud'}</button>
              <button type="button" disabled={!activeRange} onClick={zoomToSelection} className="hardware-btn rounded px-1 py-1 text-[10px] text-[var(--mpc-muted)] disabled:opacity-40">Zoom</button>
              <button type="button" disabled={!selection} onClick={selectionToSlice} className="hardware-btn rounded px-1 py-1 text-[10px] text-[var(--mpc-muted)] disabled:opacity-40">Sel→Slice</button>
              <button type="button" disabled={!selection} onClick={() => setSelection(null)} className="hardware-btn rounded px-1 py-1 text-[10px] text-[var(--mpc-muted)] disabled:opacity-40">Clear</button>
              <button type="button" disabled={!activeRange} onClick={() => setAuditionLoop((v) => !v)} className={"hardware-btn rounded px-1 py-1 text-[10px] disabled:opacity-40 " + (auditionLoop ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]')} title="Loop the audition in place — never touches the song or its loop points">Loop</button>
              <button type="button" disabled={undoDepth <= 0} onClick={() => { engineActions.undoSampleEdit(); }} className="hardware-btn rounded px-1 py-1 text-[10px] text-[var(--mpc-muted)] disabled:opacity-40" title="Undo last destructive sample edit (up to 8 levels)">Undo</button>
              <button type="button" disabled={redoDepth <= 0} onClick={() => { engineActions.redoSampleEdit(); }} className="hardware-btn rounded px-1 py-1 text-[10px] text-[var(--mpc-muted)] disabled:opacity-40" title="Redo last undone sample edit (up to 8 levels)">Redo</button>
            </div>
          </div>
          <div className="grid grid-cols-3 gap-1.5">
            {([
              ['Normalize', () => runDestructiveEdit('Normalize', (range) => engineActions.editSample('normalize', range.start, range.end)), 'Normalize the active range (selection or selected slice)'],
              ['Reverse', () => runDestructiveEdit('Reverse', (range) => engineActions.editSample('reverse', range.start, range.end)), 'Reverse active range'],
              ['Fade In', () => runDestructiveEdit('Fade In', (range) => engineActions.editSample('fadeIn', range.start, range.end)), 'Fade in active range'],
              ['Fade Out', () => runDestructiveEdit('Fade Out', (range) => engineActions.editSample('fadeOut', range.start, range.end)), 'Fade out active range'],
              ['Silence', () => runDestructiveEdit('Silence', (range) => engineActions.editSample('silence', range.start, range.end)), 'Silence active range'],
              ['Delete', () => runDestructiveEdit('Delete', (range) => engineActions.editSample('delete', range.start, range.end)), 'Delete active range from sample'],
              ['Crop', () => runDestructiveEdit('Crop/Trim', (range) => engineActions.editSample('trim', range.start, range.end)), 'Crop/Trim sample to active range (keeps active range)'],
              ['Extract', () => runDestructiveEdit('Extract', (range) => engineActions.editSample('extract', range.start, range.end)), 'Extract active range as new sample'],
              ['Copy', () => engineActions.editSample('copy'), 'Copy sample'],
              ['Mono', () => runDestructiveEdit('Stereo→Mono', () => engineActions.editSample('stereoToMono')), 'Convert to mono'],
              ['Bit Red', () => runDestructiveEdit('Bit Reduce', () => engineActions.editSample('bitReduce', 8)), 'Bit-reduce sample'],
              ['Detect BPM', () => engineActions.editSample('detectBpm'), 'Detect sample BPM'],
            ] as const).map(([label, fn, title]) => (
              <button key={label} type="button" onClick={fn} title={title} className="hardware-btn rounded px-1.5 py-1 text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-text)]">
                {label}
              </button>
            ))}
          </div>
          <div className="mt-2 flex items-center gap-2">
            <label className="flex items-center gap-1 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
              gain
              <input type="number" step="0.5" value={editGainDb} onChange={(e) => setEditGainDb(Number(e.target.value) || 0)} className="w-16 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[var(--mpc-text)] focus-ring" />
              <span>dB</span>
            </label>
            <button type="button" onClick={() => runDestructiveEdit('Gain', (range) => engineActions.editSample('gain', editGainDb, range.start, range.end))} className="hardware-btn rounded px-2 py-1 text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-text)]">Apply</button>
          </div>
          <div className="mt-2 flex items-center gap-2">
            <label className="flex items-center gap-1 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
              pitch
              <input type="number" step="0.1" value={editPitchSemi} onChange={(e) => setEditPitchSemi(Number(e.target.value) || 0)} className="w-16 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[var(--mpc-text)] focus-ring" />
              <span>st</span>
            </label>
            <button type="button" onClick={() => runDestructiveEdit('Pitch Shift', () => engineActions.editSample('pitchShift', editPitchSemi))} className="hardware-btn rounded px-2 py-1 text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-text)]">Shift</button>
          </div>
          <div className="mt-2 flex items-center gap-2">
            <label className="flex items-center gap-1 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
              stretch
              <input type="number" step="0.01" min="0.25" max="4" value={editStretchRatio} onChange={(e) => setEditStretchRatio(Number(e.target.value) || 1)} className="w-16 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[var(--mpc-text)] focus-ring" />
              <span>x</span>
            </label>
            <button type="button" onClick={() => runDestructiveEdit('Time Stretch', () => engineActions.editSample('timeStretch', editStretchRatio))} className="hardware-btn rounded px-2 py-1 text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-text)]">Stretch</button>
          </div>
        </Panel>
        </Show>
      </div>
      </ShowAny>
      {commitToast && (
        <div className="pointer-events-none absolute bottom-4 right-4 z-20 max-w-[420px] rounded-md border border-[rgba(232,163,61,0.35)] bg-[rgba(20,18,16,0.94)] px-3 py-2 font-mono-tech text-[11px] text-[var(--mpc-text)] shadow-[0_8px_24px_rgba(0,0,0,0.35)]">
          <span className="text-[var(--mpc-accent)]">{commitToast.title}</span>
          <span className="ml-2 text-[var(--mpc-muted)]">{commitToast.message}</span>
        </div>
      )}
    </div>
  );
}
