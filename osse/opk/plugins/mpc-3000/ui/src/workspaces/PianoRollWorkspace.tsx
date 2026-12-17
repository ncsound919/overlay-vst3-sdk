import { useCallback, useEffect, useMemo, useRef, useState, type MouseEvent as ReactMouseEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { Copy, Grid2X2, Magnet, Scissors, Trash2 } from 'lucide-react';
import { Show } from '../components/layout/Visibility';
import { TimingCorrect } from '../components/sequencer/TimingCorrect';
import { engineActions } from '../hooks/useEngine';
import { useVisible } from '../lib/preferences';
import { clamp } from '../lib/format';
import { bankOffset, padLabel } from '../lib/pads';
import { arpeggiateNotes, pasteNotes, strumNotes, type PasteMode } from '../lib/noteTools';
import { getRouteTargets, resolveMixerChannelId } from '../lib/routing';
import { sessionTakeInfo } from '../lib/sessionTakes';
import { useEngineState } from '../state/store';
import type { NoteEvent, Pattern } from '../types/protocol';

const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const SNAP_OPTIONS = [0.125, 0.25, 0.5, 1, 1 / 3];
const SNAP_LABELS: Record<string, string> = { '0.125': '1/32', '0.25': '1/16', '0.5': '1/8', '1': '1/4', '0.3333333333333333': '1/3' };

function midiName(n: number): string { const o = Math.floor(n / 12) - 1; return `${NOTE_NAMES[n % 12]}${o}`; }
function uid(): string { return `n-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 7)}`; }
function snap(v: number, g: number): number { return Math.round(v / g) * g; }
function snapLabel(v: number): string { return SNAP_LABELS[String(v)] ?? String(v); }

const SCALE_INTERVALS: Record<string, number[]> = {
  major: [0, 2, 4, 5, 7, 9, 11],
  minor: [0, 2, 3, 5, 7, 8, 10],
  pentatonic: [0, 2, 4, 7, 9],
};
function inScale(pitch: number, root: number, mode: string): boolean {
  if (mode === 'off') return true;
  const ints = SCALE_INTERVALS[mode] ?? [];
  return ints.includes(((pitch % 12) - root + 12) % 12);
}
function snapPitchToScale(pitch: number, root: number, mode: string): number {
  if (mode === 'off') return pitch;
  if (inScale(pitch, root, mode)) return pitch;
  for (let d = 1; d < 12; d++) {
    const up = pitch + d; const dn = pitch - d;
    if (up <= 127 && inScale(up, root, mode)) return up;
    if (dn >= 0 && inScale(dn, root, mode)) return dn;
  }
  return pitch;
}

type LaneKind = 'velocity' | 'pan' | 'release' | 'cc74' | 'auto';
type AutoPointDrag = { laneId: string; index: number; startY: number; startBeat: number; originValue: number };
type DragMode =
  | { kind: 'move' | 'resize'; noteIds: string[]; startX: number; startY: number; origin: Record<string, NoteEvent>; copy?: boolean; copied?: boolean }
  | { kind: 'paint'; pitch: number; lastBeat: number }
  | { kind: 'erase'; lastBeat: number; lastPitch: number }
  | { kind: 'pan'; startX: number; startY: number; scrollLeft: number; scrollTop: number }
  | { kind: 'box'; startX: number; startY: number; x: number; y: number; additive: boolean }
  | { kind: 'lane'; lane: LaneKind; noteIds: string[]; startY: number; origin: Record<string, number> }
  | { kind: 'auto'; laneId: string; pointIndices: number[]; startX: number; startY: number; origins: Record<number, { beat: number; value: number; handleIn?: {beat:number;value:number}; handleOut?: {beat:number;value:number} }> }
  | { kind: 'auto-box'; startX: number; startY: number; x: number; y: number; additive: boolean }
  | { kind: 'auto-handle'; laneId: string; pointIndex: number; handle: 'in' | 'out'; startX: number; startY: number; origin: { beat: number; value: number } }
  | null;

export function PianoRollWorkspace() {
  const sequencer = useEngineState((s) => s.sequencer);
  const transport = useEngineState((s) => s.transport);
  const pads = useEngineState((s) => s.pads);
  const project = useEngineState((s) => s.project);
  const mixer = useEngineState((s) => s.mixer);
  const synths = useEngineState((s) => s.synths);
  const notationReport = useEngineState((s) => s.notationReport);
  const notationPatternId = useEngineState((s) => s.notationPatternId);
  const sessionPlayerResult = useEngineState((s) => s.sessionPlayerResult);
  const engineActiveNotes = useEngineState((s) => s.activeNotes);
  const activePlaybackNoteIds = useEngineState((s) => s.activePlaybackNoteIds);
  // Select is the default, because a piano roll that adds a note on every click
  // is hostile: picking, moving and boxing come first, drawing is a tool.
  const [tool, setTool] = useState<'draw' | 'select'>('select');
  const [snapBeat, setSnapBeat] = useState(0.25);
  const [selected, setSelected] = useState<Set<string>>(new Set());
  const [drag, setDrag] = useState<DragMode>(null);
  /** Note whose right edge is under the pointer, so the resize affordance shows. */
  const [hoverEdge, setHoverEdge] = useState<string | null>(null);
  const [clipboard, setClipboard] = useState<NoteEvent[]>([]);
  const [pasteMode, setPasteMode] = useState<PasteMode>('merge');
  const [showGhost, setShowGhost] = useState(true);
  const [ghostSource, setGhostSource] = useState<string>('all'); // 'all' | patternId
  const [scaleRoot, setScaleRoot] = useState(0); // C
  const [scaleMode, setScaleMode] = useState<'off' | 'major' | 'minor' | 'pentatonic'>('off');
  const [foldScale, setFoldScale] = useState(false);
  const [activeLane, setActiveLane] = useState<LaneKind>('velocity');
  const [selectedAutoLaneId, setSelectedAutoLaneId] = useState<string>('');
  const [selectedAutoPoints, setSelectedAutoPoints] = useState<Set<number>>(new Set());
  const [midiChannel, setMidiChannel] = useState(1);
  const [midiTrack, setMidiTrack] = useState(0);
  const [gmDrumMap, setGmDrumMap] = useState(true);
  const [importToNewPattern, setImportToNewPattern] = useState(false);
  const [genStyleId, setGenStyleId] = useState('classic-melody');
  const [genSeed, setGenSeed] = useState(1);
  const [genRole, setGenRole] = useState<'melody' | 'counterline' | 'chords' | 'arpeggio' | 'bass'>('melody');
  const [showAdvanced, setShowAdvanced] = useState(false);
  const showAdvancedVisible = useVisible('pianoroll.advanced');
  const [beatW, setBeatW] = useState(72);
  const [rowH, setRowH] = useState(22);
  const [followPlayhead, setFollowPlayhead] = useState(true);
  const [auditionNotes, setAuditionNotes] = useState(true);
  const [showMappedPadsOnly, setShowMappedPadsOnly] = useState(false);
  const gridRef = useRef<HTMLDivElement | null>(null);
  const scrollRef = useRef<HTMLDivElement | null>(null);
  const velScrollRef = useRef<HTMLDivElement | null>(null);
  const beatWRef = useRef(72);
  const pinchRef = useRef<{ dist: number; beatW: number; scrollLeft: number; scrollTop: number; midX: number; midY: number } | null>(null);
  const historyRef = useRef<Pattern[]>([]);
  const futureRef = useRef<Pattern[]>([]);
  const midiFileRef = useRef<HTMLInputElement | null>(null);

  const pattern = useMemo<Pattern | undefined>(() =>
    sequencer.patterns.find((p) => p.id === sequencer.selectedPatternId) ?? sequencer.patterns[0],
  [sequencer.patterns, sequencer.selectedPatternId]);

  useEffect(() => {
    if (!pattern) return;
    setScaleRoot(pattern.scaleRoot ?? 0);
    setScaleMode((pattern.scaleMode as any) ?? 'off');
    setFoldScale(!!pattern.foldScale);
  }, [pattern?.id]);

  const updatePatternMeta = useCallback((patch: Partial<Pattern>) => {
    if (!pattern) return;
    historyRef.current.push({ ...pattern, notes: pattern.notes.map((n) => ({ ...n })), automationLanes: pattern.automationLanes?.map((l) => ({ ...l, points: l.points.map((pt) => ({ ...pt })) })) });
    if (historyRef.current.length > 128) historyRef.current.shift();
    futureRef.current = [];
    engineActions.upsertPattern({ ...pattern, ...patch });
  }, [pattern]);

  const notes = pattern?.notes ?? [];
  const lengthBeats = pattern?.lengthBeats ?? 16;
  const isDrum = pattern?.laneKind === 'drum';
  const keyW = 78;
  const bankOffsetValue = bankOffset(project.bank);
  const visiblePitches = useMemo(() => {
    if (isDrum) {
      const all = Array.from({ length: 16 }, (_, i) => i); // row 0 = bank pad 1
      if (!showMappedPadsOnly) return all;
      const used = new Set<number>();
      for (const n of notes) if (n.pitch >= 0 && n.pitch < 16) used.add(n.pitch);
      for (let i = 0; i < 16; i++) {
        const padIndex = bankOffsetValue + i;
        if (pads[padIndex]?.sliceIndex !== null && pads[padIndex]?.sliceIndex !== undefined) used.add(i);
      }
      const filtered = all.filter((p) => used.has(p));
      return filtered.length > 0 ? filtered : all;
    }
    const all: number[] = [];
    for (let p = 84; p >= 48; p--) { // C5 down to C3
      if (foldScale && scaleMode !== 'off' && !inScale(p, scaleRoot, scaleMode)) continue;
      all.push(p);
    }
    return all.length > 0 ? all : Array.from({ length: 24 }, (_, i) => 83 - i);
  }, [isDrum, foldScale, scaleMode, scaleRoot, showMappedPadsOnly, notes, pads, bankOffsetValue]);
  const rows = visiblePitches.length;
  const gridW = lengthBeats * beatW;
  const gridH = rows * rowH;

  const rowPitch = useCallback((row: number) => visiblePitches[row] ?? 0, [visiblePitches]);
  const rowLabel = (row: number) => {
    const p = rowPitch(row);
    if (!isDrum) return midiName(p);
    const padWithin = clamp(p, 0, 15);
    const padIndex = bankOffsetValue + padWithin;
    const pad = pads[padIndex];
    const slice = pad?.sliceIndex !== null && pad?.sliceIndex !== undefined ? ` S${pad.sliceIndex + 1}` : '';
    return `${padLabel(padIndex)}${slice}`;
  };
  const pitchToRow = useCallback((pitch: number) => {
    const idx = visiblePitches.indexOf(pitch);
    if (idx >= 0) return idx;
    // nearest visible row
    let best = 0; let bestD = Infinity;
    for (let i = 0; i < visiblePitches.length; i++) { const d = Math.abs(visiblePitches[i] - pitch); if (d < bestD) { bestD = d; best = i; } }
    return best;
  }, [visiblePitches]);

  const clonePattern = (p: Pattern): Pattern => ({ ...p, notes: p.notes.map((n) => ({ ...n })), automationLanes: p.automationLanes?.map((l) => ({ ...l, points: l.points.map((pt) => ({ ...pt })) })) });
  const pushHistory = useCallback(() => {
    if (!pattern) return;
    historyRef.current.push(clonePattern(pattern));
    if (historyRef.current.length > 128) historyRef.current.shift();
    futureRef.current = [];
  }, [pattern]);
  const setNotes = useCallback((next: NoteEvent[], recordHistory = true) => {
    if (!pattern) return;
    if (recordHistory) pushHistory();
    engineActions.setPatternNotes(pattern.id, next);
  }, [pattern, pushHistory]);
  const commitPattern = useCallback((next: Pattern, recordHistory = true) => {
    if (!pattern) return;
    if (recordHistory) pushHistory();
    engineActions.upsertPattern(next);
  }, [pattern, pushHistory]);
  const undo = useCallback(() => {
    if (!pattern || historyRef.current.length === 0) return;
    const prev = historyRef.current.pop()!;
    futureRef.current.push(clonePattern(pattern));
    engineActions.upsertPattern(prev);
  }, [pattern]);
  const redo = useCallback(() => {
    if (!pattern || futureRef.current.length === 0) return;
    const next = futureRef.current.pop()!;
    historyRef.current.push(clonePattern(pattern));
    engineActions.upsertPattern(next);
  }, [pattern]);
  const selectedNotes = useMemo(() => notes.filter((n) => selected.has(n.id)), [notes, selected]);
  const ghostNotes = useMemo(() => {
    if (!pattern) return [] as NoteEvent[];
    return sequencer.patterns
      .filter((p) => p.id !== pattern.id && p.laneKind === pattern.laneKind && (ghostSource === 'all' || p.id === ghostSource))
      .flatMap((p) => p.notes);
  }, [sequencer.patterns, pattern, ghostSource]);

  const beatFromX = useCallback((x: number) => clamp(snap(x / beatW, snapBeat), 0, Math.max(0, lengthBeats - snapBeat)), [beatW, snapBeat, lengthBeats]);
  const pitchFromY = useCallback((y: number) => rowPitch(clamp(Math.floor(y / rowH), 0, rows - 1)), [rowPitch, rowH, rows]);

  const getGridPoint = (e: { clientX: number; clientY: number }) => {
    const el = scrollRef.current;
    if (!el) return { x: 0, y: 0 };
    const r = el.getBoundingClientRect();
    // The beat ruler lives above the scroller, not inside it, so the grid's own
    // top edge is the origin. Subtracting a ruler height here shifted every hit
    // test up by about two rows.
    return { x: e.clientX - r.left - keyW + el.scrollLeft, y: e.clientY - r.top + el.scrollTop };
  };

  const auditionPitch = useCallback((pitch: number, velocity = 100) => {
    if (!auditionNotes) return;
    if (isDrum) {
      const padIndex = bankOffsetValue + clamp(pitch, 0, 15);
      engineActions.triggerPad(padIndex, velocity);
    } else {
      const channelId = pattern?.channelId ?? 'synth';
      const n = clamp(pitch, 0, 127);
      engineActions.synthNote(n, clamp(velocity, 1, 127), true, channelId);
      window.setTimeout(() => engineActions.synthNote(n, 0, false, channelId), 120);
    }
  }, [auditionNotes, isDrum, bankOffsetValue, pattern?.channelId]);

  const deleteSelected = useCallback(() => {
    if (selected.size === 0) return;
    setNotes(notes.filter((n) => !selected.has(n.id)));
    setSelected(new Set());
  }, [notes, selected, setNotes]);

  const quantizeSelected = useCallback(() => {
    const target = selected.size > 0 ? selected : new Set(notes.map((n) => n.id));
    setNotes(notes.map((n) => target.has(n.id) ? { ...n, startBeat: clamp(snap(n.startBeat, snapBeat), 0, lengthBeats - n.lengthBeat) } : n));
  }, [notes, selected, setNotes, snapBeat, lengthBeats]);

  const duplicateSelected = useCallback(() => {
    const src = selected.size > 0 ? notes.filter((n) => selected.has(n.id)) : [];
    if (src.length === 0) return;
    const minBeat = Math.min(...src.map((n) => n.startBeat));
    const shifted = src.map((n) => ({ ...n, id: uid(), startBeat: clamp(n.startBeat + Math.max(snapBeat, 1), 0, lengthBeats - n.lengthBeat) }));
    setNotes([...notes, ...shifted]);
    setSelected(new Set(shifted.map((n) => n.id)));
  }, [notes, selected, setNotes, snapBeat, lengthBeats]);

  const copySelected = useCallback(() => {
    const src = notes.filter((n) => selected.has(n.id));
    if (src.length === 0) return;
    const minBeat = Math.min(...src.map((n) => n.startBeat));
    setClipboard(src.map((n) => ({ ...n, startBeat: n.startBeat - minBeat })));
  }, [notes, selected]);

  const pasteClipboard = useCallback(() => {
    if (clipboard.length === 0) return;
    const base = snap(transport.positionBeats % lengthBeats, snapBeat);
    const next = pasteNotes(notes, clipboard, base, lengthBeats, pasteMode, uid);
    setNotes(next);
    // Placed notes always get fresh ids; kept/shifted notes keep theirs.
    const before = new Set(notes.map((n) => n.id));
    setSelected(new Set(next.filter((n) => !before.has(n.id)).map((n) => n.id)));
  }, [clipboard, notes, setNotes, transport.positionBeats, lengthBeats, snapBeat, pasteMode]);

  const toolTarget = useCallback(() => (selected.size > 0 ? selected : new Set(notes.map((n) => n.id))), [notes, selected]);
  const strumSelected = useCallback(() => {
    setNotes(strumNotes(notes, toolTarget()));
  }, [notes, toolTarget, setNotes]);
  const arpSelected = useCallback(() => {
    setNotes(arpeggiateNotes(notes, toolTarget(), lengthBeats));
  }, [notes, toolTarget, lengthBeats, setNotes]);
  const humanizeSelected = useCallback(() => {
    const target = toolTarget();
    setNotes(notes.map((n) => {
      if (!target.has(n.id)) return n;
      const t = (Math.random() - 0.5) * 0.03;
      const v = Math.round((Math.random() - 0.5) * 18);
      return { ...n, startBeat: clamp(n.startBeat + t, 0, Math.max(0, lengthBeats - n.lengthBeat)), velocity: clamp(n.velocity + v, 1, 127) };
    }));
  }, [notes, toolTarget, setNotes, lengthBeats]);

  const toggleMuteSelected = useCallback(() => {
    if (selected.size === 0) return;
    const allMuted = notes.filter((n) => selected.has(n.id)).every((n) => n.mute);
    setNotes(notes.map((n) => selected.has(n.id) ? { ...n, mute: !allMuted } : n));
  }, [notes, selected, setNotes]);

  const legatoSelected = useCallback(() => {
    const targetIds = toolTarget();
    const byPitch = new Map<number, NoteEvent[]>();
    for (const n of notes) {
      if (!targetIds.has(n.id)) continue;
      const arr = byPitch.get(n.pitch) ?? []; arr.push(n); byPitch.set(n.pitch, arr);
    }
    const next = new Map<string, NoteEvent>();
    for (const arr of byPitch.values()) {
      arr.sort((a, b) => a.startBeat - b.startBeat);
      for (let i = 0; i < arr.length; i++) {
        const n = arr[i];
        const nxt = arr[i + 1];
        if (nxt) next.set(n.id, { ...n, lengthBeat: Math.max(snapBeat, nxt.startBeat - n.startBeat) });
      }
    }
    if (next.size === 0) return;
    setNotes(notes.map((n) => next.get(n.id) ?? n));
  }, [notes, toolTarget, setNotes, snapBeat]);

  const applySwingSelected = useCallback(() => {
    const target = toolTarget();
    const swingAmt = clamp((transport.swing - 50) / 100, 0, 0.45); // 0 at 50%, up to ~0.45
    const grid = 0.5; // 8th note swing
    setNotes(notes.map((n) => {
      if (!target.has(n.id)) return n;
      const step = Math.floor(n.startBeat / grid);
      const isOff = step % 2 === 1;
      if (!isOff) return n;
      return { ...n, startBeat: clamp(n.startBeat + swingAmt * grid, 0, Math.max(0, lengthBeats - n.lengthBeat)) };
    }));
  }, [notes, toolTarget, setNotes, transport.swing, lengthBeats]);

  const exportMidi = useCallback(() => {
    if (!pattern) return;
    const ppq = 480;
    const ch = clamp(midiChannel - 1, 0, 15);
    const vlq = (n: number) => { let v = n & 0x7f; const bytes = [v]; while ((n >>= 7) > 0) { v = n & 0x7f; bytes.unshift(v | 0x80); } return bytes; };
    const u16 = (n: number) => [(n >> 8) & 0xff, n & 0xff];
    const u32 = (n: number) => [(n >> 24) & 0xff, (n >> 16) & 0xff, (n >> 8) & 0xff, n & 0xff];
    const textMeta = (type: number, text: string) => [0, 0xff, type, ...vlq(text.length), ...Array.from(text).map((c) => c.charCodeAt(0) & 0xff)];
    const trackChunk = (data: number[]) => [0x4d,0x54,0x72,0x6b, ...u32(data.length), ...data];

    // Conductor track
    const conductor: number[] = [];
    const mpqn = Math.round(60000000 / Math.max(1, transport.tempo));
    conductor.push(...textMeta(0x03, 'Conductor'));
    conductor.push(0, 0xff, 0x58, 4, 4, 2, 24, 8); // 4/4
    conductor.push(0, 0xff, 0x51, 3, (mpqn >> 16) & 0xff, (mpqn >> 8) & 0xff, mpqn & 0xff);
    conductor.push(0, 0xff, 0x2f, 0);

    // Instrument track
    const inst: number[] = [];
    inst.push(...textMeta(0x03, pattern.name));
    inst.push(...textMeta(0x21, `ch${midiChannel}`));

    type MidiEv = { tick: number; order: number; data: number[] };
    const evs: MidiEv[] = [];
    for (const n of pattern.notes) {
      const pitch = pattern.laneKind === 'drum' ? clamp((gmDrumMap ? 36 : 0) + n.pitch, 0, 127) : clamp(n.pitch, 0, 127);
      const start = Math.max(0, Math.round(n.startBeat * ppq));
      const end = Math.max(start + 1, Math.round((n.startBeat + Math.max(1 / ppq, n.lengthBeat)) * ppq));
      const vel = clamp(n.velocity, 1, 127);
      evs.push({ tick: start, order: 1, data: [0x90 | ch, pitch, vel] });
      evs.push({ tick: end, order: 0, data: [0x80 | ch, pitch, 0] });
      // per-note CC74
      const cc74 = clamp(Math.round(n.cc74 ?? 0), 0, 127);
      if (cc74 > 0) evs.push({ tick: start, order: 0.5, data: [0xB0 | ch, 74, cc74] });
    }
    // Automation lanes -> CC events (if target is cc:N)
    for (const lane of (pattern.automationLanes ?? [])) {
      if (lane.enabled === false) continue;
      const m = /^cc:(\d+)$/i.exec(lane.target.trim());
      if (!m) continue;
      const ccNum = clamp(Number(m[1]), 0, 127);
      for (const pt of lane.points) {
        const tick = Math.max(0, Math.round(pt.beat * ppq));
        const val = clamp(Math.round(clamp(pt.value, 0, 1) * 127), 0, 127);
        evs.push({ tick, order: 0.4, data: [0xB0 | ch, ccNum, val] });
      }
    }
    evs.sort((a, b) => a.tick - b.tick || a.order - b.order);
    let last = 0;
    for (const e of evs) { const dt = Math.max(0, e.tick - last); last = e.tick; inst.push(...vlq(dt), ...e.data); }
    inst.push(0, 0xff, 0x2f, 0);

    const header = [0x4d,0x54,0x68,0x64, ...u32(6), ...u16(1), ...u16(2), ...u16(ppq)];
    const blob = new Blob([new Uint8Array([...header, ...trackChunk(conductor), ...trackChunk(inst)])], { type: 'audio/midi' });
    const a = document.createElement('a'); a.href = URL.createObjectURL(blob); a.download = `${pattern.name.replace(/[^a-z0-9_-]+/gi,'_')}.mid`; a.click(); URL.revokeObjectURL(a.href);
  }, [pattern, transport.tempo, midiChannel, gmDrumMap]);

  const exportAllMidi = useCallback(() => {
    if (sequencer.patterns.length === 0) return;
    const ppq = 480;
    const vlq = (n: number) => { let v = n & 0x7f; const bytes = [v]; while ((n >>= 7) > 0) { v = n & 0x7f; bytes.unshift(v | 0x80); } return bytes; };
    const u16 = (n: number) => [(n >> 8) & 0xff, n & 0xff];
    const u32 = (n: number) => [(n >> 24) & 0xff, (n >> 16) & 0xff, (n >> 8) & 0xff, n & 0xff];
    const textMeta = (type: number, text: string) => [0, 0xff, type, ...vlq(text.length), ...Array.from(text).map((c) => c.charCodeAt(0) & 0xff)];
    const trackChunk = (data: number[]) => [0x4d,0x54,0x72,0x6b, ...u32(data.length), ...data];
    const conductor: number[] = [];
    const mpqn = Math.round(60000000 / Math.max(1, transport.tempo));
    conductor.push(...textMeta(0x03, 'Conductor'));
    conductor.push(0, 0xff, 0x58, 4, 4, 2, 24, 8);
    conductor.push(0, 0xff, 0x51, 3, (mpqn >> 16) & 0xff, (mpqn >> 8) & 0xff, mpqn & 0xff);
    conductor.push(0, 0xff, 0x2f, 0);
    const chunks: number[][] = [trackChunk(conductor)];
    sequencer.patterns.forEach((pat, idx) => {
      const ch = clamp(midiChannel - 1, 0, 15);
      const tr: number[] = [];
      tr.push(...textMeta(0x03, pat.name || `Pattern ${idx+1}`));
      type MidiEv = { tick: number; order: number; data: number[] };
      const evs: MidiEv[] = [];
      for (const n of pat.notes) {
        const pitch = pat.laneKind === 'drum' ? clamp((gmDrumMap ? 36 : 0) + n.pitch, 0, 127) : clamp(n.pitch, 0, 127);
        const start = Math.max(0, Math.round(n.startBeat * ppq));
        const end = Math.max(start + 1, Math.round((n.startBeat + Math.max(1 / ppq, n.lengthBeat)) * ppq));
        const vel = clamp(n.velocity, 1, 127);
        evs.push({ tick: start, order: 1, data: [0x90 | ch, pitch, vel] });
        evs.push({ tick: end, order: 0, data: [0x80 | ch, pitch, 0] });
      }
      for (const lane of (pat.automationLanes ?? [])) {
        if (lane.enabled === false) continue;
        const m = /^cc:(\d+)$/i.exec(lane.target.trim());
        if (!m) continue;
        const ccNum = clamp(Number(m[1]), 0, 127);
        for (const pt of lane.points) evs.push({ tick: Math.max(0, Math.round(pt.beat * ppq)), order: 0.4, data: [0xB0 | ch, ccNum, clamp(Math.round(clamp(pt.value,0,1)*127),0,127)] });
      }
      evs.sort((a,b)=>a.tick-b.tick||a.order-b.order);
      let last = 0; for (const e of evs) { const dt = Math.max(0, e.tick-last); last=e.tick; tr.push(...vlq(dt), ...e.data); }
      tr.push(0, 0xff, 0x2f, 0);
      chunks.push(trackChunk(tr));
    });
    const header = [0x4d,0x54,0x68,0x64, ...u32(6), ...u16(1), ...u16(chunks.length), ...u16(ppq)];
    const blob = new Blob([new Uint8Array([...header, ...chunks.flat()])], { type: 'audio/midi' });
    const a = document.createElement('a'); a.href = URL.createObjectURL(blob); a.download = `${(project?.name || 'project').replace(/[^a-z0-9_-]+/gi,'_')}_all.mid`; a.click(); URL.revokeObjectURL(a.href);
  }, [sequencer.patterns, transport.tempo, midiChannel, project?.name, gmDrumMap]);

  const exportArrangementMidi = useCallback(() => {
    const ppq = 480;
    const vlq = (n: number) => { let v = n & 0x7f; const bytes = [v]; while ((n >>= 7) > 0) { v = n & 0x7f; bytes.unshift(v | 0x80); } return bytes; };
    const u16 = (n: number) => [(n >> 8) & 0xff, n & 0xff];
    const u32 = (n: number) => [(n >> 24) & 0xff, (n >> 16) & 0xff, (n >> 8) & 0xff, n & 0xff];
    const textMeta = (type: number, text: string) => [0, 0xff, type, ...vlq(text.length), ...Array.from(text).map((c) => c.charCodeAt(0) & 0xff)];
    const trackChunk = (data: number[]) => [0x4d,0x54,0x72,0x6b, ...u32(data.length), ...data];
    const conductor: number[] = [];
    const mpqn = Math.round(60000000 / Math.max(1, transport.tempo));
    conductor.push(...textMeta(0x03, 'Conductor'));
    conductor.push(0, 0xff, 0x58, 4, 4, 2, 24, 8);
    conductor.push(0, 0xff, 0x51, 3, (mpqn >> 16) & 0xff, (mpqn >> 8) & 0xff, mpqn & 0xff);
    conductor.push(0, 0xff, 0x2f, 0);
    const chunks: number[][] = [trackChunk(conductor)];
    const byTrack = new Map<number, typeof sequencer.clips>();
    for (const c of sequencer.clips) { if (c.mute) continue; const arr = byTrack.get(c.trackIndex) ?? []; arr.push(c); byTrack.set(c.trackIndex, arr); }
    const trackIndices = [...byTrack.keys()].sort((a,b)=>a-b);
    const tracksToWrite = trackIndices.length > 0 ? trackIndices : [0];
    for (const ti of tracksToWrite) {
      const tr: number[] = [];
      tr.push(...textMeta(0x03, `Track ${ti+1}`));
      type MidiEv = { tick: number; order: number; data: number[] };
      const evs: MidiEv[] = [];
      const clips = byTrack.get(ti) ?? [];
      for (const clip of clips) {
        const pat = sequencer.patterns.find((p) => p.id === clip.patternId);
        if (!pat) continue;
        const ch = clamp(midiChannel - 1, 0, 15);
        for (const n of pat.notes) {
          const noteStart = n.startBeat - clip.offsetBeat;
          const noteEnd = noteStart + n.lengthBeat;
          if (noteEnd <= 0 || noteStart >= clip.lengthBeat) continue;
          const sBeat = clip.startBeat + Math.max(0, noteStart);
          const eBeat = clip.startBeat + Math.min(clip.lengthBeat, noteEnd);
          const pitch = pat.laneKind === 'drum' ? clamp((gmDrumMap ? 36 : 0) + n.pitch, 0, 127) : clamp(n.pitch, 0, 127);
          const start = Math.max(0, Math.round(sBeat * ppq));
          const end = Math.max(start + 1, Math.round(eBeat * ppq));
          const vel = clamp(n.velocity, 1, 127);
          evs.push({ tick: start, order: 1, data: [0x90 | ch, pitch, vel] });
          evs.push({ tick: end, order: 0, data: [0x80 | ch, pitch, 0] });
        }
      }
      evs.sort((a,b)=>a.tick-b.tick||a.order-b.order);
      let last = 0; for (const e of evs) { const dt = Math.max(0, e.tick-last); last=e.tick; tr.push(...vlq(dt), ...e.data); }
      tr.push(0, 0xff, 0x2f, 0);
      chunks.push(trackChunk(tr));
    }
    const header = [0x4d,0x54,0x68,0x64, ...u32(6), ...u16(1), ...u16(chunks.length), ...u16(ppq)];
    const blob = new Blob([new Uint8Array([...header, ...chunks.flat()])], { type: 'audio/midi' });
    const a = document.createElement('a'); a.href = URL.createObjectURL(blob); a.download = `${(project?.name || 'project').replace(/[^a-z0-9_-]+/gi,'_')}_arr.mid`; a.click(); URL.revokeObjectURL(a.href);
  }, [sequencer.clips, sequencer.patterns, transport.tempo, midiChannel, project?.name, gmDrumMap]);

  const importMidi = useCallback(async (file: File) => {
    if (!pattern) return;
    const buf = await file.arrayBuffer(); const d = new Uint8Array(buf);
    const readU16 = (o: number) => (d[o] << 8) | d[o+1];
    const readU32 = (o: number) => ((d[o]<<24)>>>0) | (d[o+1]<<16) | (d[o+2]<<8) | d[o+3];
    if (readU32(0) !== 0x4d546864) return;
    const ppq = readU16(12) || 480;
    let off = 14 + readU32(4); // skip header
    const notesOn = new Map<string, { tick: number; vel: number }>();
    const imported: NoteEvent[] = [];
    const ccLanes = new Map<number, { beat: number; value: number }[]>();
    let trackIndex = 0;
    while (off < d.length - 8) {
      if (readU32(off) !== 0x4d54726b) { off++; continue; }
      trackIndex++;
      const len = readU32(off + 4); off += 8; const end = Math.min(d.length, off + len);
      if (midiTrack > 0 && trackIndex !== midiTrack) { off = end; continue; }
      let tick = 0; let status = 0;
      while (off < end) {
        let dt = 0; let b = d[off++]; dt = b & 0x7f; if (b & 0x80) { b = d[off++]; dt = (dt << 7) | (b & 0x7f); if (b & 0x80) { b = d[off++]; dt = (dt << 7) | (b & 0x7f); if (b & 0x80) { b = d[off++]; dt = (dt << 7) | (b & 0x7f); } } }
        tick += dt;
        if (d[off] & 0x80) status = d[off++];
        const type = status & 0xf0;
        if (type === 0x90 || type === 0x80) {
          const pitch = d[off++]; const vel = d[off++];
          const ch = status & 0x0f;
          if (ch !== clamp(midiChannel - 1, 0, 15)) continue;
          const on = type === 0x90 && vel > 0;
          const key = `${ch}:${pitch}`;
          if (on) notesOn.set(key, { tick, vel });
          else {
            const prev = notesOn.get(key);
            if (prev) {
              notesOn.delete(key);
              const p = pattern.laneKind === 'drum' ? clamp(pitch - (gmDrumMap ? 36 : 0), 0, 127) : pitch;
              imported.push({ id: uid(), pitch: p, startBeat: prev.tick / ppq, lengthBeat: Math.max(1 / ppq, (tick - prev.tick) / ppq), velocity: prev.vel });
            }
          }
        } else if (type === 0xb0) {
          const ccNum = d[off++]; const ccVal = d[off++];
          const ch = status & 0x0f;
          if (ch !== clamp(midiChannel - 1, 0, 15)) continue;
          const arr = ccLanes.get(ccNum) ?? [];
          arr.push({ beat: tick / ppq, value: clamp(ccVal / 127, 0, 1) });
          ccLanes.set(ccNum, arr);
        } else if (type === 0xc0 || type === 0xd0) { off += 1; }
        else if (type === 0xe0 || type === 0xa0) { off += 2; }
        else if (status === 0xff) { off++; const mlen = d[off++]; off += mlen; }
        else if (status === 0xf0 || status === 0xf7) { let mlen = 0; let bb = d[off++]; mlen = bb & 0x7f; while (bb & 0x80) { bb = d[off++]; mlen = (mlen << 7) | (bb & 0x7f); } off += mlen; }
        else { off++; }
      }
      off = end;
    }
    if (imported.length > 0 || ccLanes.size > 0) {
      const nextNotes = imported.length > 0 ? imported.map((n) => ({ ...n, startBeat: clamp(n.startBeat, 0, Math.max(0, lengthBeats - n.lengthBeat)) })) : notes;
      const nextLanes = [...(pattern.automationLanes ?? [])];
      for (const [ccNum, pts] of ccLanes.entries()) {
        const target = `cc:${ccNum}`;
        const id = `al-import-${ccNum}`;
        const existingIdx = nextLanes.findIndex((l) => l.target === target);
        const lane = { id: existingIdx >= 0 ? nextLanes[existingIdx].id : id, target, points: pts.sort((a,b)=>a.beat-b.beat), enabled: true, curve: 'linear' as const };
        if (existingIdx >= 0) nextLanes[existingIdx] = { ...nextLanes[existingIdx], ...lane }; else nextLanes.push(lane);
      }
      if (importToNewPattern) {
        const newPat = { ...pattern, id: uid(), name: `${pattern.name} Import`, notes: nextNotes, automationLanes: nextLanes };
        engineActions.upsertPattern(newPat);
        engineActions.selectPattern(newPat.id);
      } else {
        commitPattern({ ...pattern, notes: nextNotes, automationLanes: nextLanes });
      }
    }
  }, [pattern, setNotes, lengthBeats, midiChannel, midiTrack, notes, commitPattern, importToNewPattern, gmDrumMap]);

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const tag = (e.target as HTMLElement | null)?.tagName?.toLowerCase();
      if (tag === 'input' || tag === 'textarea' || tag === 'select') return;
      if (e.key === 'Delete' || e.key === 'Backspace') {
        e.preventDefault();
        if (activeLane === 'auto' && selectedAutoPoints.size > 0 && pattern) {
          const lane = (pattern.automationLanes ?? []).find((l) => l.id === selectedAutoLaneId);
          if (lane) {
            const nextLanes = (pattern.automationLanes ?? []).map((l) => l.id !== lane.id ? l : { ...l, points: l.points.filter((_, i) => !selectedAutoPoints.has(i)) });
            updatePatternMeta({ automationLanes: nextLanes });
            setSelectedAutoPoints(new Set());
            return;
          }
        }
        deleteSelected();
      }
      if (e.key === 'Escape') { setSelected(new Set()); setSelectedAutoPoints(new Set()); }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'z' && !e.shiftKey) { e.preventDefault(); undo(); }
      if ((e.ctrlKey || e.metaKey) && (e.key.toLowerCase() === 'y' || (e.key.toLowerCase() === 'z' && e.shiftKey))) { e.preventDefault(); redo(); }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'd') { e.preventDefault(); duplicateSelected(); }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'c') { e.preventDefault(); copySelected(); }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'v') { e.preventDefault(); pasteClipboard(); }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'a') { e.preventDefault(); setSelected(new Set(notes.map((n) => n.id))); }
      if (e.key.toLowerCase() === 'q') { e.preventDefault(); quantizeSelected(); }
      if (e.key.toLowerCase() === 'm' && !e.ctrlKey && !e.metaKey) { e.preventDefault(); toggleMuteSelected(); }
      if (e.key.toLowerCase() === 'l' && !e.ctrlKey && !e.metaKey) { e.preventDefault(); legatoSelected(); }
      if (e.key.toLowerCase() === 'd' && !e.ctrlKey && !e.metaKey && !e.altKey) { e.preventDefault(); setTool('draw'); }
      if (e.key.toLowerCase() === 'v' && !e.ctrlKey && !e.metaKey && !e.altKey) { e.preventDefault(); setTool('select'); }
      if (e.key.toLowerCase() === 'f' && !e.ctrlKey && !e.metaKey && !e.altKey) { e.preventDefault(); setFollowPlayhead((v) => !v); }
      if (['ArrowLeft','ArrowRight','ArrowUp','ArrowDown'].includes(e.key) && selected.size > 0) {
        e.preventDefault();
        const step = e.shiftKey ? snapBeat * 4 : snapBeat;
        const dBeat = e.key === 'ArrowLeft' ? -step : e.key === 'ArrowRight' ? step : 0;
        const dPitch = e.key === 'ArrowUp' ? 1 : e.key === 'ArrowDown' ? -1 : 0;
        pushHistory();
        setNotes(notes.map((n) => selected.has(n.id) ? { ...n, startBeat: clamp(n.startBeat + dBeat, 0, Math.max(0, lengthBeats - n.lengthBeat)), pitch: clamp(n.pitch + dPitch, 0, 127) } : n));
      }
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [deleteSelected, duplicateSelected, copySelected, pasteClipboard, notes, quantizeSelected, undo, redo, toggleMuteSelected, legatoSelected, activeLane, selectedAutoPoints, pattern, selectedAutoLaneId, updatePatternMeta, selected, snapBeat, lengthBeats, pushHistory, setNotes]);

  const onGridPointerDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (!pattern) return;
    if (e.button === 2) {
      const { x, y } = getGridPoint(e);
      if (x < 0 || y < 0) return;
      // Hit-test on the raw beat. Snapping here made a click in the left half of
      // a short note land on the next grid step, i.e. miss the note.
      const beat = x / beatW;
      const pitch = pitchFromY(y);
      const hit = [...notes].reverse().find((n) => n.pitch === pitch && beat >= n.startBeat && beat < n.startBeat + n.lengthBeat);
      pushHistory();
      if (hit) {
        // Right-clicking one of several selected notes erases the whole selection.
        const doomed = selected.has(hit.id) && selected.size > 1 ? selected : new Set([hit.id]);
        setNotes(notes.filter((n) => !doomed.has(n.id)));
        setSelected((s) => { const n = new Set(s); doomed.forEach((id) => n.delete(id)); return n; });
      }
      // Keep dragging to erase everything the pointer sweeps over.
      setDrag({ kind: 'erase', lastBeat: beat, lastPitch: pitch });
      e.currentTarget.setPointerCapture?.(e.pointerId);
      return;
    }
    if (e.button !== 0) return;
    const { x, y } = getGridPoint(e);
    if (x < 0 || y < 0) return;
    const rawBeat = x / beatW;
    const beat = snap(rawBeat, snapBeat);
    const pitch = pitchFromY(y);
    const hit = [...notes].reverse().find((n) => n.pitch === pitch && rawBeat >= n.startBeat && rawBeat < n.startBeat + n.lengthBeat);

    if (tool === 'draw') {
      if (hit) {
        auditionPitch(hit.pitch, hit.velocity);
        const nearRight = x >= (hit.startBeat + hit.lengthBeat) * beatW - 8;
        setSelected(new Set([hit.id]));
        pushHistory();
        setDrag({ kind: nearRight ? 'resize' : 'move', noteIds: [hit.id], startX: e.clientX, startY: e.clientY, origin: { [hit.id]: { ...hit } }, copy: !nearRight && (e.altKey || e.ctrlKey || e.metaKey) });
        e.currentTarget.setPointerCapture?.(e.pointerId);
        return;
      }
      const p2 = (!isDrum && scaleMode !== 'off') ? snapPitchToScale(pitch, scaleRoot, scaleMode) : pitch;
      const note: NoteEvent = { id: uid(), pitch: p2, startBeat: beat, lengthBeat: snapBeat, velocity: 100 };
      auditionPitch(p2, note.velocity);
      setNotes([...notes, note]);
      setSelected(new Set([note.id]));
      // Pencil stays down and paints a row of notes, the way FL's draw tool does.
      setDrag({ kind: 'paint', pitch: p2, lastBeat: beat });
      e.currentTarget.setPointerCapture?.(e.pointerId);
      return;
    }

    if (hit) {
      auditionPitch(hit.pitch, hit.velocity);
      const nearRight = x >= (hit.startBeat + hit.lengthBeat) * beatW - 8;
      // Shift on an already selected note removes it instead of stacking duplicates.
      if (e.shiftKey && !nearRight) {
        const nextSel = new Set(selected);
        if (nextSel.has(hit.id)) nextSel.delete(hit.id); else nextSel.add(hit.id);
        setSelected(nextSel);
        return;
      }
      const nextSel = (selected.has(hit.id) && selected.size > 1) ? selected : new Set([hit.id]);
      setSelected(nextSel);
      const origin: Record<string, NoteEvent> = {};
      for (const n of notes) if (nextSel.has(n.id)) origin[n.id] = { ...n };
      pushHistory();
      setDrag(nearRight
        ? { kind: 'resize', noteIds: [hit.id], startX: e.clientX, startY: e.clientY, origin: { [hit.id]: { ...hit } } }
        : { kind: 'move', noteIds: [...nextSel], startX: e.clientX, startY: e.clientY, origin, copy: e.altKey || e.ctrlKey || e.metaKey });
      e.currentTarget.setPointerCapture?.(e.pointerId);
    } else {
      setDrag({ kind: 'box', startX: x, startY: y, x, y, additive: e.shiftKey });
      if (!e.shiftKey) setSelected(new Set());
      e.currentTarget.setPointerCapture?.(e.pointerId);
    }
  };

  // Double-click on empty grid draws one note without leaving the select tool.
  const onGridDoubleClick = (e: ReactMouseEvent<HTMLDivElement>) => {
    if (!pattern || tool !== 'select') return;
    const { x, y } = getGridPoint(e);
    if (x < 0 || y < 0) return;
    const rawBeat = x / beatW;
    const pitch = pitchFromY(y);
    const occupied = [...notes].reverse().some((n) => n.pitch === pitch && rawBeat >= n.startBeat && rawBeat < n.startBeat + n.lengthBeat);
    if (occupied) return;
    const p = (!isDrum && scaleMode !== 'off') ? snapPitchToScale(pitch, scaleRoot, scaleMode) : pitch;
    const note: NoteEvent = { id: uid(), pitch: p, startBeat: clamp(snap(rawBeat, snapBeat), 0, Math.max(0, lengthBeats - snapBeat)), lengthBeat: snapBeat, velocity: 100 };
    pushHistory();
    setNotes([...notes, note]);
    setSelected(new Set([note.id]));
    auditionPitch(p, note.velocity);
  };

  const laneValue = (n: NoteEvent, lane: LaneKind): number => {
    if (lane === 'velocity') return n.velocity;
    if (lane === 'pan') return n.pan ?? 0;
    if (lane === 'release') return n.releaseBeat ?? 0;
    return n.cc74 ?? 0;
  };
  const applyLaneValue = (n: NoteEvent, lane: LaneKind, v: number): NoteEvent => {
    if (lane === 'velocity') return { ...n, velocity: clamp(Math.round(v), 1, 127) };
    if (lane === 'pan') return { ...n, pan: clamp(v, -1, 1) };
    if (lane === 'release') return { ...n, releaseBeat: clamp(v, 0, 8) };
    return { ...n, cc74: clamp(Math.round(v), 0, 127) };
  };
  const onLanePointerDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    const r = e.currentTarget.getBoundingClientRect();
    const x = e.clientX - r.left;
    const beat = x / beatW;
    const hit = [...notes].reverse().find((n) => beat >= n.startBeat && beat < n.startBeat + n.lengthBeat);
    if (!hit) return;
    const ids = selected.has(hit.id) && selected.size > 0 ? [...selected] : [hit.id];
    if (!selected.has(hit.id)) setSelected(new Set(ids));
    const origin: Record<string, number> = {};
    for (const n of notes) if (ids.includes(n.id)) origin[n.id] = laneValue(n, activeLane);
    pushHistory();
    setDrag({ kind: 'lane', lane: activeLane, noteIds: ids, startY: e.clientY, origin });
    e.currentTarget.setPointerCapture?.(e.pointerId);
  };

  const onAutoLanePointerDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (!pattern) return;
    const lane = (pattern.automationLanes ?? []).find((l) => l.id === selectedAutoLaneId);
    if (!lane) return;
    const r = e.currentTarget.getBoundingClientRect();
    const x = e.clientX - r.left + e.currentTarget.scrollLeft;
    const y = e.clientY - r.top;
    const beat = clamp(x / beatW, 0, lengthBeats);
    const value = clamp(1 - (y - 8) / 64, 0, 1);
    // bezier handle hit-test (smooth curves)
    if ((lane.curve ?? 'linear') === 'smooth' && lane.points.length > 1) {
      const tagged = lane.points.map((p, i) => ({ ...p, __i: i })).sort((a, b) => a.beat - b.beat);
      const toXY = (p: {beat:number;value:number}) => ({ x: p.beat * beatW, y: (1 - clamp(p.value, 0, 1)) * 64 + 8 });
      const tLane = clamp(lane.tension ?? 0.5, 0, 1);
      for (let i = 1; i < tagged.length; i++) {
        const prev = tagged[i - 1]; const cur = tagged[i];
        const pPrev = toXY(prev); const pCur = toXY(cur);
        const dxh = (pCur.x - pPrev.x) * (0.1 + tLane * 0.8);
        const outH = prev.handleOut ? toXY(prev.handleOut) : { x: pPrev.x + dxh, y: pPrev.y };
        const inH = cur.handleIn ? toXY(cur.handleIn) : { x: pCur.x - dxh, y: pCur.y };
        const hits: { h: {x:number;y:number}; pointIndex: number; handle: 'in'|'out' }[] = [
          { h: outH, pointIndex: prev.__i, handle: 'out' },
          { h: inH, pointIndex: cur.__i, handle: 'in' },
        ];
        for (const hit of hits) {
          if (Math.hypot(hit.h.x - x, hit.h.y - y) < 8) {
            pushHistory();
            setDrag({ kind: 'auto-handle', laneId: lane.id, pointIndex: hit.pointIndex, handle: hit.handle, startX: e.clientX, startY: e.clientY, origin: { beat: hit.h.x / beatW, value: 1 - (hit.h.y - 8) / 64 } });
            e.currentTarget.setPointerCapture?.(e.pointerId);
            return;
          }
        }
      }
    }
    let nearestIdx = -1; let nearestDist = Infinity;
    lane.points.forEach((p, i) => {
      const px = p.beat * beatW; const py = (1 - clamp(p.value, 0, 1)) * 64 + 8;
      const d = Math.hypot(px - x, py - y);
      if (d < nearestDist) { nearestDist = d; nearestIdx = i; }
    });
    if (nearestIdx >= 0 && nearestDist < 10) {
      if (e.altKey) {
        const nextLanes = (pattern.automationLanes ?? []).map((l) => l.id !== lane.id ? l : { ...l, points: l.points.filter((_, i) => i !== nearestIdx) });
        updatePatternMeta({ automationLanes: nextLanes });
        setSelectedAutoPoints(new Set());
        return;
      }
      let nextSel = selectedAutoPoints;
      if (e.shiftKey) {
        const s = new Set(selectedAutoPoints);
        if (s.has(nearestIdx)) s.delete(nearestIdx); else s.add(nearestIdx);
        nextSel = s;
        setSelectedAutoPoints(nextSel);
      } else if (!selectedAutoPoints.has(nearestIdx)) {
        nextSel = new Set([nearestIdx]);
        setSelectedAutoPoints(nextSel);
      }
      const dragIndices = [...(nextSel.size > 0 ? nextSel : new Set([nearestIdx]))];
      const origins: Record<number, { beat: number; value: number; handleIn?: {beat:number;value:number}; handleOut?: {beat:number;value:number} }> = {};
      for (const i of dragIndices) { const p = lane.points[i]; if (p) origins[i] = { beat: p.beat, value: p.value, handleIn: p.handleIn ? { ...p.handleIn } : undefined, handleOut: p.handleOut ? { ...p.handleOut } : undefined }; }
      pushHistory();
      setDrag({ kind: 'auto', laneId: lane.id, pointIndices: dragIndices, startX: e.clientX, startY: e.clientY, origins });
      e.currentTarget.setPointerCapture?.(e.pointerId);
      return;
    }
    // empty space: shift starts box, otherwise add point
    if (e.shiftKey || e.button === 2) {
      setDrag({ kind: 'auto-box', startX: x, startY: y, x, y, additive: e.shiftKey });
      if (!e.shiftKey) setSelectedAutoPoints(new Set());
      e.currentTarget.setPointerCapture?.(e.pointerId);
      return;
    }
    const newPt = { beat: snap(beat, snapBeat), value };
    const nextPoints = [...lane.points, newPt].sort((a, b) => a.beat - b.beat);
    const nextLanes = (pattern.automationLanes ?? []).map((l) => l.id === lane.id ? { ...l, points: nextPoints } : l);
    updatePatternMeta({ automationLanes: nextLanes });
    const newIdx = nextPoints.findIndex((p) => p.beat === newPt.beat && p.value === newPt.value);
    setSelectedAutoPoints(new Set(newIdx >= 0 ? [newIdx] : []));
  };

  const onPointerMove = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (!drag) {
      // Hover affordance: the resize cursor appears over a note's right edge.
      if (!gridRef.current?.contains(e.target as Node)) { if (hoverEdge) setHoverEdge(null); return; }
      const gp = getGridPoint(e);
      if (gp.x < 0 || gp.y < 0) { if (hoverEdge) setHoverEdge(null); return; }
      const b = gp.x / beatW;
      const pitch = pitchFromY(gp.y);
      const hit = [...notes].reverse().find((n) => n.pitch === pitch && b >= n.startBeat && b < n.startBeat + n.lengthBeat);
      const next = hit && gp.x >= (hit.startBeat + hit.lengthBeat) * beatW - 8 ? hit.id : null;
      if (next !== hoverEdge) setHoverEdge(next);
      return;
    }
    if (!pattern) return;
    if (drag.kind === 'pan') {
      const el = scrollRef.current;
      if (el) {
        el.scrollLeft = drag.scrollLeft - (e.clientX - drag.startX);
        el.scrollTop = drag.scrollTop - (e.clientY - drag.startY);
      }
      return;
    }
    if (drag.kind === 'erase') {
      const gp = getGridPoint(e);
      if (gp.x < 0 || gp.y < 0) return;
      const b = gp.x / beatW;
      const pitch = pitchFromY(gp.y);
      // Erase the whole swept rectangle, not just whatever sat under the last event.
      const from = Math.min(drag.lastBeat, b);
      const to = Math.max(drag.lastBeat, b);
      const lo = Math.min(drag.lastPitch, pitch);
      const hi = Math.max(drag.lastPitch, pitch);
      const doomed = notes.filter((n) => n.pitch >= lo && n.pitch <= hi && n.startBeat < to && n.startBeat + n.lengthBeat > from);
      if (doomed.length > 0) {
        const dead = new Set(doomed.map((n) => n.id));
        setNotes(notes.filter((n) => !dead.has(n.id)), false);
        setSelected((s) => { const next = new Set(s); dead.forEach((id) => next.delete(id)); return next; });
      }
      setDrag({ ...drag, lastBeat: b, lastPitch: pitch });
      return;
    }
    if (drag.kind === 'paint') {
      const gp = getGridPoint(e);
      if (gp.x < 0 || gp.y < 0) return;
      const target = clamp(snap(gp.x / beatW, snapBeat), 0, Math.max(0, lengthBeats - snapBeat));
      if (Math.abs(target - drag.lastBeat) < 1e-6) return;
      const paintPitch = drag.pitch;
      const step = target > drag.lastBeat ? snapBeat : -snapBeat;
      const beats: number[] = [];
      if (step > 0) for (let b = drag.lastBeat + step; b <= target + 1e-6; b += step) beats.push(Number(b.toFixed(6)));
      else for (let b = drag.lastBeat + step; b >= target - 1e-6; b += step) beats.push(Number(b.toFixed(6)));
      const fresh = beats
        .filter((b) => !notes.some((n) => n.pitch === paintPitch && Math.abs(n.startBeat - b) < 1e-6))
        .map<NoteEvent>((b) => ({ id: uid(), pitch: paintPitch, startBeat: b, lengthBeat: snapBeat, velocity: 100 }));
      if (fresh.length > 0) {
        setNotes([...notes, ...fresh], false);
        setSelected((s) => new Set([...s, ...fresh.map((n) => n.id)]));
      }
      setDrag({ ...drag, lastBeat: target });
      return;
    }
    // Keep a live drag alive when the pointer reaches the edge of the view.
    const sc = scrollRef.current;
    if (sc) {
      const r = sc.getBoundingClientRect();
      const margin = 28;
      if (e.clientX > r.right - margin) sc.scrollLeft += 16;
      else if (e.clientX < r.left + keyW + margin) sc.scrollLeft = Math.max(0, sc.scrollLeft - 16);
      if (e.clientY > r.bottom - margin) sc.scrollTop += 12;
      else if (e.clientY < r.top + margin) sc.scrollTop = Math.max(0, sc.scrollTop - 12);
    }
    if (drag.kind === 'box') {
      const { x, y } = getGridPoint(e);
      const box = { ...drag, x, y };
      setDrag(box);
      const x1 = Math.min(box.startX, box.x), x2 = Math.max(box.startX, box.x);
      const y1 = Math.min(box.startY, box.y), y2 = Math.max(box.startY, box.y);
      const b1 = x1 / beatW, b2 = x2 / beatW;
      const r1 = Math.floor(y1 / rowH), r2 = Math.floor(y2 / rowH);
      const inBox = notes.filter((n) => {
        const row = pitchToRow(n.pitch);
        const n1 = n.startBeat, n2 = n.startBeat + n.lengthBeat;
        return row >= r1 && row <= r2 && n2 >= b1 && n1 <= b2;
      }).map((n) => n.id);
      setSelected(drag.additive ? new Set([...selected, ...inBox]) : new Set(inBox));
      return;
    }
    if (drag.kind === 'lane') {
      const dyPx = drag.startY - e.clientY;
      setNotes(notes.map((n) => {
        if (drag.origin[n.id] === undefined) return n;
        const o = drag.origin[n.id];
        if (drag.lane === 'velocity') return { ...n, velocity: clamp(Math.round(o + dyPx * 0.8), 1, 127) };
        if (drag.lane === 'pan') return { ...n, pan: clamp(o + dyPx * 0.012, -1, 1) };
        if (drag.lane === 'release') return { ...n, releaseBeat: clamp(o + dyPx * 0.02, 0, 8) };
        return { ...n, cc74: clamp(Math.round(o + dyPx * 0.8), 0, 127) } as any;
      }), false);
      return;
    }
    if (drag.kind === 'auto-box') {
      const r = e.currentTarget.getBoundingClientRect();
      const x = e.clientX - r.left + e.currentTarget.scrollLeft;
      const y = e.clientY - r.top;
      setDrag({ ...drag, x, y });
      if (!pattern) return;
      const lane = (pattern.automationLanes ?? []).find((l) => l.id === selectedAutoLaneId);
      if (!lane) return;
      const x1 = Math.min(drag.startX, x), x2 = Math.max(drag.startX, x);
      const y1 = Math.min(drag.startY, y), y2 = Math.max(drag.startY, y);
      const inBox = new Set<number>();
      lane.points.forEach((p, i) => {
        const px = p.beat * beatW; const py = (1 - clamp(p.value, 0, 1)) * 64 + 8;
        if (px >= x1 && px <= x2 && py >= y1 && py <= y2) inBox.add(i);
      });
      setSelectedAutoPoints(drag.additive ? new Set([...selectedAutoPoints, ...inBox]) : inBox);
      return;
    }
    if (drag.kind === 'auto-handle') {
      if (!pattern) return;
      const dx = e.clientX - drag.startX;
      const dyPx = drag.startY - e.clientY;
      const newBeat = clamp(drag.origin.beat + dx / beatW, 0, lengthBeats);
      const newValue = clamp(drag.origin.value + dyPx / 64, 0, 1);
      const nextLanes = (pattern.automationLanes ?? []).map((l) => {
        if (l.id !== drag.laneId) return l;
        const pts = l.points.map((p, i) => {
          if (i !== drag.pointIndex) return p;
          if (drag.handle === 'out') return { ...p, handleOut: { beat: newBeat, value: newValue } };
          return { ...p, handleIn: { beat: newBeat, value: newValue } };
        });
        return { ...l, points: pts };
      });
      engineActions.upsertPattern({ ...pattern, automationLanes: nextLanes });
      return;
    }
    if (drag.kind === 'auto') {
      if (!pattern) return;
      const dx = e.clientX - drag.startX;
      const dyPx = drag.startY - e.clientY;
      const nextLanes = (pattern.automationLanes ?? []).map((l) => {
        if (l.id !== drag.laneId) return l;
        const pts = l.points.map((p, i) => {
          const o = drag.origins[i];
          if (!o) return p;
          const dBeat = dx / beatW;
          const dVal = dyPx / 64;
          return {
            ...p,
            beat: clamp(o.beat + dBeat, 0, lengthBeats),
            value: clamp(o.value + dVal, 0, 1),
            handleIn: o.handleIn ? { beat: clamp(o.handleIn.beat + dBeat, 0, lengthBeats), value: clamp(o.handleIn.value + dVal, 0, 1) } : p.handleIn,
            handleOut: o.handleOut ? { beat: clamp(o.handleOut.beat + dBeat, 0, lengthBeats), value: clamp(o.handleOut.value + dVal, 0, 1) } : p.handleOut,
          };
        });
        return { ...l, points: pts };
      });
      engineActions.upsertPattern({ ...pattern, automationLanes: nextLanes });
      return;
    }
    const dx = e.clientX - drag.startX;
    const dy = e.clientY - drag.startY;
    const dBeat = snap(dx / beatW, snapBeat);
    const dRow = Math.round(dy / rowH);
    if (drag.kind === 'resize') {
      const id = drag.noteIds[0]; const o = drag.origin[id]; if (!o) return;
      setNotes(notes.map((n) => n.id === id ? { ...n, lengthBeat: clamp(o.lengthBeat + dBeat, snapBeat, lengthBeats - o.startBeat) } : n), false);
      return;
    }
    let moveIds = drag.noteIds;
    let moveOrigin = drag.origin;
    if (drag.copy && !drag.copied && (dBeat !== 0 || dRow !== 0)) {
      const safeCopies: NoteEvent[] = [];
      const newOrigin: Record<string, NoteEvent> = {};
      for (const id of drag.noteIds) {
        const o = drag.origin[id]; if (!o) continue;
        const c = { ...o, id: uid() };
        safeCopies.push(c);
        newOrigin[c.id] = { ...o, id: c.id };
      }
      drag.copied = true;
      drag.noteIds = safeCopies.map((c) => c.id);
      drag.origin = newOrigin;
      moveIds = drag.noteIds;
      moveOrigin = drag.origin;
      setNotes([...notes, ...safeCopies], false);
      setSelected(new Set(moveIds));
      return;
    }
    if (drag.copied) { moveIds = drag.noteIds; moveOrigin = drag.origin; }
    setNotes(notes.map((n) => {
      const o = moveOrigin[n.id]; if (!o) return n;
      const startBeat = clamp(o.startBeat + dBeat, 0, lengthBeats - o.lengthBeat);
      const oRow = pitchToRow(o.pitch);
      const rawPitch = rowPitch(clamp(oRow + dRow, 0, rows - 1));
      const pitch = (!isDrum && scaleMode !== 'off') ? snapPitchToScale(rawPitch, scaleRoot, scaleMode) : rawPitch;
      return { ...n, startBeat, pitch };
    }), false);
  };

  // Middle-drag pans the grid, the way FL's view scrolls while you work.
  const onScrollerPointerDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 1) return;
    e.preventDefault();
    const el = scrollRef.current;
    if (!el) return;
    el.setPointerCapture?.(e.pointerId);
    setDrag({ kind: 'pan', startX: e.clientX, startY: e.clientY, scrollLeft: el.scrollLeft, scrollTop: el.scrollTop });
  };

  const onPointerUp = () => {
    if (drag?.kind === 'auto' && pattern) {
      const nextLanes = (pattern.automationLanes ?? []).map((l) => {
        if (l.id !== drag.laneId) return l;
        const tagged = l.points.map((p, i) => ({ ...p, __i: i }));
        const sorted = tagged.sort((a, b) => a.beat - b.beat);
        const newSel = new Set<number>();
        sorted.forEach((p, i) => { if (selectedAutoPoints.has(p.__i)) newSel.add(i); });
        setSelectedAutoPoints(newSel);
        return { ...l, points: sorted.map(({ __i, ...p }) => p) };
      });
      engineActions.upsertPattern({ ...pattern, automationLanes: nextLanes });
    }
    setDrag(null);
  };
  const playheadX = (transport.positionBeats % Math.max(1, lengthBeats)) * beatW;
  beatWRef.current = beatW;
  const activePitches = useMemo(() => {
    const s = new Set<number>();
    // Event-driven active MIDI notes from engine voices (covers live playback/audition).
    for (const n of engineActiveNotes) s.add(n);
    // Playhead approximation keeps highlight responsive when engine events lag or mock backend is used.
    if (transport.playing) {
      const b = transport.positionBeats % Math.max(1, lengthBeats);
      for (const n of notes) {
        if (n.mute) continue;
        if (b >= n.startBeat && b < n.startBeat + n.lengthBeat) s.add(n.pitch);
      }
    }
    return s;
  }, [engineActiveNotes, transport.playing, transport.positionBeats, lengthBeats, notes]);
  const playingNoteIds = useMemo(() => new Set(activePlaybackNoteIds), [activePlaybackNoteIds]);

  useEffect(() => {
    if (!followPlayhead || !transport.playing) return;
    const el = scrollRef.current;
    if (!el) return;
    const viewLeft = el.scrollLeft;
    const viewRight = viewLeft + el.clientWidth - keyW - 40;
    if (playheadX < viewLeft + 24 || playheadX > viewRight) {
      el.scrollLeft = Math.max(0, playheadX - 80);
    }
  }, [followPlayhead, transport.playing, playheadX, keyW]);

  useEffect(() => {
    const el = scrollRef.current;
    if (!el) return;
    const onWheel = (e: WheelEvent) => {
      if (!(e.ctrlKey || e.metaKey)) return;
      e.preventDefault();
      const delta = e.deltaY;
      if (e.shiftKey) {
        setRowH((h) => clamp(h + (delta > 0 ? -2 : 2), 14, 36));
        return;
      }
      const rect = el.getBoundingClientRect();
      const cursorX = e.clientX - rect.left - 78 + el.scrollLeft; // keyW = 78
      const oldW = beatWRef.current;
      const beatAtCursor = cursorX / Math.max(1, oldW);
      const nextW = clamp(oldW + (delta > 0 ? -8 : 8), 24, 160);
      if (nextW === oldW) return;
      setBeatW(nextW);
      requestAnimationFrame(() => {
        const el2 = scrollRef.current;
        if (!el2) return;
        el2.scrollLeft = Math.max(0, beatAtCursor * nextW - (e.clientX - rect.left - 78));
      });
    };
    el.addEventListener('wheel', onWheel, { passive: false });
    const onTouchStart = (e: TouchEvent) => {
      if (e.touches.length === 2) {
        const [t1, t2] = [e.touches[0], e.touches[1]];
        const dx = t1.clientX - t2.clientX;
        const dy = t1.clientY - t2.clientY;
        const rect = el.getBoundingClientRect();
        const midX = (t1.clientX + t2.clientX) / 2 - rect.left - keyW;
        const midY = (t1.clientY + t2.clientY) / 2 - rect.top;
        pinchRef.current = { dist: Math.hypot(dx, dy), beatW: beatWRef.current, scrollLeft: el.scrollLeft, scrollTop: el.scrollTop, midX, midY };
      }
    };
    const onTouchMove = (e: TouchEvent) => {
      if (e.touches.length !== 2 || !pinchRef.current) return;
      e.preventDefault();
      const [t1, t2] = [e.touches[0], e.touches[1]];
      const dx = t1.clientX - t2.clientX;
      const dy = t1.clientY - t2.clientY;
      const dist = Math.hypot(dx, dy);
      const rect = el.getBoundingClientRect();
      const midX = (t1.clientX + t2.clientX) / 2 - rect.left - keyW;
      const midY = (t1.clientY + t2.clientY) / 2 - rect.top;
      const start = pinchRef.current;
      const ratio = dist / Math.max(1, start.dist);
      const nextW = clamp(start.beatW * ratio, 24, 160);
      const beatAtMid = (start.midX + start.scrollLeft) / Math.max(1, start.beatW);
      setBeatW(nextW);
      // Keep pinch midpoint anchored and allow two-finger pan.
      el.scrollLeft = Math.max(0, beatAtMid * nextW - midX);
      el.scrollTop = Math.max(0, start.scrollTop + (start.midY - midY));
    };
    const onTouchEnd = () => { if (pinchRef.current) pinchRef.current = null; };
    el.addEventListener('touchstart', onTouchStart, { passive: true });
    el.addEventListener('touchmove', onTouchMove, { passive: false });
    el.addEventListener('touchend', onTouchEnd, { passive: true });
    return () => {
      el.removeEventListener('wheel', onWheel);
      el.removeEventListener('touchstart', onTouchStart);
      el.removeEventListener('touchmove', onTouchMove);
      el.removeEventListener('touchend', onTouchEnd);
    };
  }, []);

  const primary = selectedNotes.length === 1 ? selectedNotes[0] : null;
  const updatePrimary = (patch: Partial<NoteEvent>) => {
    if (!primary) return;
    setNotes(notes.map((n) => n.id === primary.id ? { ...n, ...patch } : n));
  };

  return (
    <div className="flex h-full min-h-0 flex-col gap-2" tabIndex={0}>
      <div className="instrument-panel flex shrink-0 flex-wrap items-center gap-2 rounded-lg px-3 py-2.5 bg-[linear-gradient(180deg,rgba(255,255,255,0.03),rgba(0,0,0,0.08))]">
        <div className="flex items-center gap-2 pr-1">
          <span className="panel-heading">Piano Roll</span>
          <span className="nameplate rounded px-1.5 py-0.5 font-mono-tech text-[9px] tracking-[0.14em]">BEATHOUSE 1</span>
        </div>
        <div className="h-5 w-px bg-[var(--mpc-border)]" />
        <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] text-[var(--mpc-text)] bg-transparent"
          value={pattern?.id ?? ''} onChange={(e) => engineActions.selectPattern(e.target.value)}>
          {sequencer.patterns.map((p) => <option key={p.id} value={p.id} style={{ color: '#111' }}>{p.name}</option>)}
        </select>
        <button
          type="button"
          className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
          title="Create new pattern"
          onClick={() => {
            const n = sequencer.patterns.length + 1;
            const p: Pattern = { id: uid(), name: `Pattern ${n}`, lengthBeats: pattern?.lengthBeats ?? 16, channelId: pattern?.channelId ?? 'drums', laneKind: pattern?.laneKind ?? 'drum', notes: [], color: pattern?.color ?? '#ff6b6b' };
            engineActions.upsertPattern(p);
            engineActions.selectPattern(p.id);
          }}
        >+ PAT</button>
        <div className="flex items-center gap-1 rounded-md border border-[rgba(255,255,255,0.05)] bg-[rgba(0,0,0,0.12)] p-0.5">
          {(['draw', 'select'] as const).map((t) => (
            <button key={t} type="button" onClick={() => setTool(t)}
              className={`rounded px-2 py-1 text-[11px] font-mono-tech uppercase transition-colors ${tool === t ? 'bg-[var(--mpc-accent)]/20 text-[var(--mpc-accent)] shadow-[inset_0_0_0_1px_rgba(232,163,61,0.25)]' : 'text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]'}`}>{t}</button>
          ))}
        </div>
        <div className="flex items-center gap-1">
          <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">snap</span>
          <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]"
            value={snapBeat} onChange={(e) => setSnapBeat(Number(e.target.value))}>
            {SNAP_OPTIONS.map((s) => <option key={String(s)} value={s} style={{ color: '#111' }}>{snapLabel(s)}</option>)}
          </select>
        </div>
        <div className="h-5 w-px bg-[var(--mpc-border)]" />
        <button type="button" onClick={quantizeSelected} title="Quantize selected notes to the snap grid (Q) — whole-pattern quantize lives in TC" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)] flex items-center gap-1"><Magnet size={12} />Q</button>
        <button type="button" onClick={duplicateSelected} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)] flex items-center gap-1"><Copy size={12} />Dup</button>
        <button type="button" onClick={deleteSelected} title="Delete selected notes (Del)" aria-label="Delete selected notes" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-danger)] flex items-center gap-1"><Trash2 size={12} /></button>
        <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={pasteMode} onChange={(e) => setPasteMode(e.target.value as PasteMode)} title="Paste mode (Ctrl+V): Merge keeps notes, Replace clears the landing window, Insert shifts later notes right">
          <option value="merge" style={{ color: '#111' }}>Merge</option>
          <option value="replace" style={{ color: '#111' }}>Replace</option>
          <option value="insert" style={{ color: '#111' }}>Insert</option>
        </select>
        <div className="h-5 w-px bg-[var(--mpc-border)]" />
        <TimingCorrect patternId={pattern?.id} />
        <div className="h-5 w-px bg-[var(--mpc-border)]" />
        <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">len</span>
        <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]"
          value={lengthBeats} onChange={(e) => pattern && updatePatternMeta({ lengthBeats: Number(e.target.value) })}>
          {[4,8,16,32,64].map((b) => <option key={b} value={b} style={{ color: '#111' }}>{b} beats</option>)}
        </select>
        <button type="button" onClick={() => engineActions.setPlayMode(transport.playMode === 'pattern' ? 'song' : 'pattern')}
          className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech uppercase ${transport.playMode === 'song' ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`}>
          {transport.playMode}
        </button>
        <div className="h-5 w-px bg-[var(--mpc-border)]" />
        <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={pattern?.laneKind ?? 'drum'}
          onChange={(e) => pattern && updatePatternMeta({ laneKind: e.target.value as 'drum' | 'melodic' })}>
          <option value="drum" style={{ color: '#111' }}>Drum</option>
          <option value="melodic" style={{ color: '#111' }}>Melodic</option>
        </select>
        <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={pattern?.channelId ?? 'drums'}
          onChange={(e) => {
            if (!pattern) return;
            updatePatternMeta({ channelId: e.target.value });
            const ch = resolveMixerChannelId(e.target.value, mixer);
            if (ch) engineActions.selectMixerChannel(ch);
          }} title="Route pattern to mixer channel / instrument">
          {getRouteTargets(mixer).map((t) => <option key={t.id} value={t.id} style={{ color: '#111' }}>{t.label}</option>)}
          {!getRouteTargets(mixer).some((t) => t.id === (pattern?.channelId ?? 'drums')) && <option value={pattern?.channelId ?? 'drums'} style={{ color: '#111' }}>{pattern?.channelId ?? 'drums'}</option>}
          <option value="drums" style={{ color: '#111' }}>Pads / Drums</option>
          <option value="midi" style={{ color: '#111' }}>MIDI</option>
          <option value="synth" style={{ color: '#111' }}>Active Synth</option>
          {synths.synths.map((s) => (
            <option key={`synth-${s.id}`} value={s.id} style={{ color: '#111' }}>{s.name}{s.active ? ' *' : ''}</option>
          ))}
        </select>
        <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={scaleMode} onChange={(e) => { const v = e.target.value as any; setScaleMode(v); updatePatternMeta({ scaleMode: v }); }} title="Scale">
          <option value="off" style={{ color: '#111' }}>Scale Off</option>
          <option value="major" style={{ color: '#111' }}>Major</option>
          <option value="minor" style={{ color: '#111' }}>Minor</option>
          <option value="pentatonic" style={{ color: '#111' }}>Penta</option>
        </select>
        <select className="hardware-btn rounded-md px-1 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={scaleRoot} onChange={(e) => { const v = Number(e.target.value); setScaleRoot(v); updatePatternMeta({ scaleRoot: v }); }} title="Scale root">
          {NOTE_NAMES.map((n, i) => <option key={n} value={i} style={{ color: '#111' }}>{n}</option>)}
        </select>
        <button type="button" onClick={() => { const v = !foldScale; setFoldScale(v); updatePatternMeta({ foldScale: v }); }} className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${foldScale ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`}>Fold</button>
        <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={activeLane} onChange={(e) => setActiveLane(e.target.value as LaneKind)} title="Edit lane">
          <option value="velocity" style={{ color: '#111' }}>Vel</option>
          <option value="pan" style={{ color: '#111' }}>Pan</option>
          <option value="release" style={{ color: '#111' }}>Rel</option>
          <option value="cc74" style={{ color: '#111' }}>CC74</option>
          <option value="auto" style={{ color: '#111' }}>Auto</option>
        </select>
        {showAdvancedVisible && (
        <button type="button" onClick={() => setShowAdvanced((v) => !v)} className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${showAdvanced ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`} title="Show advanced piano roll controls">
          {showAdvanced ? 'Less' : 'More'}
        </button>
        )}
        <button type="button" onClick={() => setFollowPlayhead((v) => !v)} className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${followPlayhead ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`} title="Auto-scroll to follow playhead during playback">Follow</button>
        <button type="button" onClick={() => setAuditionNotes((v) => !v)} className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${auditionNotes ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`} title="Audition notes when drawing/selecting">Aud</button>
        <div className="flex items-center gap-0.5 rounded-md border border-[rgba(255,255,255,0.05)] bg-[rgba(0,0,0,0.12)] px-1 py-0.5">
          <span className="silkscreen text-[9px] text-[var(--mpc-faint)] px-1">H</span>
          <button type="button" className="hardware-btn rounded px-1 text-[10px] font-mono-tech text-[var(--mpc-faint)]" onClick={() => setBeatW((w) => Math.max(24, w - 8))} title="Horizontal zoom out">-</button>
          <button type="button" className="font-mono-tech text-[10px] text-[var(--mpc-muted)] px-1" onClick={() => { setBeatW(72); setRowH(22); }} title="Reset zoom">{Math.round((beatW / 72) * 100)}%</button>
          <button type="button" className="hardware-btn rounded px-1 text-[10px] font-mono-tech text-[var(--mpc-faint)]" onClick={() => setBeatW((w) => Math.min(160, w + 8))} title="Horizontal zoom in">+</button>
          <span className="silkscreen text-[9px] text-[var(--mpc-faint)] px-1 ml-1">V</span>
          <button type="button" className="hardware-btn rounded px-1 text-[10px] font-mono-tech text-[var(--mpc-faint)]" onClick={() => setRowH((h) => Math.max(14, h - 2))} title="Vertical zoom out">-</button>
          <button type="button" className="hardware-btn rounded px-1 text-[10px] font-mono-tech text-[var(--mpc-faint)]" onClick={() => setRowH((h) => Math.min(36, h + 2))} title="Vertical zoom in">+</button>
        </div>
        {isDrum && <button type="button" onClick={() => setShowMappedPadsOnly((v) => !v)} className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${showMappedPadsOnly ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`} title="Show only mapped/used drum pads">Mapped</button>}
        {showAdvanced && showAdvancedVisible && (
          <>
            <div className="h-5 w-px bg-[var(--mpc-border)]" />
            <button type="button" onClick={() => setShowGhost((v) => !v)} className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${showGhost ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`}>Ghost</button>
            <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={ghostSource} onChange={(e) => setGhostSource(e.target.value)}>
              <option value="all" style={{ color: '#111' }}>All Ghosts</option>
              {sequencer.patterns.filter((p) => p.id !== pattern?.id).map((p) => <option key={p.id} value={p.id} style={{ color: '#111' }}>{p.name}</option>)}
            </select>
            <button type="button" onClick={humanizeSelected} title="Humanize selected notes (or all when nothing is selected)" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">Human</button>
            <button type="button" onClick={strumSelected} title="Strum: stagger selected notes by pitch (or all when nothing is selected)" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">Strum</button>
            <button type="button" onClick={arpSelected} title="Arpeggiate: spread selected notes across their span in pitch order" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">Arp</button>

            <label className="flex items-center gap-1 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
              Swing
              <input type="number" min={50} max={75} step={1} value={Math.round(transport.swing)} onChange={(e) => engineActions.setParamReal('seq.swing', Math.max(50, Math.min(75, Number(e.target.value) || 50)))} className="w-12 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 text-[var(--mpc-text)] focus-ring" />
            </label>
            <button type="button" onClick={applySwingSelected} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="Apply swing to selected notes">Swing Sel</button>
            <button type="button" onClick={legatoSelected} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="Legato (L)">Legato</button>
            <button type="button" onClick={toggleMuteSelected} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="Mute selected (M)">Mute</button>
            <div className="h-5 w-px bg-[var(--mpc-border)]" />
            <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={genStyleId} onChange={(e) => setGenStyleId(e.target.value)} title="Session/player style archetype (abstracted, no named artists)">
              <option value="classic-melody" style={{ color: '#111' }}>Melody</option>
              <option value="classic-chords" style={{ color: '#111' }}>Chords</option>
              <option value="classic-arpeggio" style={{ color: '#111' }}>Arp</option>
              <option value="classic-bass" style={{ color: '#111' }}>Bass</option>
            </select>
            <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={genRole} onChange={(e) => setGenRole(e.target.value as 'melody' | 'counterline' | 'chords' | 'arpeggio' | 'bass')} title="Generation role: how the generated lane behaves">
              <option value="melody" style={{ color: '#111' }}>Role: Melody</option>
              <option value="counterline" style={{ color: '#111' }}>Role: Counter</option>
              <option value="chords" style={{ color: '#111' }}>Role: Chords</option>
              <option value="arpeggio" style={{ color: '#111' }}>Role: Arp</option>
              <option value="bass" style={{ color: '#111' }}>Role: Bass</option>
            </select>
            <input type="number" min={0} max={9999} step={1} value={genSeed} onChange={(e) => setGenSeed(Math.max(0, Number(e.target.value) || 0))} className="w-14 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 text-[11px] text-[var(--mpc-text)] focus-ring" title="Generation seed" />
            <button type="button" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="Generate chord progression into a separate melodic lane"
              onClick={() => {
                if (!pattern) return;
                engineActions.applyChordProgression({
                  generatedPatternId: `chord-${pattern.id}`,
                  sourcePatternId: pattern.id,
                  keyRootPc: pattern.scaleRoot ?? scaleRoot,
                  mode: (pattern.scaleMode && pattern.scaleMode !== 'off') ? pattern.scaleMode : scaleMode !== 'off' ? scaleMode : 'major',
                  lengthBeats: pattern.lengthBeats,
                  styleId: genStyleId,
                  seed: genSeed,
                  role: genRole,
                  registerMin: 48,
                  registerMax: 84,
                  velocity: 96,
                  chordLengthBeats: 4,
                  noteLengthBeats: 1,
                });
              }}>Prog</button>
            <button type="button" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="Generate session-player accompaniment into a separate melodic lane"
              onClick={() => {
                if (!pattern) return;
                engineActions.applySessionPlayer({
                  generatedPatternId: `session-${pattern.id}`,
                  sourcePatternId: pattern.id,
                  styleId: genStyleId,
                  seed: genSeed,
                  role: genRole,
                  registerMin: 48,
                  registerMax: 84,
                  velocity: 96,
                  progressionLengthBeats: pattern.lengthBeats,
                });
              }}>Session</button>
            <button type="button" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="Analyze current pattern notation (key/chords/meter/density)"
              onClick={() => { if (pattern) engineActions.analyzeNotation(pattern.id); }}>Analyze</button>
            <button type="button" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="Generate a new session take (separate lane)"
              onClick={() => {
                if (!pattern) return;
                const info = sessionTakeInfo(sequencer.patterns.map((p) => p.id), pattern.id);
                engineActions.applySessionPlayer({ generatedPatternId: info.nextTakeId, sourcePatternId: info.baseSrc, styleId: genStyleId, seed: genSeed + info.maxN + 1, role: genRole, registerMin: 48, registerMax: 84, velocity: 96, progressionLengthBeats: pattern.lengthBeats });
              }}>Take</button>
            <button type="button" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="Promote selected take into its main generated lane (comp)"
              onClick={() => {
                if (!pattern) return;
                const m = /^(.*)::take-\d+$/.exec(pattern.id);
                if (m) engineActions.promoteGeneratedTake(pattern.id, m[1]);
              }}>Promote</button>
            {activeLane === 'auto' && (
              <>
                <div className="h-5 w-px bg-[var(--mpc-border)]" />
                <select className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={selectedAutoLaneId} onChange={(e) => setSelectedAutoLaneId(e.target.value)}>
                  <option value="" style={{ color: '#111' }}>(lane)</option>
                  {(pattern?.automationLanes ?? []).map((l) => <option key={l.id} value={l.id} style={{ color: '#111' }}>{l.target || l.id}</option>)}
                </select>
                <button type="button" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
                  onClick={() => {
                    if (!pattern) return;
                    const id = `al-${Date.now().toString(36)}`;
                    const lane = { id, target: 'cc:74', points: [{ beat: 0, value: 0.5 }, { beat: Math.max(1, pattern.lengthBeats), value: 0.5 }], enabled: true, curve: 'linear' as const };
                    updatePatternMeta({ automationLanes: [...(pattern.automationLanes ?? []), lane] });
                    setSelectedAutoLaneId(id);
                  }}>+Lane</button>
                {(() => {
                  const al = (pattern?.automationLanes ?? []).find((l) => l.id === selectedAutoLaneId);
                  if (!al || !pattern) return null;
                  const updateLane = (patch: Partial<typeof al>) => updatePatternMeta({ automationLanes: (pattern.automationLanes ?? []).map((l) => l.id === al.id ? { ...l, ...patch } : l) });
                  return <>
                    <input className="hardware-btn w-24 rounded-md px-1 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={al.target} onChange={(e) => updateLane({ target: e.target.value })} title="Target (cc:74, param:...)" />
                    <select className="hardware-btn rounded-md px-1 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={al.curve ?? 'linear'} onChange={(e) => updateLane({ curve: e.target.value as 'linear' | 'step' | 'smooth' })}>
                      <option value="linear" style={{ color: '#111' }}>Lin</option>
                      <option value="step" style={{ color: '#111' }}>Step</option>
                      <option value="smooth" style={{ color: '#111' }}>Smooth</option>
                    </select>
                    <input type="number" min={0} max={1} step={0.05} className="hardware-btn w-14 rounded-md px-1 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" value={al.tension ?? 0.5} onChange={(e) => updateLane({ tension: clamp(Number(e.target.value)||0,0,1) })} title="Tension" />
                    <button type="button" className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${al.enabled !== false ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`} onClick={() => updateLane({ enabled: al.enabled === false })}>{al.enabled !== false ? 'On' : 'Off'}</button>
                    <select className="hardware-btn rounded-md px-1 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" defaultValue="" onChange={(e) => {
                      const t = e.target.value; if (!t) return;
                      const L = pattern.lengthBeats;
                      const pts = t === 'ramp-up' ? [{beat:0,value:0},{beat:L,value:1}]
                        : t === 'ramp-down' ? [{beat:0,value:1},{beat:L,value:0}]
                        : t === 'triangle' ? [{beat:0,value:0},{beat:L/2,value:1},{beat:L,value:0}]
                        : t === 'square' ? [{beat:0,value:1},{beat:L/2,value:1},{beat:L/2,value:0},{beat:L,value:0}]
                        : t === 'saw' ? [{beat:0,value:0},{beat:L/2,value:1},{beat:L/2,value:0},{beat:L,value:1}]
                        : [{beat:0,value:0.2},{beat:L*0.25,value:0.8},{beat:L*0.5,value:0.3},{beat:L*0.75,value:0.9},{beat:L,value:0.4}];
                      updateLane({ points: pts }); e.currentTarget.value = '';
                    }}>
                      <option value="" style={{ color: '#111' }}>Tpl</option>
                      <option value="ramp-up" style={{ color: '#111' }}>Ramp Up</option>
                      <option value="ramp-down" style={{ color: '#111' }}>Ramp Down</option>
                      <option value="triangle" style={{ color: '#111' }}>Triangle</option>
                      <option value="square" style={{ color: '#111' }}>Square</option>
                      <option value="saw" style={{ color: '#111' }}>Saw</option>
                      <option value="random" style={{ color: '#111' }}>Random</option>
                    </select>
                    <button type="button" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" onClick={() => updateLane({ points: [{ beat: 0, value: 0 }, { beat: pattern.lengthBeats, value: 0 }] })}>Clear</button>
                    <button type="button" className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-danger)]" onClick={() => { updatePatternMeta({ automationLanes: (pattern.automationLanes ?? []).filter((l) => l.id !== al.id) }); setSelectedAutoLaneId(''); setSelectedAutoPoints(new Set()); }}>Del</button>
                    {(() => {
                      const selIdx = [...selectedAutoPoints][0];
                      if (selIdx === undefined || !al.points[selIdx]) return null;
                      const pt = al.points[selIdx];
                      const setPt = (patch: Partial<{beat:number;value:number}>) => {
                        const tagged = al.points.map((p, i) => ({ ...p, __i: i }));
                        const next = tagged.map((p) => {
                          if (p.__i !== selIdx) return p;
                          const dBeat = (patch.beat ?? p.beat) - p.beat;
                          const dVal = (patch.value ?? p.value) - p.value;
                          return {
                            ...p, ...patch,
                            handleIn: p.handleIn ? { beat: clamp(p.handleIn.beat + dBeat, 0, lengthBeats), value: clamp(p.handleIn.value + dVal, 0, 1) } : p.handleIn,
                            handleOut: p.handleOut ? { beat: clamp(p.handleOut.beat + dBeat, 0, lengthBeats), value: clamp(p.handleOut.value + dVal, 0, 1) } : p.handleOut,
                          };
                        }).sort((a,b)=>a.beat-b.beat);
                        const newSel = new Set<number>();
                        next.forEach((p, i) => { if (selectedAutoPoints.has(p.__i)) newSel.add(i); });
                        setSelectedAutoPoints(newSel);
                        updateLane({ points: next.map(({ __i, ...p }) => p) });
                      };
                      const scaled = /^cc:(\d+)$/i.test(al.target) ? `CC ${Math.round(pt.value*127)}` : `${Math.round(pt.value*100)}%`;
                      return <span className="flex items-center gap-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
                        <span>pt</span>
                        <input type="number" step={snapBeat} className="hardware-btn w-14 rounded px-1 py-0.5 bg-transparent text-[var(--mpc-text)]" value={Number(pt.beat.toFixed(3))} onChange={(e)=>setPt({beat: clamp(Number(e.target.value)||0,0,lengthBeats)})} />
                        <input type="number" step={0.01} min={0} max={1} className="hardware-btn w-14 rounded px-1 py-0.5 bg-transparent text-[var(--mpc-text)]" value={Number(pt.value.toFixed(3))} onChange={(e)=>setPt({value: clamp(Number(e.target.value)||0,0,1)})} />
                        <span className="text-[var(--mpc-accent)]">{scaled}</span>
                      </span>;
                    })()}
                  </>;
                })()}
              </>
            )}
            <div className="h-5 w-px bg-[var(--mpc-border)]" />
            <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">ch</span>
            <input type="number" min={1} max={16} value={midiChannel} onChange={(e) => setMidiChannel(clamp(Number(e.target.value)||1,1,16))} className="hardware-btn w-12 rounded-md px-1 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" />
            <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">trk</span>
            <input type="number" min={0} max={64} value={midiTrack} onChange={(e) => setMidiTrack(clamp(Number(e.target.value)||0,0,64))} className="hardware-btn w-12 rounded-md px-1 py-1 font-mono-tech text-[11px] bg-transparent text-[var(--mpc-text)]" />
            <button type="button" onClick={() => setGmDrumMap((v)=>!v)} className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${gmDrumMap ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`}>GM</button>
            <button type="button" onClick={() => setImportToNewPattern((v)=>!v)} className={`hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech ${importToNewPattern ? 'hardware-btn-active text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]'}`}>NewPat</button>
            <button type="button" onClick={exportMidi} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">MIDI Out</button>
            <button type="button" onClick={exportAllMidi} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">MIDI All</button>
            <button type="button" onClick={exportArrangementMidi} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">MIDI Arr</button>
            <button type="button" onClick={() => midiFileRef.current?.click()} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">MIDI In</button>
            <input ref={midiFileRef} type="file" accept=".mid,.midi" className="hidden" onChange={(e) => { const f = e.target.files?.[0]; if (f) void importMidi(f); e.currentTarget.value = ''; }} />
          </>
        )}
        <button type="button" onClick={undo} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">Undo</button>
        <button type="button" onClick={redo} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]">Redo</button>
        <div className="ml-auto flex items-center gap-3 font-mono-tech text-[11px] text-[var(--mpc-muted)]">
          <span className="rounded bg-[rgba(232,163,61,0.08)] px-2 py-0.5"><span className="text-[var(--mpc-faint)]">notes </span><span className="text-[var(--mpc-accent)]">{notes.length}</span></span>
          <span className="rounded bg-[rgba(255,255,255,0.04)] px-2 py-0.5"><span className="text-[var(--mpc-faint)]">sel </span>{selected.size}</span>
        </div>
      </div>

      {notationReport && pattern && notationPatternId === pattern.id && (
        <div className="flex items-center gap-3 rounded-md border border-[rgba(255,255,255,0.05)] bg-[rgba(0,0,0,0.14)] px-3 py-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
          <span>Key <span className="text-[var(--mpc-text)]">{notationReport.key}</span></span>
          <span>{notationReport.meterNumerator}/{notationReport.meterDenominator}</span>
          <span>Notes <span className="text-[var(--mpc-text)]">{notationReport.noteCount}</span></span>
          <span>Density <span className="text-[var(--mpc-text)]">{notationReport.density.toFixed(2)}</span>/beat</span>
          <span>Reg <span className="text-[var(--mpc-text)]">{notationReport.registerMin >= 0 ? `${notationReport.registerMin}-${notationReport.registerMax}` : '-'}</span></span>
          {notationReport.progression.length > 0 && <span className="truncate">Prog <span className="text-[var(--mpc-accent)]">{notationReport.progression.join(' ')}</span></span>}
          {notationReport.romanProgression.length > 0 && <span className="truncate text-[var(--mpc-muted)]">{notationReport.romanProgression.join(' ')}</span>}
          {notationReport.generatedLane && <span className="text-[var(--mpc-warn,var(--mpc-accent))]">generated</span>}
        </div>
      )}
      {sessionPlayerResult && pattern && (pattern.id === sessionPlayerResult.patternId || pattern.id.startsWith(sessionPlayerResult.patternId + '::take-')) && (
        <div className="flex flex-wrap items-center gap-3 rounded-md border border-[rgba(232,163,61,0.12)] bg-[rgba(232,163,61,0.04)] px-3 py-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
          <span>Session <span className="text-[var(--mpc-accent)]">{sessionPlayerResult.styleArchetype}</span></span>
          <span>Seed <span className="text-[var(--mpc-text)]">{sessionPlayerResult.seed}</span></span>
          <span>Motif <span className="text-[var(--mpc-text)]">{sessionPlayerResult.motifId || '-'}</span></span>
          <span>Push/Pull <span className="text-[var(--mpc-text)]">{sessionPlayerResult.pushPullBeats.toFixed(3)}</span></span>
          <span>Take <span className="text-[var(--mpc-text)]">{sessionPlayerResult.chosenTake + 1}/{Math.max(1, sessionPlayerResult.takes.length)}</span></span>
          {sessionPlayerResult.agentScores.map((s) => (
            <span key={s.agent} title={s.rationale}>{s.agent} <span className="text-[var(--mpc-text)]">{s.score.toFixed(0)}</span></span>
          ))}
        </div>
      )}

      <div className="instrument-panel flex min-h-0 flex-1 overflow-hidden rounded-lg">
        <div className="flex min-h-0 flex-1 flex-col overflow-hidden">
          <div className="flex shrink-0 border-b border-[var(--mpc-border)] bg-[rgba(0,0,0,0.15)]">
            <div style={{ width: keyW }} className="shrink-0 border-r border-[var(--mpc-border)] px-2 py-1 silkscreen text-[10px] text-[var(--mpc-faint)]">{isDrum ? 'pad' : 'note'}</div>
            <div className="overflow-hidden flex-1"><div style={{ width: gridW }} className="relative h-6">
              {Array.from({ length: lengthBeats + 1 }, (_, i) => (
                <div key={i} className="absolute top-0 bottom-0 border-l border-[rgba(255,255,255,0.08)] font-mono-tech text-[9px] text-[var(--mpc-faint)] pl-1" style={{ left: i * beatW }}>
                  {i % 4 === 0 ? `Bar ${Math.floor(i / 4) + 1}` : ''}
                </div>
              ))}
            </div></div>
          </div>

          <div className="flex min-h-0 flex-1 overflow-auto" ref={scrollRef}
            onPointerDown={onScrollerPointerDown}
            onScroll={(e) => { if (velScrollRef.current) velScrollRef.current.scrollLeft = (e.currentTarget as HTMLDivElement).scrollLeft; }}
            onPointerMove={onPointerMove} onPointerUp={onPointerUp} onPointerLeave={() => { setHoverEdge(null); onPointerUp(); }}>
            <div className="shrink-0 border-r border-[var(--mpc-border)] bg-[rgba(0,0,0,0.12)]" style={{ width: keyW }}>
              {Array.from({ length: rows }, (_, row) => {
                const p = rowPitch(row); const black = !isDrum && [1, 3, 6, 8, 10].includes(p % 12); const out = !isDrum && scaleMode !== 'off' && !inScale(p, scaleRoot, scaleMode);
                const padIndex = isDrum ? bankOffsetValue + clamp(p, 0, 15) : -1;
                const padActive = activePitches.has(p) || (isDrum && padIndex >= 0 ? !!pads[padIndex]?.active || (pads[padIndex]?.voices ?? 0) > 0 : false);
                return (
                  <button
                    key={row}
                    type="button"
                    style={{ height: rowH, opacity: out ? 0.35 : 1 }}
                    className={`flex w-full items-center px-2 border-b border-[rgba(255,255,255,0.04)] font-mono-tech text-[10px] text-left ${padActive ? 'bg-[rgba(232,163,61,0.14)] text-[var(--mpc-accent)]' : black ? 'bg-[rgba(0,0,0,0.25)] text-[var(--mpc-faint)]' : 'text-[var(--mpc-muted)]'} ${isDrum ? 'hover:text-[var(--mpc-accent)] hover:bg-[rgba(232,163,61,0.08)]' : ''}`}
                    onClick={() => { if (isDrum && padIndex >= 0) { engineActions.triggerPad(padIndex, 100); engineActions.selectPad(padIndex); } }}
                    title={isDrum ? `Audition ${rowLabel(row)}` : rowLabel(row)}
                  >
                    <span className="inline-flex items-center gap-1">
                      {padActive && <span className="h-1.5 w-1.5 rounded-full bg-[var(--mpc-accent)] shadow-[0_0_6px_rgba(232,163,61,0.8)]" />}
                      {rowLabel(row)}
                    </span>
                  </button>
                );
              })}
            </div>
            <div ref={gridRef} className={`relative flex-1 bg-[linear-gradient(180deg,rgba(10,14,18,0.35),rgba(10,14,18,0.15))] ${hoverEdge ? 'cursor-ew-resize' : tool === 'draw' ? 'cursor-crosshair' : 'cursor-default'}`} style={{ width: gridW, minWidth: gridW, height: gridH }} onPointerDown={onGridPointerDown} onDoubleClick={onGridDoubleClick} onContextMenu={(e) => e.preventDefault()}>
              {Array.from({ length: rows }, (_, row) => {
                const p = rowPitch(row); const black = !isDrum && [1, 3, 6, 8, 10].includes(p % 12); const out = !isDrum && scaleMode !== 'off' && !inScale(p, scaleRoot, scaleMode);
                const padIndex = isDrum ? bankOffsetValue + clamp(p, 0, 15) : -1;
                const padActive = activePitches.has(p) || (isDrum && padIndex >= 0 ? !!pads[padIndex]?.active || (pads[padIndex]?.voices ?? 0) > 0 : false);
                return <div key={row} style={{ height: rowH, top: row * rowH, opacity: out ? 0.25 : 1 }} className={`absolute left-0 right-0 border-b border-[rgba(255,255,255,0.04)] ${padActive ? 'bg-[rgba(232,163,61,0.08)]' : black ? 'bg-[rgba(0,0,0,0.12)]' : ''}`} />;
              })}
              {Array.from({ length: Math.ceil(lengthBeats / snapBeat) + 1 }, (_, i) => {
                const beat = i * snapBeat; const bar = Math.abs(beat % 4) < 0.001; const major = Math.abs(beat % 1) < 0.001;
                return <div key={i} className="absolute top-0 bottom-0" style={{ left: beat * beatW, borderLeft: `1px solid ${bar ? 'rgba(232,163,61,0.28)' : major ? 'rgba(255,255,255,0.1)' : 'rgba(255,255,255,0.04)'}` }} />;
              })}
              {showGhost && ghostNotes.map((n, i) => {
                const row = pitchToRow(n.pitch); if (row < 0 || row >= rows) return null;
                return (
                  <div key={`g-${i}-${n.id}`} className="absolute rounded-[3px] border pointer-events-none"
                    style={{ left: n.startBeat * beatW + 1, top: row * rowH + 3, width: Math.max(6, n.lengthBeat * beatW - 2), height: rowH - 6,
                      background: 'rgba(255,255,255,0.06)', borderColor: 'rgba(255,255,255,0.1)' }} />
                );
              })}
              {notes.map((n) => {
                const row = pitchToRow(n.pitch); if (row < 0 || row >= rows) return null;
                const sel = selected.has(n.id);
                const playing = playingNoteIds.has(n.id);
                const velAlpha = 0.55 + (clamp(n.velocity, 1, 127) / 127) * 0.45;
                const muted = !!n.mute;
                return (
                  <div key={n.id} className={`group absolute rounded-[3px] border text-[9px] font-mono-tech px-1 flex items-center overflow-hidden select-none transition-[filter,box-shadow] duration-75 ${tool === 'select' ? 'cursor-grab active:cursor-grabbing' : 'cursor-crosshair'}`}
                    style={{ left: n.startBeat * beatW + 1, top: row * rowH + 2, width: Math.max(8, n.lengthBeat * beatW - 2), height: rowH - 4,
                      cursor: hoverEdge === n.id ? 'ew-resize' : undefined,
                      opacity: muted ? 0.35 : 1,
                      background: sel
                        ? `linear-gradient(180deg, rgba(255,196,92,${velAlpha}), rgba(232,163,61,${Math.max(0.5, velAlpha - 0.15)}))`
                        : playing
                        ? `linear-gradient(180deg, rgba(180,235,255,${Math.min(1, velAlpha + 0.08)}), rgba(90,190,255,${Math.max(0.55, velAlpha - 0.05)}))`
                        : `linear-gradient(180deg, rgba(106,176,255,${velAlpha}), rgba(66,132,214,${Math.max(0.45, velAlpha - 0.15)}))`,
                      borderColor: playing ? 'rgba(220,245,255,0.98)' : sel ? 'rgba(255,230,170,0.95)' : muted ? 'rgba(150,205,255,0.25)' : 'rgba(150,205,255,0.65)',
                      color: sel ? 'var(--mpc-console-ink)' : 'var(--mpc-panel)',
                      boxShadow: playing
                        ? '0 0 0 1px rgba(180,235,255,0.7), 0 0 14px rgba(120,210,255,0.45), 0 2px 8px rgba(0,0,0,0.25)'
                        : sel ? '0 0 0 1px rgba(232,163,61,0.45), 0 4px 10px rgba(232,163,61,0.18)' : '0 1px 2px rgba(0,0,0,0.25)' }}
                    title={`${isDrum ? rowLabel(row) : midiName(n.pitch)} · vel ${n.velocity}${muted ? ' · MUTED' : ''}${playing ? ' · PLAYING' : ''}`}>
                    {n.lengthBeat * beatW > 34 ? `v${n.velocity}` : ''}
                    <div className="absolute right-0 top-0 bottom-0 w-2 cursor-ew-resize opacity-0 group-hover:opacity-100 transition-opacity duration-75 bg-[linear-gradient(90deg,transparent,rgba(255,255,255,0.28))]" />
                  </div>
                );
              })}
              {drag?.kind === 'box' && (
                <div className="absolute border border-[rgba(232,163,61,0.85)] bg-[rgba(232,163,61,0.12)] pointer-events-none rounded-sm"
                  style={{ left: Math.min(drag.startX, drag.x), top: Math.min(drag.startY, drag.y), width: Math.abs(drag.x - drag.startX), height: Math.abs(drag.y - drag.startY) }} />
              )}
              <div className="absolute top-0 bottom-0 pointer-events-none z-10" style={{ left: playheadX, width: 2, background: 'var(--mpc-accent)', boxShadow: '0 0 10px rgba(232,163,61,0.9), 0 0 2px rgba(255,255,255,0.5)' }}>
                <div className="absolute -top-1 -left-[4px] w-0 h-0 border-l-[5px] border-r-[5px] border-t-[7px] border-l-transparent border-r-transparent border-t-[var(--mpc-accent)]" />
              </div>
            </div>
          </div>

          <div className="shrink-0 border-t border-[var(--mpc-border)] bg-[rgba(0,0,0,0.12)]">
            <div className="flex">
              <div style={{ width: keyW }} className="shrink-0 border-r border-[var(--mpc-border)] px-2 py-1 silkscreen text-[10px] text-[var(--mpc-faint)] uppercase">{activeLane === 'auto' ? ((pattern?.automationLanes ?? []).find(l => l.id === selectedAutoLaneId)?.target ?? 'auto') : activeLane}</div>
              <div ref={velScrollRef} className="relative h-20 flex-1 overflow-auto [scrollbar-width:none]" onPointerDown={activeLane === 'auto' ? onAutoLanePointerDown : onLanePointerDown} onPointerMove={onPointerMove} onPointerUp={onPointerUp} onPointerLeave={onPointerUp}
                onScroll={(e) => { if (scrollRef.current) scrollRef.current.scrollLeft = (e.currentTarget as HTMLDivElement).scrollLeft; }}>
                <div style={{ width: gridW, minWidth: gridW }} className="relative h-full">
                  {Array.from({ length: Math.ceil(lengthBeats) + 1 }, (_, i) => <div key={i} className="absolute top-0 bottom-0 border-l border-[rgba(255,255,255,0.04)]" style={{ left: i * beatW }} />)}
                  {activeLane === 'pan' && <div className="absolute left-0 right-0 top-1/2 h-px bg-[rgba(255,255,255,0.08)]" />}
                  {activeLane === 'auto' ? (() => {
                    const lane = (pattern?.automationLanes ?? []).find((l) => l.id === selectedAutoLaneId);
                    const tagged = (lane?.points ?? []).map((p, i) => ({ ...p, __i: i })).sort((a, b) => a.beat - b.beat);
                    const stroke = lane?.enabled === false ? 'rgba(232,163,61,0.3)' : 'rgba(232,163,61,0.85)';
                    const toXY = (p: {beat:number;value:number}) => ({ x: p.beat * beatW, y: (1 - clamp(p.value, 0, 1)) * 64 + 8 });
                    const tLane = clamp(lane?.tension ?? 0.5, 0, 1);
                    const path = tagged.length < 2 ? '' : tagged.map((p, i) => {
                      const a = toXY(p);
                      if (i === 0) return `M ${a.x} ${a.y}`;
                      const prev = tagged[i - 1];
                      const pPrev = toXY(prev);
                      const curve = lane?.curve ?? 'linear';
                      if (curve === 'step') return `L ${a.x} ${pPrev.y} L ${a.x} ${a.y}`;
                      if (curve === 'smooth') {
                        const dxh = (a.x - pPrev.x) * (0.1 + tLane * 0.8);
                        const cp1 = prev.handleOut ? toXY(prev.handleOut) : { x: pPrev.x + dxh, y: pPrev.y };
                        const cp2 = p.handleIn ? toXY(p.handleIn) : { x: a.x - dxh, y: a.y };
                        return `C ${cp1.x} ${cp1.y}, ${cp2.x} ${cp2.y}, ${a.x} ${a.y}`;
                      }
                      return `L ${a.x} ${a.y}`;
                    }).join(' ');
                    const handles: { x: number; y: number; ax: number; ay: number; key: string }[] = [];
                    if ((lane?.curve ?? 'linear') === 'smooth') {
                      for (let i = 1; i < tagged.length; i++) {
                        const prev = tagged[i - 1]; const cur = tagged[i];
                        const show = selectedAutoPoints.has(prev.__i) || selectedAutoPoints.has(cur.__i) || !!prev.handleOut || !!cur.handleIn;
                        if (!show) continue;
                        const pPrev = toXY(prev); const pCur = toXY(cur);
                        const dxh = (pCur.x - pPrev.x) * (0.1 + tLane * 0.8);
                        const outH = prev.handleOut ? toXY(prev.handleOut) : { x: pPrev.x + dxh, y: pPrev.y };
                        const inH = cur.handleIn ? toXY(cur.handleIn) : { x: pCur.x - dxh, y: pCur.y };
                        handles.push({ x: outH.x, y: outH.y, ax: pPrev.x, ay: pPrev.y, key: `o-${prev.__i}-${cur.__i}` });
                        handles.push({ x: inH.x, y: inH.y, ax: pCur.x, ay: pCur.y, key: `i-${prev.__i}-${cur.__i}` });
                      }
                    }
                    return <>
                      <svg className="absolute inset-0 pointer-events-none" width={gridW} height={80}>
                        {path && <path d={path} fill="none" stroke={stroke} strokeWidth="2" />}
                        {handles.map((h) => (
                          <g key={h.key}>
                            <line x1={h.ax} y1={h.ay} x2={h.x} y2={h.y} stroke="rgba(232,163,61,0.35)" strokeWidth="1" />
                            <circle cx={h.x} cy={h.y} r="3.5" fill="rgba(20,20,20,0.9)" stroke="rgba(232,163,61,0.8)" strokeWidth="1.5" />
                          </g>
                        ))}
                      </svg>
                      {(lane?.points ?? []).map((p, i) => {
                        const { x, y } = toXY(p);
                        const selPt = selectedAutoPoints.has(i);
                        return <div key={`${lane?.id ?? 'al'}-${i}-${p.beat}-${p.value}`} className="absolute w-2.5 h-2.5 -ml-1.5 -mt-1.5 rounded-full border cursor-grab"
                          style={{ left: x, top: y, background: lane?.enabled === false ? 'rgba(232,163,61,0.35)' : 'var(--mpc-accent)', borderColor: selPt ? '#fff' : 'rgba(0,0,0,0.4)', boxShadow: selPt ? '0 0 0 2px rgba(232,163,61,0.35)' : 'none' }}
                          title={`${lane?.target ?? 'auto'} @ ${p.beat.toFixed(2)}b = ${p.value.toFixed(2)} (${lane?.curve ?? 'linear'})${p.handleIn || p.handleOut ? ' [bez]' : ''}`} />;
                      })}
                      {drag?.kind === 'auto-box' && (
                        <div className="absolute border border-[rgba(232,163,61,0.85)] bg-[rgba(232,163,61,0.10)] pointer-events-none rounded-sm"
                          style={{ left: Math.min(drag.startX, drag.x), top: Math.min(drag.startY, drag.y), width: Math.abs(drag.x - drag.startX), height: Math.abs(drag.y - drag.startY) }} />
                      )}
                    </>;
                  })() : notes.map((n) => {
                    const sel = selected.has(n.id);
                    const val = laneValue(n, activeLane);
                    let bottom = 2; let height = 2;
                    if (activeLane === 'velocity') { height = Math.max(2, clamp(val / 127, 0, 1) * 64); }
                    else if (activeLane === 'pan') { const mid = 40; const h = clamp(val, -1, 1) * 30; height = Math.max(2, Math.abs(h)); bottom = h >= 0 ? mid : mid + h; }
                    else if (activeLane === 'release') { height = Math.max(2, clamp(val / 8, 0, 1) * 64); }
                    else { height = Math.max(2, clamp(val / 127, 0, 1) * 64); }
                    const label = activeLane === 'velocity' ? `v${Math.round(val)}` : activeLane === 'pan' ? `p${val.toFixed(2)}` : activeLane === 'release' ? `r${val.toFixed(2)}` : `cc${Math.round(val)}`;
                    return <div key={n.id} className="absolute rounded-sm cursor-ns-resize"
                      style={{ left: n.startBeat * beatW + 2, width: Math.max(4, Math.min(10, n.lengthBeat * beatW - 4)), bottom, height, background: sel ? 'var(--a-hot)' : 'var(--a)', boxShadow: sel ? '0 0 0 1px var(--a-line)' : 'none' }}
                      title={`${activeLane}: ${label}`} />;
                  })}
                </div>
              </div>
            </div>
          </div>
        </div>

        <Show section="pianoroll.sidebar">
        <aside className="w-56 shrink-0 border-l border-[var(--mpc-border)] bg-[linear-gradient(180deg,rgba(0,0,0,0.14),rgba(0,0,0,0.08))] p-3 overflow-y-auto">
          <div className="flex items-center justify-between mb-3">
            <div className="panel-heading !text-[12px] leading-none">Inspector</div>
            <div className="font-mono-tech text-[9px] tracking-[0.12em] text-[var(--mpc-faint)]">NOTE</div>
          </div>
          {primary ? (
            <div className="space-y-2.5 font-mono-tech text-[11px]">
              <div className="rounded-md border border-[rgba(232,163,61,0.15)] bg-[rgba(232,163,61,0.06)] px-2 py-1.5">
                <div className="text-[9px] uppercase tracking-[0.14em] text-[var(--mpc-faint)]">Selected</div>
                <div className="text-[13px] text-[var(--mpc-accent)]">{isDrum ? padLabel(bankOffsetValue + primary.pitch) : midiName(primary.pitch)}</div>
              </div>
              <label className="block"><div className="text-[var(--mpc-faint)] mb-0.5 text-[10px] uppercase tracking-[0.1em]">Pitch</div>
                <input type="number" className="w-full hardware-btn rounded px-2 py-1.5 bg-transparent text-[var(--mpc-text)]" value={primary.pitch}
                  onChange={(e) => updatePrimary({ pitch: clamp(Number(e.target.value) || 0, 0, 127) })} />
              </label>
              <label className="block"><div className="text-[var(--mpc-faint)] mb-0.5 text-[10px] uppercase tracking-[0.1em]">Start (beat)</div>
                <input type="number" step={snapBeat} className="w-full hardware-btn rounded px-2 py-1.5 bg-transparent text-[var(--mpc-text)]" value={primary.startBeat}
                  onChange={(e) => updatePrimary({ startBeat: clamp(Number(e.target.value) || 0, 0, lengthBeats - primary.lengthBeat) })} />
              </label>
              <label className="block"><div className="text-[var(--mpc-faint)] mb-0.5 text-[10px] uppercase tracking-[0.1em]">Length (beat)</div>
                <input type="number" step={snapBeat} min={snapBeat} className="w-full hardware-btn rounded px-2 py-1.5 bg-transparent text-[var(--mpc-text)]" value={primary.lengthBeat}
                  onChange={(e) => updatePrimary({ lengthBeat: clamp(Number(e.target.value) || snapBeat, snapBeat, lengthBeats - primary.startBeat) })} />
              </label>
              <label className="block"><div className="flex justify-between text-[var(--mpc-faint)] mb-0.5 text-[10px] uppercase tracking-[0.1em]"><span>Velocity</span><span className="text-[var(--mpc-accent)]">{primary.velocity}</span></div>
                <input type="range" min={1} max={127} value={primary.velocity} className="w-full accent-[var(--mpc-accent)]"
                  onChange={(e) => updatePrimary({ velocity: clamp(Number(e.target.value), 1, 127) })} />
              </label>
              <label className="block"><div className="flex justify-between text-[var(--mpc-faint)] mb-0.5 text-[10px] uppercase tracking-[0.1em]"><span>Pan</span><span className="text-[var(--mpc-accent)]">{(primary.pan ?? 0).toFixed(2)}</span></div>
                <input type="range" min={-1} max={1} step={0.01} value={primary.pan ?? 0} className="w-full accent-[var(--mpc-accent)]"
                  onChange={(e) => updatePrimary({ pan: clamp(Number(e.target.value), -1, 1) })} />
              </label>
              <label className="block"><div className="flex justify-between text-[var(--mpc-faint)] mb-0.5 text-[10px] uppercase tracking-[0.1em]"><span>Release</span><span className="text-[var(--mpc-accent)]">{(primary.releaseBeat ?? 0).toFixed(2)}b</span></div>
                <input type="range" min={0} max={8} step={0.05} value={primary.releaseBeat ?? 0} className="w-full accent-[var(--mpc-accent)]"
                  onChange={(e) => updatePrimary({ releaseBeat: clamp(Number(e.target.value), 0, 8) })} />
              </label>
            </div>
          ) : (
            <div className="font-mono-tech text-[11px] text-[var(--mpc-faint)] leading-relaxed rounded-md border border-dashed border-[rgba(255,255,255,0.08)] p-3">
              {selected.size > 1 ? <><span className="text-[var(--mpc-accent)]">{selected.size} notes selected.</span><br/>Drag in lane, quantize, or use tools.</> : 'Select a note to edit pitch, timing, length, velocity, pan, and release.'}
            </div>
          )}
        </aside>
        </Show>
      </div>

      <div className="shrink-0 font-mono-tech text-[10px] text-[var(--mpc-faint)] px-1 flex flex-wrap gap-x-3 gap-y-0.5">
        <span className="text-[var(--mpc-accent)]/80">Select:</span><span>click pick, drag move, edge drag resize, empty drag box, Shift toggle, Ctrl/Alt drag copy, double-click add, right-drag/Del erase, middle-drag pan</span>
        <span className="text-[var(--mpc-accent)]/80">Draw:</span><span>click add, drag to paint a run of notes</span>
        <span className="text-[var(--mpc-accent)]/80">Keys:</span><span>D draw · V select · Q quantize · Ctrl+D duplicate · Ctrl+C/V copy/paste · Del delete · M mute · L legato · F follow · Ctrl+Z undo</span>
        <span className="text-[var(--mpc-accent)]/80">View:</span><span>Ctrl+wheel zoom · Shift+Ctrl+wheel row height · Follow/Aud toggles</span>
        {isDrum && <><span className="text-[var(--mpc-accent)]/80">Drums:</span><span>click pad row to audition · Mapped filters to used pads</span></>}
      </div>
    </div>
  );
}