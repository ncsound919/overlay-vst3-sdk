import { useCallback, useEffect, useMemo, useRef, useState, type PointerEvent as ReactPointerEvent } from 'react';
import { Copy, ListMusic, Magnet, Music2, Plus, Trash2 } from 'lucide-react';
import { Show } from '../components/layout/Visibility';
import { engineActions } from '../hooks/useEngine';
import { normalizeSection, snapshotClips, suggestArrangementName, suggestSectionName } from '../lib/arrange';
import { clamp } from '../lib/format';
import { resolveMixerChannelId } from '../lib/routing';
import { useEngineState } from '../state/store';
import type { ArrangementClip, Pattern, SavedArrangement, SectionMarker } from '../types/protocol';

const SNAP_OPTIONS = [0.25, 0.5, 1, 2, 4];
const SNAP_LABELS: Record<string, string> = { '0.25': '1/16', '0.5': '1/8', '1': '1/4', '2': '1/2', '4': '1 Bar' };
const TRACK_COLORS = ['var(--mpc-danger)', 'var(--mpc-accent)', 'var(--mpc-cyan)', 'var(--mpc-console-blue-hi)', 'var(--mpc-violet)', 'var(--mpc-ok)', 'var(--mpc-rose)', 'var(--mpc-console-paper-2)'];

function uid(prefix: string): string { return `${prefix}-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 7)}`; }
function snap(v: number, g: number): number { return Math.round(v / g) * g; }
function snapLabel(v: number): string { return SNAP_LABELS[String(v)] ?? `${v}`; }

type DragMode =
  | { kind: 'move'; clipId: string; startX: number; startY: number; origStart: number; origTrack: number; copy: boolean; copiedId?: string; origins?: Record<string, { startBeat: number; trackIndex: number }>; copiedIds?: Record<string, string> }
  | { kind: 'resize-r'; clipId: string; startX: number; origStart: number; origLen: number }
  | { kind: 'paint'; patternId: string; lastBeat: number; trackIndex: number };

export function PlaylistWorkspace() {
  const sequencer = useEngineState((s) => s.sequencer);
  const transport = useEngineState((s) => s.transport);
  const mixer = useEngineState((s) => s.mixer);
  const ready = useEngineState((s) => s.ready);
  const patterns = sequencer.patterns;
  const clips = sequencer.clips;
  const selectedPatternId = sequencer.selectedPatternId ?? patterns[0]?.id ?? null;
  const selectedPattern = patterns.find((p) => p.id === selectedPatternId) ?? patterns[0] ?? null;
  const [selectedClipIds, setSelectedClipIds] = useState<Set<string>>(
    () => sequencer.selectedClipId ? new Set([sequencer.selectedClipId]) : new Set(),
  );
  const selectedClipId = selectedClipIds.size === 1 ? [...selectedClipIds][0] : (sequencer.selectedClipId && selectedClipIds.has(sequencer.selectedClipId) ? sequencer.selectedClipId : [...selectedClipIds][0] ?? null);
  const setSelectedClipId = (id: string | null) => setSelectedClipIds(id ? new Set([id]) : new Set());
  const [snapBeat, setSnapBeat] = useState(sequencer.snapBeat || 1);
  const [tool, setTool] = useState<'paint' | 'select'>('paint');
  const [zoomX, setZoomX] = useState(28); // px per beat
  const [trackCount, setTrackCount] = useState(Math.max(sequencer.trackCount || 8, sequencer.tracks?.length ?? 0, 8));
  const tracks = sequencer.tracks ?? [];
  const hasSolo = tracks.some((t) => !!t?.solo);
  const [drag, setDrag] = useState<DragMode | null>(null);
  const [followPlayhead, setFollowPlayhead] = useState(true);
  const [showInspector, setShowInspector] = useState(false);
  const [showTracks, setShowTracks] = useState(false);
  const [dragGhost, setDragGhost] = useState<{ patternId: string; trackIndex: number; startBeat: number } | null>(null);
  const sections = sequencer.sections ?? [];
  const arrangements = sequencer.arrangements ?? [];
  const [selectedSectionId, setSelectedSectionId] = useState<string | null>(null);
  const [editingSectionId, setEditingSectionId] = useState<string | null>(null);
  const [editingSectionName, setEditingSectionName] = useState('');
  const [editingArrId, setEditingArrId] = useState<string | null>(null);
  const [editingArrName, setEditingArrName] = useState('');
  const [editingTrackIndex, setEditingTrackIndex] = useState<number | null>(null);
  const [editingTrackName, setEditingTrackName] = useState('');
  const dragPatternRef = useRef<string | null>(null);
  const gridRef = useRef<HTMLDivElement>(null);
  const rulerRef = useRef<HTMLDivElement>(null);

  useEffect(() => { setSelectedClipId(sequencer.selectedClipId); }, [sequencer.selectedClipId]);
  useEffect(() => { setTrackCount((c) => Math.max(c, sequencer.trackCount || 8, sequencer.tracks?.length ?? 0, 8)); }, [sequencer.trackCount, sequencer.tracks?.length]);

  const seededRef = useRef(false);
  useEffect(() => {
    if (!ready || seededRef.current || patterns.length > 0 || clips.length > 0) return;
    seededRef.current = true;
    const defaults: Pattern[] = [
      { id: uid('pat'), name: 'Drums',   color: TRACK_COLORS[0], lengthBeats: 4, channelId: 'track-1', laneKind: 'drum',    notes: [] },
      { id: uid('pat'), name: 'Bass',    color: TRACK_COLORS[1], lengthBeats: 4, channelId: 'track-2', laneKind: 'melodic', notes: [] },
      { id: uid('pat'), name: 'Keys',    color: TRACK_COLORS[2], lengthBeats: 4, channelId: 'track-3', laneKind: 'melodic', notes: [] },
      { id: uid('pat'), name: 'Melody',  color: TRACK_COLORS[4], lengthBeats: 4, channelId: 'track-4', laneKind: 'melodic', notes: [] },
    ];
    for (const p of defaults) engineActions.upsertPattern(p);
    // Starter arrangement: give the user blocks to move around immediately.
    const starterClips: ArrangementClip[] = defaults.map((p, i) => ({
      id: uid('clip'),
      patternId: p.id,
      trackIndex: i,
      startBeat: 0,
      lengthBeat: p.lengthBeats,
      offsetBeat: 0,
    }));
    for (const c of starterClips) engineActions.upsertClip(c);
    engineActions.selectPattern(defaults[0].id);
    engineActions.setPlayMode('song');
  }, [ready, patterns.length, clips.length]);

  const totalBeats = useMemo(() => {
    const clipEnd = clips.reduce((m, c) => Math.max(m, c.startBeat + c.lengthBeat), 32);
    return Math.max(32, Math.ceil((clipEnd + 8) / 4) * 4);
  }, [clips]);
  const bars = totalBeats / 4;
  const rowH = 44;
  const labelW = 170;
  const gridW = totalBeats * zoomX;
  const gridH = trackCount * rowH;

  const beatFromClientX = useCallback((clientX: number) => {
    const rect = gridRef.current?.getBoundingClientRect();
    if (!rect) return 0;
    const x = clientX - rect.left + (gridRef.current?.scrollLeft ?? 0);
    return clamp(x / zoomX, 0, totalBeats);
  }, [zoomX, totalBeats]);

  const trackFromClientY = useCallback((clientY: number) => {
    const rect = gridRef.current?.getBoundingClientRect();
    if (!rect) return 0;
    const y = clientY - rect.top + (gridRef.current?.scrollTop ?? 0);
    return clamp(Math.floor(y / rowH), 0, trackCount - 1);
  }, [trackCount, rowH]);

  const selectPattern = (id: string) => {
    engineActions.selectPattern(id);
    const p = patterns.find((x) => x.id === id);
    const ch = resolveMixerChannelId(p?.channelId, mixer);
    if (ch) engineActions.selectMixerChannel(ch);
  };
  const openPatternInPianoRoll = (id: string) => { engineActions.selectPattern(id); engineActions.selectWorkspace('piano-roll'); };

  const createPattern = (trackIndex = 0) => {
    const n = patterns.length + 1;
    const color = tracks[trackIndex]?.color ?? TRACK_COLORS[trackIndex % TRACK_COLORS.length];
    const mixerCh = mixer.channels[trackIndex];
    const p: Pattern = {
      id: uid('pat'),
      name: `Pattern ${n}`,
      color,
      lengthBeats: 4,
      channelId: mixerCh?.id ?? `track-${trackIndex + 1}`,
      laneKind: 'drum',
      notes: [],
    };
    engineActions.upsertPattern(p);
    engineActions.selectPattern(p.id);
    if (mixerCh) {
      engineActions.setMixerChannel(mixerCh.id, { source: p.name, name: mixerCh.name || `Ch ${trackIndex + 1}` });
      engineActions.selectMixerChannel(mixerCh.id);
    }
  };

  // Song sections: named beat ranges. Playback ignores them; they locate
  // (click), loop (double-click), rename (click the selected label) and
  // delete (right-click). Stored engine-side so project saves keep them.
  const addSectionAtPlayhead = () => {
    const { startBeat, lengthBeats } = normalizeSection({ startBeat: snap(transport.positionBeats, snapBeat), lengthBeats: 4 });
    const section: SectionMarker = {
      id: uid('sec'),
      name: suggestSectionName(sections),
      startBeat,
      lengthBeats,
      color: TRACK_COLORS[sections.length % TRACK_COLORS.length],
    };
    engineActions.upsertSection(section);
    setSelectedSectionId(section.id);
  };
  const loopSection = (section: SectionMarker) => {
    engineActions.setSequencerLoop(true, section.startBeat, section.startBeat + section.lengthBeats);
  };
  const commitSectionName = () => {
    if (!editingSectionId) return;
    const section = sections.find((s) => s.id === editingSectionId);
    const name = editingSectionName.trim();
    if (section && name && name !== section.name) engineActions.upsertSection({ ...section, name });
    setEditingSectionId(null);
  };

  // Saved arrangements: named clip-list snapshots. Recall replaces the whole
  // timeline (patterns are shared, not copied); save upserts by id.
  const saveCurrentArrangement = () => {
    const arrangement: SavedArrangement = {
      id: uid('arr'),
      name: suggestArrangementName(arrangements),
      clips: snapshotClips(clips),
      createdAt: Date.now(),
    };
    engineActions.saveArrangement(arrangement);
  };
  const recallArrangement = (id: string) => {
    engineActions.recallArrangement(id);
    setSelectedClipIds(new Set());
    if (transport.playMode !== 'song') engineActions.setPlayMode('song');
  };
  const commitArrangementName = () => {
    if (!editingArrId) return;
    const arrangement = arrangements.find((a) => a.id === editingArrId);
    const name = editingArrName.trim();
    if (arrangement && name && name !== arrangement.name) engineActions.saveArrangement({ ...arrangement, name });
    setEditingArrId(null);
  };

  const duplicatePattern = () => {
    if (!selectedPattern) return;
    const p: Pattern = { ...selectedPattern, id: uid('pat'), name: `${selectedPattern.name} Copy`, notes: selectedPattern.notes.map((n) => ({ ...n, id: uid('n') })) };
    engineActions.upsertPattern(p);
    engineActions.selectPattern(p.id);
  };

  const updateSelectedPattern = (patch: Partial<Pattern>) => {
    if (!selectedPattern) return;
    engineActions.upsertPattern({ ...selectedPattern, ...patch });
  };

  const makeClipUnique = useCallback(() => {
    if (!selectedClipId) return;
    const clip = clips.find((c) => c.id === selectedClipId);
    const pat = patterns.find((p) => p.id === clip?.patternId);
    if (!clip || !pat) return;
    const unique: Pattern = { ...pat, id: uid('pat'), name: `${pat.name} U`, notes: pat.notes.map((n) => ({ ...n, id: uid('n') })) };
    engineActions.upsertPattern(unique);
    engineActions.upsertClip({ ...clip, patternId: unique.id });
    engineActions.selectPattern(unique.id);
  }, [selectedClipId, clips, patterns]);

  const placeClip = (patternId: string, trackIndex: number, startBeat: number) => {
    const pat = patterns.find((p) => p.id === patternId);
    if (!pat) return;
    const snapped = clamp(snap(startBeat, snapBeat), 0, Math.max(0, totalBeats - pat.lengthBeats));
    const clip: ArrangementClip = {
      id: uid('clip'),
      patternId,
      trackIndex,
      startBeat: snapped,
      lengthBeat: pat.lengthBeats,
      offsetBeat: 0,
    };
    engineActions.upsertClip(clip);
    setSelectedClipId(clip.id);
    if (transport.playMode !== 'song') engineActions.setPlayMode('song');
  };

  const onGridPointerDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 0) return;
    const beat = beatFromClientX(e.clientX);
    const trackIndex = trackFromClientY(e.clientY);
    if (tool === 'paint') {
      let pid = selectedPatternId;
      if (!pid) {
        const fallback = patterns[0];
        if (fallback) {
          pid = fallback.id;
          engineActions.selectPattern(pid);
        } else {
          const p: Pattern = { id: uid('pat'), name: 'Pattern 1', color: TRACK_COLORS[0], lengthBeats: 4, channelId: 'track-1', laneKind: 'drum', notes: [] };
          engineActions.upsertPattern(p);
          engineActions.selectPattern(p.id);
          pid = p.id;
        }
      }
      if (pid) {
        placeClip(pid, trackIndex, beat);
        setDrag({ kind: 'paint', patternId: pid, lastBeat: snap(beat, snapBeat), trackIndex });
        gridRef.current?.setPointerCapture?.(e.pointerId);
        return;
      }
    }
    setSelectedClipId(null);
  };

  const duplicateClip = useCallback((clip: ArrangementClip, startBeat = clip.startBeat + clip.lengthBeat, trackIndex = clip.trackIndex) => {
    const next: ArrangementClip = { ...clip, id: uid('clip'), startBeat: clamp(snap(startBeat, snapBeat), 0, Math.max(0, totalBeats - clip.lengthBeat)), trackIndex: clamp(trackIndex, 0, trackCount - 1) };
    engineActions.upsertClip(next);
    setSelectedClipId(next.id);
    return next.id;
  }, [snapBeat, totalBeats, trackCount]);

  const repeatClip = useCallback(() => {
    const ids = [...selectedClipIds];
    if (ids.length === 0) return;
    const newIds = new Set<string>();
    for (const id of ids) {
      const clip = clips.find((c) => c.id === id);
      if (clip) newIds.add(duplicateClip(clip));
    }
    if (newIds.size > 0) setSelectedClipIds(newIds);
  }, [selectedClipIds, clips, duplicateClip]);

  const duplicateRange = useCallback(() => {
    const selClip = clips.find((c) => c.id === selectedClipId) ?? null;
    const rangeStart = transport.loopEnabled ? transport.loopStartBeat : (selClip ? snap(selClip.startBeat, 4) : 0);
    const rangeEnd = transport.loopEnabled ? transport.loopEndBeat : (selClip ? snap(selClip.startBeat, 4) + 4 : 4);
    const src = clips.filter((c) => c.startBeat < rangeEnd && c.startBeat + c.lengthBeat > rangeStart);
    if (src.length === 0) return;
    const base = snap(rangeEnd, snapBeat);
    for (const c of src) {
      const startBeat = clamp(base + (c.startBeat - rangeStart), 0, Math.max(0, totalBeats - c.lengthBeat));
      engineActions.upsertClip({ ...c, id: uid('clip'), startBeat });
    }
  }, [clips, selectedClipId, transport.loopEnabled, transport.loopStartBeat, transport.loopEndBeat, snapBeat, totalBeats]);

  const splitClipAtPlayhead = useCallback(() => {
    if (!selectedClipId) return;
    const clip = clips.find((c) => c.id === selectedClipId);
    if (!clip) return;
    const splitBeat = transport.positionBeats;
    if (splitBeat <= clip.startBeat + snapBeat || splitBeat >= clip.startBeat + clip.lengthBeat - snapBeat) return;
    const snappedSplit = clamp(snap(splitBeat, snapBeat), clip.startBeat + snapBeat, clip.startBeat + clip.lengthBeat - snapBeat);
    const leftLen = snappedSplit - clip.startBeat;
    const rightLen = clip.lengthBeat - leftLen;
    engineActions.upsertClip({ ...clip, lengthBeat: leftLen });
    const right: ArrangementClip = {
      ...clip,
      id: uid('clip'),
      startBeat: snappedSplit,
      lengthBeat: rightLen,
      offsetBeat: clip.offsetBeat + leftLen,
    };
    engineActions.upsertClip(right);
    setSelectedClipId(right.id);
  }, [selectedClipId, clips, transport.positionBeats, snapBeat]);

  const onClipPointerDown = (e: ReactPointerEvent<HTMLDivElement>, clip: ArrangementClip) => {
    e.stopPropagation();
    if (e.button !== 0) return;
    const multi = e.ctrlKey || e.metaKey || e.shiftKey;
    setSelectedClipIds((prev) => {
      if (multi) {
        const next = new Set(prev);
        if (next.has(clip.id)) next.delete(clip.id); else next.add(clip.id);
        return next;
      }
      if (prev.has(clip.id) && prev.size > 1) return prev;
      return new Set([clip.id]);
    });
    engineActions.selectPattern(clip.patternId);
    const pat = patterns.find((p) => p.id === clip.patternId);
    const ch = resolveMixerChannelId(pat?.channelId, mixer, clip.trackIndex);
    if (ch) engineActions.selectMixerChannel(ch);
    const rect = (e.currentTarget as HTMLDivElement).getBoundingClientRect();
    const localX = e.clientX - rect.left;
    const edge = 8;
    if (localX > rect.width - edge) {
      setDrag({ kind: 'resize-r', clipId: clip.id, startX: e.clientX, origStart: clip.startBeat, origLen: clip.lengthBeat });
    } else {
      const selIds = selectedClipIds.has(clip.id) ? selectedClipIds : new Set([clip.id]);
      const origins: Record<string, { startBeat: number; trackIndex: number }> = {};
      for (const id of selIds) {
        const c = clips.find((x) => x.id === id);
        if (c) origins[id] = { startBeat: c.startBeat, trackIndex: c.trackIndex };
      }
      setDrag({ kind: 'move', clipId: clip.id, startX: e.clientX, startY: e.clientY, origStart: clip.startBeat, origTrack: clip.trackIndex, copy: e.altKey, origins });
    }
    (e.currentTarget as HTMLDivElement).setPointerCapture(e.pointerId);
  };

  useEffect(() => {
    if (!drag) return;
    const onMove = (e: PointerEvent) => {
      if (drag.kind === 'paint') {
        const beat = clamp(snap(beatFromClientX(e.clientX), snapBeat), 0, totalBeats);
        const trackIndex = trackFromClientY(e.clientY);
        if (beat === drag.lastBeat && trackIndex === drag.trackIndex) return;
        const pat = patterns.find((p) => p.id === drag.patternId);
        if (!pat) return;
        const step = Math.max(snapBeat, pat.lengthBeats);
        const from = Math.min(drag.lastBeat, beat);
        const to = Math.max(drag.lastBeat, beat);
        for (let b = snap(from, step); b <= to + 0.001; b += step) {
          const snappedB = clamp(snap(b, snapBeat), 0, Math.max(0, totalBeats - pat.lengthBeats));
          const exists = clips.some((c) => c.patternId === drag.patternId && c.trackIndex === trackIndex && Math.abs(c.startBeat - snappedB) < 0.001);
          if (!exists) {
            engineActions.upsertClip({ id: uid('clip'), patternId: drag.patternId, trackIndex, startBeat: snappedB, lengthBeat: pat.lengthBeats, offsetBeat: 0 });
          }
        }
        drag.lastBeat = beat; drag.trackIndex = trackIndex;
        return;
      }
      const clip = clips.find((c) => c.id === drag.clipId);
      if (!clip) return;
      if (drag.kind === 'move') {
        const dxBeats = (e.clientX - drag.startX) / zoomX;
        const dyTracks = Math.round((e.clientY - drag.startY) / rowH);
        const origins = drag.origins ?? { [drag.clipId]: { startBeat: drag.origStart, trackIndex: drag.origTrack } };
        const ids = Object.keys(origins);
        const shouldCopy = drag.copy && !drag.copiedIds && (Math.abs(dxBeats) > 0.01 || dyTracks !== 0);
        if (shouldCopy) {
          const copiedIds: Record<string, string> = {};
          for (const id of ids) {
            const src = clips.find((c) => c.id === id);
            if (!src) continue;
            const cid = uid('clip');
            copiedIds[id] = cid;
            engineActions.upsertClip({ ...src, id: cid });
          }
          drag.copiedIds = copiedIds;
          setSelectedClipIds(new Set(Object.values(copiedIds)));
        }
        const mapIds = drag.copiedIds ?? null;
        for (const id of ids) {
          const origin = origins[id];
          const src = clips.find((c) => c.id === id);
          if (!origin || !src) continue;
          const targetId = mapIds?.[id] ?? id;
          const target = targetId === id ? src : (clips.find((c) => c.id === targetId) ?? { ...src, id: targetId });
          const nextStart = clamp(snap(origin.startBeat + dxBeats, snapBeat), 0, Math.max(0, totalBeats - target.lengthBeat));
          const nextTrack = clamp(origin.trackIndex + dyTracks, 0, trackCount - 1);
          if (nextStart !== target.startBeat || nextTrack !== target.trackIndex || target.id !== src.id) {
            engineActions.upsertClip({ ...target, id: targetId, startBeat: nextStart, trackIndex: nextTrack });
          }
        }
      } else if (drag.kind === 'resize-r') {
        const dxBeats = (e.clientX - drag.startX) / zoomX;
        const nextLen = clamp(snap(drag.origLen + dxBeats, snapBeat), snapBeat, Math.max(snapBeat, totalBeats - drag.origStart));
        if (nextLen !== clip.lengthBeat) engineActions.upsertClip({ ...clip, lengthBeat: nextLen });
      }
    };
    const onUp = () => setDrag(null);
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
    return () => { window.removeEventListener('pointermove', onMove); window.removeEventListener('pointerup', onUp); };
  }, [drag, clips, patterns, zoomX, rowH, snapBeat, totalBeats, trackCount, beatFromClientX, trackFromClientY]);

  useEffect(() => {
    const onKeyDown = (e: KeyboardEvent) => {
      const tag = (e.target as HTMLElement | null)?.tagName?.toLowerCase();
      if (tag === 'input' || tag === 'textarea' || (e.target as HTMLElement | null)?.isContentEditable) return;
      const selIds = [...selectedClipIds];
      if ((e.key === 'Delete' || e.key === 'Backspace') && selIds.length > 0) {
        e.preventDefault();
        for (const id of selIds) engineActions.deleteClip(id);
        setSelectedClipIds(new Set());
      }
      if (e.key === 'Escape') { setSelectedClipIds(new Set()); setDrag(null); }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'a') {
        e.preventDefault();
        setSelectedClipIds(new Set(clips.map((c) => c.id)));
      }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'd' && selIds.length > 0) {
        e.preventDefault();
        const newIds = new Set<string>();
        for (const id of selIds) {
          const clip = clips.find((c) => c.id === id);
          if (clip) newIds.add(duplicateClip(clip));
        }
        if (newIds.size > 0) setSelectedClipIds(newIds);
      }
      if (e.key.toLowerCase() === 'm' && !e.ctrlKey && !e.metaKey && selIds.length > 0) {
        e.preventDefault();
        const selected = clips.filter((c) => selIds.includes(c.id));
        const allMuted = selected.length > 0 && selected.every((c) => c.mute);
        for (const clip of selected) engineActions.upsertClip({ ...clip, mute: !allMuted });
      }
      if (e.key.toLowerCase() === 'u' && !e.ctrlKey && !e.metaKey && selectedClipId) {
        e.preventDefault();
        makeClipUnique();
      }
      if (['ArrowLeft','ArrowRight','ArrowUp','ArrowDown'].includes(e.key) && selIds.length > 0) {
        e.preventDefault();
        const step = e.shiftKey ? snapBeat * 4 : snapBeat;
        const dBeat = e.key === 'ArrowLeft' ? -step : e.key === 'ArrowRight' ? step : 0;
        const dTrack = e.key === 'ArrowUp' ? -1 : e.key === 'ArrowDown' ? 1 : 0;
        for (const id of selIds) {
          const clip = clips.find((c) => c.id === id);
          if (!clip) continue;
          engineActions.upsertClip({ ...clip, startBeat: clamp(clip.startBeat + dBeat, 0, Math.max(0, totalBeats - clip.lengthBeat)), trackIndex: clamp(clip.trackIndex + dTrack, 0, Math.max(0, trackCount - 1)) });
        }
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [selectedClipIds, selectedClipId, clips, duplicateClip, makeClipUnique, snapBeat, totalBeats, trackCount]);

  const playheadX = transport.positionBeats * zoomX;
  const selectedClip = clips.find((c) => c.id === selectedClipId) ?? null;

  useEffect(() => {
    if (!followPlayhead || !transport.playing) return;
    const el = gridRef.current;
    if (!el) return;
    const margin = 80;
    const viewLeft = el.scrollLeft;
    const viewRight = viewLeft + el.clientWidth - margin;
    if (playheadX < viewLeft + margin || playheadX > viewRight) {
      el.scrollLeft = Math.max(0, playheadX - margin);
    }
  }, [followPlayhead, transport.playing, playheadX]);

  return (
    <div className="flex h-full min-h-0 flex-col overflow-hidden bg-[var(--mpc-bg)] text-[var(--mpc-console-paper-hi)]">
      <Show section="playlist.toolbar">
      <div className="flex items-center gap-2 border-b border-[var(--mpc-console-ink-2)] bg-[linear-gradient(180deg,var(--mpc-console-ink),var(--mpc-bg))] px-3 py-2">
        <div className="flex items-center gap-2 pr-3 border-r border-[var(--mpc-console-ink-2)]">
          <ListMusic size={16} className="text-[var(--mpc-console-amber)]" />
          <div>
            <div className="engraved text-[15px] font-semibold leading-none">Playlist</div>
            <div className="mt-1 text-[9px] tracking-[0.18em] text-[var(--mpc-console-muted)]">PATTERN ARRANGEMENT / SONG BUILDER</div>
          </div>
        </div>
        <div className="flex items-center gap-1 rounded-md border border-[var(--mpc-console-ink-2)] bg-[var(--mpc-console-ink)] p-0.5">
          <button type="button" className={`px-2.5 py-1 text-[10px] rounded ${transport.playMode === 'song' ? 'bg-[var(--mpc-console-amber)] text-[var(--mpc-console-ink)]' : 'text-[var(--mpc-console-paper-2)] hover:text-[var(--mpc-console-paper-hi)]'}`} onClick={() => engineActions.setPlayMode('song')} title="Play the full arrangement">SONG</button>
          <button type="button" className={`px-2.5 py-1 text-[10px] rounded ${transport.playMode === 'pattern' ? 'bg-[var(--mpc-console-amber)] text-[var(--mpc-console-ink)]' : 'text-[var(--mpc-console-paper-2)] hover:text-[var(--mpc-console-paper-hi)]'}`} onClick={() => engineActions.setPlayMode('pattern')} title="Loop the selected pattern">PATTERN</button>
        </div>
        <div className="flex items-center gap-1">
          <button type="button" className={`px-2 py-1 text-[10px] rounded border ${tool === 'paint' ? 'bg-[var(--mpc-console-amber)] text-[var(--mpc-console-ink)] border-[var(--mpc-console-amber)]' : 'bg-[var(--mpc-console-ink)] border-[var(--mpc-console-groove)] text-[var(--mpc-console-paper-2)]'}`} onClick={() => setTool('paint')}>PAINT</button>
          <button type="button" className={`px-2 py-1 text-[10px] rounded border ${tool === 'select' ? 'bg-[var(--mpc-console-amber)] text-[var(--mpc-console-ink)] border-[var(--mpc-console-amber)]' : 'bg-[var(--mpc-console-ink)] border-[var(--mpc-console-groove)] text-[var(--mpc-console-paper-2)]'}`} onClick={() => setTool('select')}>SELECT</button>
        </div>

        <div className="flex items-center gap-2 ml-1 text-[10px] text-[var(--mpc-console-muted)]">
          <label className="flex items-center gap-1" title="Grid snap">
            <Magnet size={11} />
            <select className="bg-transparent border-none text-[var(--mpc-console-paper-lo)] text-[10px] outline-none cursor-pointer" value={snapBeat} onChange={(e) => setSnapBeat(Number(e.target.value))}>
              {SNAP_OPTIONS.map((s) => <option key={s} value={s} style={{ color: '#111' }}>{snapLabel(s)}</option>)}
            </select>
          </label>
          <label className="hidden md:flex items-center gap-1" title="Zoom">
            <input type="range" min={12} max={56} value={zoomX} onChange={(e) => setZoomX(Number(e.target.value))} className="w-16 accent-[var(--mpc-console-amber)]" />
          </label>
          <button type="button" className={`px-1.5 py-0.5 rounded text-[10px] ${followPlayhead ? 'text-[var(--mpc-console-amber)]' : 'text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-paper)]'}`} onClick={() => setFollowPlayhead((v) => !v)} title="Follow playhead">FOLLOW</button>
          <button type="button" className="px-1.5 py-0.5 rounded text-[10px] text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-amber)]" onClick={addSectionAtPlayhead} title="Add a named song section at the playhead (click locates, double-click loops, right-click deletes)">+ SEC</button>
        </div>

        <div className="ml-auto flex items-center gap-2">
          <span className="hidden xl:inline text-[10px] text-[var(--mpc-console-muted)]">Drag blocks to arrange · double-click to edit notes</span>
          <button type="button" className="px-2 py-1 text-[10px] rounded border bg-[var(--mpc-console-ink)] border-[var(--mpc-console-groove)] text-[var(--mpc-console-paper-2)] hover:border-[var(--mpc-console-amber)]" onClick={() => selectedPattern && openPatternInPianoRoll(selectedPattern.id)} disabled={!selectedPattern} title="Edit selected pattern"><Music2 size={12} className="inline mr-1" />EDIT</button>
          {selectedClipIds.size > 0 && (
            <div className="flex items-center gap-1">
              <button type="button" className="px-2 py-1 text-[10px] rounded border bg-[var(--mpc-console-ink)] border-[var(--mpc-console-groove)] text-[var(--mpc-console-paper-2)] hover:border-[var(--mpc-console-amber)]" onClick={repeatClip} title="Repeat (Ctrl+D)">DUP</button>
              <button type="button" className="px-2 py-1 text-[10px] rounded border bg-[var(--mpc-console-ink)] border-[var(--mpc-console-groove)] text-[var(--mpc-console-paper-2)] hover:border-[var(--mpc-console-amber)]" onClick={splitClipAtPlayhead} disabled={selectedClipIds.size !== 1} title="Split at playhead">SPLIT</button>
              <button type="button" className="px-2 py-1 text-[10px] rounded border bg-[var(--mpc-console-ink)] border-[var(--mpc-console-metal)] text-[var(--mpc-rose)] hover:border-[var(--mpc-danger)]" onClick={() => { for (const id of selectedClipIds) engineActions.deleteClip(id); setSelectedClipIds(new Set()); }} title="Delete (Del)"><Trash2 size={12} /></button>
            </div>
          )}
        </div>
      </div>
      </Show>

      <div className="flex min-h-0 flex-1 overflow-hidden">
        <Show section="playlist.blocks">
        <div className="w-[220px] shrink-0 border-r border-[var(--mpc-console-ink-2)] bg-[var(--mpc-bg)] flex flex-col min-h-0">
          <div className="px-2 py-1.5 flex items-center justify-between text-[10px] tracking-[0.14em] text-[var(--mpc-console-muted)] border-b border-[var(--mpc-console-ink-2)]">
            <span>BLOCKS</span>
            <button type="button" className="text-[9px] hover:text-[var(--mpc-console-amber)]" onClick={() => setShowInspector(v => !v)}>{showInspector ? 'HIDE DETAILS' : 'DETAILS'}</button>
          </div>
          <div className="flex-1 overflow-auto p-1.5 space-y-1">
            {patterns.map((p) => (
              <div key={p.id}
                className={`group flex items-center gap-2 px-2 py-1.5 rounded border cursor-pointer ${p.id === selectedPatternId ? 'border-[var(--mpc-console-amber)] bg-[var(--mpc-console-ink-2)]' : 'border-[var(--mpc-console-ink-2)] bg-[var(--mpc-console-ink)] hover:border-[var(--mpc-console-metal)]'}`}
                draggable
                onDragStart={(e) => { dragPatternRef.current = p.id; e.dataTransfer.setData('application/x-bh-pattern-id', p.id); e.dataTransfer.effectAllowed = 'copy'; }}
                onDragEnd={() => { dragPatternRef.current = null; setDragGhost(null); }}
                onClick={() => selectPattern(p.id)}
                onDoubleClick={() => openPatternInPianoRoll(p.id)}
                title="Drag to timeline, double-click to open in Piano Roll"
              >
                <span className="w-2.5 h-2.5 rounded-sm shrink-0" style={{ background: p.color }} />
                <div className="min-w-0 flex-1">
                  <div className="text-[11px] truncate text-[var(--mpc-console-paper-hi)]">{p.name}</div>
                  <div className="text-[9px] text-[var(--mpc-console-muted)] truncate">{p.channelId} · {p.lengthBeats}b · {p.notes.length} notes</div>
                </div>
                <div className="flex items-center gap-1 opacity-0 group-hover:opacity-100">
                  <button type="button" className="text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-amber)]" onClick={(e) => { e.stopPropagation(); selectPattern(p.id); duplicatePattern(); }} title="Duplicate pattern"><Copy size={12} /></button>
                  <button type="button" className="text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-amber)]" onClick={(e) => { e.stopPropagation(); openPatternInPianoRoll(p.id); }} title="Edit in Piano Roll"><Music2 size={12} /></button>
                </div>
              </div>
            ))}
          </div>
          {selectedPattern && showInspector && (
            <div className="border-t border-[var(--mpc-console-ink-2)] p-2 space-y-1.5 bg-[var(--mpc-console-ink)]">
              <div className="text-[10px] tracking-[0.14em] text-[var(--mpc-console-muted)]">PATTERN INSPECTOR</div>
              <input className="w-full bg-[var(--mpc-console-ink)] border border-[var(--mpc-console-groove)] rounded px-2 py-1 text-[11px] text-[var(--mpc-console-paper-hi)]" value={selectedPattern.name} onChange={(e) => updateSelectedPattern({ name: e.target.value })} />
              <div className="grid grid-cols-2 gap-1.5">
                <label className="text-[9px] text-[var(--mpc-console-muted)]">Length (beats)
                  <input type="number" min={1} max={64} step={1} className="mt-0.5 w-full bg-[var(--mpc-console-ink)] border border-[var(--mpc-console-groove)] rounded px-1.5 py-1 text-[11px] text-[var(--mpc-console-paper-hi)]" value={selectedPattern.lengthBeats} onChange={(e) => updateSelectedPattern({ lengthBeats: clamp(Number(e.target.value) || 4, 1, 64) })} />
                </label>
                <label className="text-[9px] text-[var(--mpc-console-muted)]">Lane
                  <select className="mt-0.5 w-full bg-[var(--mpc-console-ink)] border border-[var(--mpc-console-groove)] rounded px-1.5 py-1 text-[11px] text-[var(--mpc-console-paper-hi)]" value={selectedPattern.laneKind} onChange={(e) => updateSelectedPattern({ laneKind: e.target.value as Pattern['laneKind'] })}>
                    <option value="drum">Drum</option>
                    <option value="melodic">Melodic</option>
                  </select>
                </label>
              </div>
              <label className="block text-[9px] text-[var(--mpc-console-muted)]">Channel / Instrument
                <input className="mt-0.5 w-full bg-[var(--mpc-console-ink)] border border-[var(--mpc-console-groove)] rounded px-2 py-1 text-[11px] text-[var(--mpc-console-paper-hi)]" value={selectedPattern.channelId} onChange={(e) => updateSelectedPattern({ channelId: e.target.value })} />
              </label>
            </div>
          )}
          <div className="px-2 py-1.5 flex items-center justify-between text-[10px] tracking-[0.14em] text-[var(--mpc-console-muted)] border-y border-[var(--mpc-console-ink-2)]">
            <span>TRACKS</span>
            <button type="button" className="text-[9px] hover:text-[var(--mpc-console-amber)]" onClick={() => setShowTracks(v => !v)}>{showTracks ? 'HIDE' : 'SHOW'}</button>
          </div>
          {showTracks && (
          <div className="overflow-auto max-h-[35%] p-1.5 space-y-1">
            {Array.from({ length: trackCount }, (_, i) => {
              const track = tracks[i];
              const mixerCh = mixer.channels[track?.mixerChannel ?? i] ?? mixer.channels[i];
              return (
              <div key={i} className={`flex items-center gap-1.5 px-2 py-1 rounded border border-[var(--mpc-console-ink-2)] bg-[var(--mpc-console-ink)] hover:border-[var(--mpc-console-groove)] ${track?.mute ? 'opacity-60' : ''}`}>
                <span className="text-[9px] text-[var(--mpc-console-muted)] w-4">{i + 1}</span>
                <label className="w-3 h-3 rounded-sm overflow-hidden cursor-pointer shrink-0" title="Track color" style={{ background: track?.color ?? TRACK_COLORS[i % TRACK_COLORS.length] }}>
                  <input type="color" className="opacity-0 w-0 h-0" value={(track?.color && /^#[0-9a-fA-F]{6}$/.test(track.color)) ? track.color : '#6a96ff'} onChange={(e) => {
                    const base = Array.from({ length: trackCount }, (_, idx) => tracks[idx] ?? { id: `track-${idx + 1}`, name: `Track ${idx + 1}`, color: TRACK_COLORS[idx % TRACK_COLORS.length], mixerChannel: idx % 8 });
                    base[i] = { ...base[i], color: e.target.value };
                    engineActions.setSequencerTracks(base);
                  }} />
                </label>
                <div className="text-left min-w-0 flex-1">
                  {editingTrackIndex === i ? (
                    <input
                      className="w-full bg-[var(--mpc-console-ink)] border border-[var(--mpc-console-groove)] rounded px-1 py-0.5 text-[10px] text-[var(--mpc-console-paper-hi)]"
                      value={editingTrackName}
                      autoFocus
                      onChange={(e) => setEditingTrackName(e.target.value)}
                      onBlur={() => {
                        const base = Array.from({ length: trackCount }, (_, idx) => tracks[idx] ?? { id: `track-${idx + 1}`, name: `Track ${idx + 1}`, color: TRACK_COLORS[idx % TRACK_COLORS.length], mixerChannel: idx % 8 });
                        base[i] = { ...base[i], name: editingTrackName.trim() || base[i].name };
                        engineActions.setSequencerTracks(base);
                        setEditingTrackIndex(null);
                      }}
                      onKeyDown={(e) => { if (e.key === 'Enter') (e.target as HTMLInputElement).blur(); if (e.key === 'Escape') setEditingTrackIndex(null); }}
                    />
                  ) : (
                    <button type="button" className="block w-full text-left min-w-0" onClick={() => { if (mixerCh) engineActions.selectMixerChannel(mixerCh.id); }} onDoubleClick={() => { setEditingTrackIndex(i); setEditingTrackName(track?.name ?? `Track ${i + 1}`); }} title={mixerCh ? `Mixer: ${mixerCh.name} (double-click to rename)` : 'Double-click to rename'}>
                      <div className="text-[10px] text-[var(--mpc-console-paper)] truncate">{track?.name ?? `Track ${i + 1}`}</div>
                      <div className="text-[9px] text-[var(--mpc-console-muted)] truncate">{mixerCh?.name ?? `Ch ${i + 1}`}</div>
                    </button>
                  )}
                </div>
                <button type="button" className={`px-1 rounded text-[9px] ${track?.mute ? 'text-[var(--mpc-console-amber)]' : 'text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-paper)]'}`} title="Mute track" onClick={() => {
                  const base = Array.from({ length: trackCount }, (_, idx) => tracks[idx] ?? { id: `track-${idx + 1}`, name: `Track ${idx + 1}`, color: TRACK_COLORS[idx % TRACK_COLORS.length], mixerChannel: idx % 8 });
                  base[i] = { ...base[i], mute: !base[i].mute };
                  engineActions.setSequencerTracks(base);
                }}>M</button>
                <button type="button" className={`px-1 rounded text-[9px] ${track?.solo ? 'text-[var(--mpc-console-amber)]' : 'text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-paper)]'}`} title="Solo track" onClick={() => {
                  const base = Array.from({ length: trackCount }, (_, idx) => tracks[idx] ?? { id: `track-${idx + 1}`, name: `Track ${idx + 1}`, color: TRACK_COLORS[idx % TRACK_COLORS.length], mixerChannel: idx % 8 });
                  base[i] = { ...base[i], solo: !base[i].solo };
                  engineActions.setSequencerTracks(base);
                }}>S</button>
                <button type="button" className="text-[9px] text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-amber)]" title="Create/select pattern for this track" onClick={() => {
                  const existing = patterns.find((p) => p.channelId === (track?.id ?? `track-${i + 1}`));
                  if (existing) selectPattern(existing.id); else createPattern(i);
                }}>+P</button>
              </div>
            ); })}
            <button type="button" className="w-full px-2 py-1 text-[10px] rounded border border-dashed border-[var(--mpc-console-groove)] text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-amber)] hover:border-[var(--mpc-console-amber)]" onClick={() => {
              const nextIndex = trackCount;
              const nextTrack = {
                id: `track-${nextIndex + 1}`,
                name: `Track ${nextIndex + 1}`,
                color: TRACK_COLORS[nextIndex % TRACK_COLORS.length],
                mixerChannel: nextIndex % 8,
              };
              const next = [...Array.from({ length: trackCount }, (_, idx) => tracks[idx] ?? { id: `track-${idx + 1}`, name: `Track ${idx + 1}`, color: TRACK_COLORS[idx % TRACK_COLORS.length], mixerChannel: idx % 8 }), nextTrack];
              engineActions.setSequencerTracks(next);
              setTrackCount(nextIndex + 1);
              createPattern(nextIndex);
            }}>+ Add Instrument Track</button>
          </div>
          )}
          <div className="px-2 py-1.5 flex items-center justify-between text-[10px] tracking-[0.14em] text-[var(--mpc-console-muted)] border-y border-[var(--mpc-console-ink-2)]">
            <span>ARRANGEMENTS{arrangements.length > 0 ? ` (${arrangements.length})` : ''}</span>
            <button type="button" className="text-[9px] hover:text-[var(--mpc-console-amber)]" onClick={saveCurrentArrangement} title="Snapshot the current timeline clips as a named arrangement">SAVE</button>
          </div>
          <div className="overflow-auto max-h-[30%] p-1.5 space-y-1">
            {arrangements.length === 0 && (
              <div className="px-2 py-1 text-[9px] text-[var(--mpc-console-muted)]">No saved arrangements — SAVE snapshots the timeline; RECALL replaces it.</div>
            )}
            {arrangements.map((arrangement) => (
              <div key={arrangement.id} className="flex items-center gap-1.5 px-2 py-1 rounded border border-[var(--mpc-console-ink-2)] bg-[var(--mpc-console-ink)] hover:border-[var(--mpc-console-groove)]">
                <div className="min-w-0 flex-1">
                  {editingArrId === arrangement.id ? (
                    <input
                      className="w-full bg-[var(--mpc-console-ink)] border border-[var(--mpc-console-groove)] rounded px-1 py-0.5 text-[10px] text-[var(--mpc-console-paper-hi)]"
                      value={editingArrName}
                      autoFocus
                      onChange={(e) => setEditingArrName(e.target.value)}
                      onBlur={commitArrangementName}
                      onKeyDown={(e) => { if (e.key === 'Enter') (e.target as HTMLInputElement).blur(); if (e.key === 'Escape') setEditingArrId(null); }}
                      maxLength={32}
                    />
                  ) : (
                    <button type="button" className="block w-full text-left min-w-0" onDoubleClick={() => { setEditingArrId(arrangement.id); setEditingArrName(arrangement.name); }} title="Double-click to rename">
                      <div className="text-[10px] text-[var(--mpc-console-paper)] truncate">{arrangement.name}</div>
                      <div className="text-[9px] text-[var(--mpc-console-muted)] truncate">{arrangement.clips.length} clip{arrangement.clips.length === 1 ? '' : 's'}</div>
                    </button>
                  )}
                </div>
                <button type="button" className="px-1 rounded text-[9px] text-[var(--mpc-console-muted)] hover:text-[var(--mpc-console-amber)]" title="Replace the timeline with this arrangement (patterns are shared)" onClick={() => recallArrangement(arrangement.id)}>RECALL</button>
                <button type="button" className="px-1 rounded text-[9px] text-[var(--mpc-console-muted)] hover:text-[var(--mpc-danger)]" title="Delete arrangement" onClick={() => { if (editingArrId === arrangement.id) setEditingArrId(null); engineActions.deleteArrangement(arrangement.id); }}>✕</button>
              </div>
            ))}
          </div>
        </div>
        </Show>

        <div className="flex-1 min-w-0 min-h-0 flex flex-col">
          <div ref={rulerRef} className="overflow-hidden border-b border-[var(--mpc-console-ink-2)] bg-[var(--mpc-console-ink)] cursor-pointer" onPointerDown={(e) => { const rect = rulerRef.current?.getBoundingClientRect(); if (!rect) return; const x = e.clientX - rect.left + (rulerRef.current?.scrollLeft ?? 0); engineActions.transport('locate', clamp(snap(x / zoomX, snapBeat), 0, totalBeats)); }} title="Click to locate playhead">
            <div style={{ width: gridW, height: 40, position: 'relative' }} className="select-none">
              {transport.loopEnabled && (
                <div className="absolute top-0 bottom-0 bg-[var(--mpc-console-amber)]/10 border-x border-[var(--mpc-console-amber)]/35" style={{ left: transport.loopStartBeat * zoomX, width: Math.max(0, (transport.loopEndBeat - transport.loopStartBeat) * zoomX) }} />
              )}
              {sections.map((section) => {
                const selected = section.id === selectedSectionId;
                const editing = section.id === editingSectionId;
                return (
                  <div
                    key={section.id}
                    className={`absolute top-0.5 h-4 rounded-sm border px-1 flex items-center gap-1 overflow-hidden ${selected ? 'ring-1 ring-[var(--mpc-console-paper-3)] z-20' : 'z-10'}`}
                    style={{
                      left: section.startBeat * zoomX + 1,
                      width: Math.max(20, section.lengthBeats * zoomX - 2),
                      background: `${section.color ?? 'var(--mpc-console-amber)'}33`,
                      borderColor: section.color ?? 'var(--mpc-console-amber)',
                    }}
                    onPointerDown={(e) => e.stopPropagation()}
                    onClick={(e) => {
                      e.stopPropagation();
                      if (selected && !editing) { setEditingSectionId(section.id); setEditingSectionName(section.name); return; }
                      setSelectedSectionId(section.id);
                      engineActions.transport('locate', section.startBeat);
                    }}
                    onDoubleClick={(e) => { e.stopPropagation(); setSelectedSectionId(section.id); loopSection(section); }}
                    onContextMenu={(e) => { e.preventDefault(); e.stopPropagation(); if (selectedSectionId === section.id) setSelectedSectionId(null); if (editingSectionId === section.id) setEditingSectionId(null); engineActions.deleteSection(section.id); }}
                    title={`${section.name} · bars ${(section.startBeat / 4 + 1).toFixed(0)}–${((section.startBeat + section.lengthBeats) / 4 + 1).toFixed(0)} — click locates, double-click loops, right-click deletes`}
                  >
                    {editing ? (
                      <input
                        autoFocus
                        className="w-full bg-transparent text-[9px] text-[var(--mpc-console-paper-hi)] outline-none"
                        value={editingSectionName}
                        onChange={(e) => setEditingSectionName(e.target.value)}
                        onBlur={commitSectionName}
                        onKeyDown={(e) => { if (e.key === 'Enter') (e.target as HTMLInputElement).blur(); if (e.key === 'Escape') setEditingSectionId(null); }}
                        onClick={(e) => e.stopPropagation()}
                        onDoubleClick={(e) => e.stopPropagation()}
                        maxLength={24}
                      />
                    ) : (
                      <span className="text-[9px] font-semibold text-[var(--mpc-console-paper-hi)] truncate">{section.name}</span>
                    )}
                  </div>
                );
              })}
              {Array.from({ length: bars + 1 }, (_, b) => (
                <div key={b} className="absolute top-4 bottom-0 border-l border-[var(--mpc-console-groove)] text-[9px] text-[var(--mpc-console-muted)] pl-1" style={{ left: b * 4 * zoomX }}>
                  {b + 1}
                </div>
              ))}
              <div className="absolute top-0 bottom-0 w-px bg-[var(--mpc-console-amber)] z-10 pointer-events-none" style={{ left: playheadX }} />
            </div>
          </div>
          <div
            ref={gridRef}
            className="flex-1 overflow-auto relative bg-[var(--mpc-bg)]"
            onPointerDown={onGridPointerDown}
            onContextMenu={(e) => e.preventDefault()}
            onScroll={(e) => { if (rulerRef.current) rulerRef.current.scrollLeft = e.currentTarget.scrollLeft; }}
            onDragOver={(e) => {
              if (!e.dataTransfer.types.includes('application/x-bh-pattern-id')) return;
              e.preventDefault();
              e.dataTransfer.dropEffect = 'copy';
              const patternId = dragPatternRef.current ?? selectedPatternId ?? '';
              if (!patternId) return;
              const beat = clamp(snap(beatFromClientX(e.clientX), snapBeat), 0, totalBeats);
              const trackIndex = trackFromClientY(e.clientY);
              setDragGhost((g) => (g && g.patternId === patternId && g.trackIndex === trackIndex && g.startBeat === beat) ? g : { patternId, trackIndex, startBeat: beat });
            }}
            onDragLeave={(e) => { if (e.currentTarget.contains(e.relatedTarget as Node)) return; setDragGhost(null); }}
            onDrop={(e) => {
              const patternId = e.dataTransfer.getData('application/x-bh-pattern-id');
              if (!patternId) return;
              e.preventDefault();
              const beat = clamp(snap(beatFromClientX(e.clientX), snapBeat), 0, totalBeats);
              const trackIndex = trackFromClientY(e.clientY);
              placeClip(patternId, trackIndex, beat);
              setDragGhost(null);
            }}
          >
            <div style={{ width: gridW, height: gridH, position: 'relative' }} className="select-none">
              {Array.from({ length: trackCount }, (_, t) => {
                const tr = tracks[t];
                const muted = !!tr?.mute || (hasSolo && !tr?.solo);
                return (
                  <div
                    key={t}
                    className="absolute left-0 right-0 border-b border-[var(--mpc-console-ink)]"
                    style={{
                      top: t * rowH,
                      height: rowH,
                      background: muted ? 'rgba(0,0,0,0.18)' : (t % 2 ? 'rgba(255,255,255,0.01)' : 'transparent'),
                      opacity: muted ? 0.65 : 1,
                    }}
                  />
                );
              })}
              {Array.from({ length: totalBeats + 1 }, (_, b) => (
                <div key={b} className="absolute top-0 bottom-0 border-l" style={{ left: b * zoomX, borderColor: b % 4 === 0 ? 'var(--mpc-console-groove)' : 'var(--mpc-console-ink)' }} />
              ))}
              {transport.loopEnabled && (
                <div className="absolute top-0 bottom-0 bg-[var(--mpc-console-amber)]/6 border-x border-[var(--mpc-console-amber)]/20 pointer-events-none" style={{ left: transport.loopStartBeat * zoomX, width: Math.max(0, (transport.loopEndBeat - transport.loopStartBeat) * zoomX) }} />
              )}
              {clips.map((clip) => {
                const pat = patterns.find((p) => p.id === clip.patternId);
                const color = pat?.color ?? 'var(--mpc-console-blue-hi)';
                const selected = selectedClipIds.has(clip.id);
                const trackMuted = !!tracks[clip.trackIndex]?.mute || (hasSolo && !tracks[clip.trackIndex]?.solo);
                const notes = pat?.notes ?? [];
                const pitches = notes.map((n) => n.pitch);
                const minP = pitches.length ? Math.min(...pitches) : 0;
                const maxP = pitches.length ? Math.max(...pitches) : 1;
                const pRange = Math.max(1, maxP - minP);
                return (
                  <div key={clip.id}
                    className={`absolute rounded-sm border px-1.5 py-1 overflow-hidden cursor-pointer ${selected ? 'ring-1 ring-[var(--mpc-console-paper-3)] z-20' : 'z-10'}`}
                    style={{
                      left: clip.startBeat * zoomX + 1,
                      top: clip.trackIndex * rowH + 3,
                      width: Math.max(18, clip.lengthBeat * zoomX - 2),
                      height: rowH - 6,
                      opacity: clip.mute || trackMuted ? 0.45 : 1,
                      background: `linear-gradient(180deg, ${color}cc, ${color}88)`,
                      borderColor: selected ? 'var(--mpc-console-paper-3)' : `${color}dd`,
                      boxShadow: selected ? `0 0 0 1px ${color}, 0 4px 12px rgba(0,0,0,0.45)` : '0 1px 4px rgba(0,0,0,0.35)',
                    }}
                    onPointerDown={(e) => onClipPointerDown(e, clip)}
                    onDoubleClick={(e) => { e.stopPropagation(); openPatternInPianoRoll(clip.patternId); }}
                    onContextMenu={(e) => { e.preventDefault(); e.stopPropagation(); setSelectedClipIds(new Set([clip.id])); engineActions.deleteClip(clip.id); }}
                    title={`${pat?.name ?? 'Pattern'} — ${pat?.channelId ?? ''} — double-click Piano Roll, right-click delete, Alt-drag copy`}
                  >
                    <div className="text-[10px] font-semibold text-[#111] truncate relative z-10">{pat?.name ?? clip.patternId}</div>
                    <div className="absolute inset-x-1 bottom-1 top-4 opacity-55 pointer-events-none">
                      {notes.slice(0, 80).map((n) => {
                        const l = (n.startBeat / Math.max(1, pat?.lengthBeats ?? clip.lengthBeat)) * 100;
                        const w = (n.lengthBeat / Math.max(1, pat?.lengthBeats ?? clip.lengthBeat)) * 100;
                        const t = ((maxP - n.pitch) / pRange) * 100;
                        return <span key={n.id} className="absolute h-[2px] rounded-sm bg-[#111]/70" style={{ left: `${l}%`, width: `${Math.max(2, w)}%`, top: `${clamp(t, 0, 92)}%` }} />;
                      })}
                    </div>
                    <div className="absolute right-0 top-0 bottom-0 w-2 cursor-ew-resize bg-black/0 hover:bg-white/10 z-10" />
                  </div>
                );
              })}
              {dragGhost && (() => {
                const pat = patterns.find((p) => p.id === dragGhost.patternId);
                if (!pat) return null;
                return (
                  <div className="absolute rounded-sm border border-dashed pointer-events-none z-20" style={{
                    left: dragGhost.startBeat * zoomX + 1,
                    top: dragGhost.trackIndex * rowH + 3,
                    width: Math.max(18, pat.lengthBeats * zoomX - 2),
                    height: rowH - 6,
                    background: `${pat.color}55`,
                    borderColor: pat.color,
                  }}>
                    <div className="text-[10px] font-semibold text-[#111] px-1.5 py-1 truncate">{pat.name}</div>
                  </div>
                );
              })()}
              <div className="absolute top-0 bottom-0 w-px bg-[var(--mpc-console-amber)] z-30 pointer-events-none" style={{ left: playheadX }} />
            </div>
          </div>
          <div className="border-t border-[var(--mpc-console-ink-2)] bg-[var(--mpc-bg)] px-2 py-1 text-[10px] text-[var(--mpc-console-muted)] flex gap-3 flex-wrap">
            <span className="text-[var(--mpc-console-amber)]">{transport.playMode === 'song' ? 'SONG MODE' : 'PATTERN MODE'}</span>
            <span>{tool === 'paint' ? 'Paint: click/drag to place pattern' : 'Select: drag to move, edge to resize'}</span>
            <span>Drag pattern to timeline</span>
            <span>Double-click: Piano Roll</span>
            <span>Alt-drag/Ctrl+D: duplicate</span>
            <span>M: mute clip</span>
            <span>U: make unique</span>
            <span>+ SEC: section (click locate · 2×click loop)</span>
            <span>Split/Dup Range</span>
            <span>Right-click/Del: delete</span>
            <span>Ruler click: locate</span>
            {selectedClip && <span className="text-[var(--mpc-console-amber)]">Selected: {patterns.find((p) => p.id === selectedClip.patternId)?.name} @ bar {(selectedClip.startBeat / 4 + 1).toFixed(2)}</span>}
          </div>
        </div>
      </div>
    </div>
  );
}
