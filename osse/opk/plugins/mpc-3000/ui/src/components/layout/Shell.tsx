import {
  Cable,
  Circle,
  Cpu,
  FolderOpen,
  ListMusic,
  Piano,
  Play,
  Rewind,
  Scissors,
  Settings,
  SlidersHorizontal,
  Sparkles,
  Square,
  Upload,
  Wand2,
  Zap,
} from 'lucide-react';
import { useEffect, useRef, useState, type ReactNode } from 'react';
import beathouseLogo from '../../assets/brand/beathouse-logo.png';
import { engineActions } from '../../hooks/useEngine';
import { workspaceShortcutKey } from '../../lib/keymap';
import { formatBarBeat, formatBytes } from '../../lib/format';
import { ClickScheduler, isMetronomeOn, setMetronomeOn } from '../../lib/metronome';
import { popRedo, popUndo, pushSnapshot, type PatternSnapshot } from '../../lib/patternUndo';
import { WORKSPACE_CATALOGUE, setRailCollapsed, usePreferences, useVisible } from '../../lib/preferences';
import { getState, useEngineState } from '../../state/store';
import type { WorkspaceId } from '../../types/protocol';

const RAIL_SYMBOL = { size: 18, strokeWidth: 1.8 } as const;

// The rail is the beat path, not a category list: Find first, then Chop,
// Groove, Arrange, with sound-design screens last. Alt+digits and Tab walk
// this order, so the cheapest keys always move the beat forward. Order and
// labels come from WORKSPACE_CATALOGUE so the rail, the shortcuts and the
// Settings screen list can never disagree; only the icon is rail-specific.
const RAIL_ICONS: Record<WorkspaceId, ReactNode> = {
  browser: <FolderOpen {...RAIL_SYMBOL} />,
  editor: <Scissors {...RAIL_SYMBOL} />,
  performance: <Zap {...RAIL_SYMBOL} />,
  'piano-roll': <Piano {...RAIL_SYMBOL} />,
  playlist: <ListMusic {...RAIL_SYMBOL} />,
  mixer: <SlidersHorizontal {...RAIL_SYMBOL} />,
  synths: <Cpu {...RAIL_SYMBOL} />,
  fx: <Wand2 {...RAIL_SYMBOL} />,
  mixology: <Sparkles {...RAIL_SYMBOL} />,
  midi: <Cable {...RAIL_SYMBOL} />,
  settings: <Settings {...RAIL_SYMBOL} />,
};

const WORKSPACES = WORKSPACE_CATALOGUE.map((workspace) => ({
  ...workspace,
  icon: RAIL_ICONS[workspace.id],
}));

function TransportButton({
  label,
  active,
  onClick,
  children,
  tone = 'default',
}: {
  label: string;
  active?: boolean;
  onClick: () => void;
  children: ReactNode;
  tone?: 'default' | 'record' | 'play';
}) {
  const activeClass =
    tone === 'record' ? 'on-red' : tone === 'play' ? 'on-green' : 'on-amber';
  return (
    <button
      type="button"
      aria-label={label}
      aria-pressed={active === undefined ? undefined : active}
      title={label}
      onClick={onClick}
      className={['transport-key', active ? activeClass : ''].join(' ')}
    >
      {children}
    </button>
  );
}

/**
 * Pattern quick actions (Q / +PAT / DUP / undo / redo). Isolated from TopBar
 * so the note snapshots don't re-stringify on every transport tick — this
 * subscribes to sequencer + mixer state only, not positionBeats.
 */
function PatternQuickActions() {
  const patterns = useEngineState((s) => s.sequencer.patterns);
  const selectedPatternId = useEngineState((s) => s.sequencer.selectedPatternId);
  const transportActiveId = useEngineState((s) => s.transport.activePatternId);
  const mixerChannels = useEngineState((s) => s.mixer.channels);
  const mixerSelectedId = useEngineState((s) => s.mixer.selectedChannelId);
  const activePatternId = transportActiveId ?? selectedPatternId ?? patterns[0]?.id;
  const activePattern = patterns.find((p) => p.id === activePatternId) ?? null;

  const quickQuantize = () => {
    if (activePatternId) engineActions.quantizePattern(activePatternId, 0.25, 1);
  };
  // New patterns auto-route to the selected mixer channel, like the playlist.
  const quickPattern = () => {
    const n = patterns.length + 1;
    const stamp = Date.now().toString(36);
    const id = `pat-${stamp}`;
    const ch = mixerChannels.find((c) => c.id === mixerSelectedId) ?? mixerChannels[0];
    engineActions.upsertPattern({ id, name: `Pattern ${n}`, color: '#e8a33d', lengthBeats: 16, channelId: ch?.id ?? 'default', laneKind: 'drum', notes: [] });
    engineActions.selectPattern(id);
    if (ch) engineActions.setMixerChannel(ch.id, { source: `Pattern ${n}` });
  };
  const duplicatePattern = () => {
    if (!activePattern) return;
    const stamp = Date.now().toString(36);
    const id = `pat-${stamp}`;
    engineActions.upsertPattern({
      ...activePattern,
      id,
      name: `${activePattern.name} Copy`,
      notes: activePattern.notes.map((nn, i) => ({ ...nn, id: `n-${stamp}-${i}` })),
    });
    engineActions.selectPattern(id);
  };

  // UI-local pattern undo/redo: snapshot the active pattern's notes on every
  // change (cap 50), restore via select + setPatternNotes.
  const undoRef = useRef<PatternSnapshot[]>([]);
  const redoRef = useRef<PatternSnapshot[]>([]);
  const suppressRef = useRef(false);
  const prevSnapRef = useRef<PatternSnapshot | null>(null);
  const [, forceHist] = useState(0);
  const notesKey = activePattern ? JSON.stringify(activePattern.notes) : '';
  useEffect(() => {
    if (!activePattern) { prevSnapRef.current = null; return; }
    const cur: PatternSnapshot = { patternId: activePattern.id, notes: activePattern.notes.map((nn) => ({ ...nn })) };
    if (suppressRef.current) {
      suppressRef.current = false;
      prevSnapRef.current = cur;
      forceHist((v) => v + 1);
      return;
    }
    const prevKey = prevSnapRef.current ? JSON.stringify(prevSnapRef.current.notes) : null;
    if (prevSnapRef.current && prevKey !== notesKey) {
      undoRef.current = pushSnapshot(undoRef.current, prevSnapRef.current);
      redoRef.current = [];
      forceHist((v) => v + 1);
    }
    prevSnapRef.current = cur;
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [activePatternId, notesKey]);
  const applyEntry = (entry: PatternSnapshot) => {
    suppressRef.current = true;
    engineActions.selectPattern(entry.patternId);
    engineActions.setPatternNotes(entry.patternId, entry.notes);
    forceHist((v) => v + 1);
  };
  const patternUndo = () => {
    if (!activePattern) return;
    const cur: PatternSnapshot = { patternId: activePattern.id, notes: activePattern.notes.map((nn) => ({ ...nn })) };
    const { undo, redo, entry } = popUndo(undoRef.current, redoRef.current, cur);
    if (!entry) return;
    undoRef.current = undo;
    redoRef.current = redo;
    applyEntry(entry);
  };
  const patternRedo = () => {
    if (!activePattern) return;
    const cur: PatternSnapshot = { patternId: activePattern.id, notes: activePattern.notes.map((nn) => ({ ...nn })) };
    const { undo, redo, entry } = popRedo(undoRef.current, redoRef.current, cur);
    if (!entry) return;
    undoRef.current = undo;
    redoRef.current = redo;
    applyEntry(entry);
  };

  return (
    <>
      <button type="button" onClick={quickQuantize} disabled={!activePatternId} aria-label="Quick quantize pattern to 16ths" title="Quantize active pattern to 16ths (Q)" className="transport-key !w-auto px-2 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40">Q</button>
      <button type="button" onClick={quickPattern} aria-label="New pattern" title="New 16-beat drum pattern on the selected mixer channel" className="transport-key !w-auto px-2 font-mono-tech text-[10px] text-[var(--mpc-muted)]">+PAT</button>
      <button type="button" onClick={duplicatePattern} disabled={!activePattern} aria-label="Duplicate pattern" title="Duplicate active pattern (D)" className="transport-key !w-auto px-2 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40">DUP</button>
      <button type="button" onClick={patternUndo} disabled={undoRef.current.length === 0} aria-label="Undo pattern edit" title="Undo pattern edit" className="transport-key !w-auto px-2 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40">↩</button>
      <button type="button" onClick={patternRedo} disabled={redoRef.current.length === 0} aria-label="Redo pattern edit" title="Redo pattern edit" className="transport-key !w-auto px-2 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40">↪</button>
    </>
  );
}

export function TopBar() {
  const transport = useEngineState((s) => s.transport);
  const memory = useEngineState((s) => s.memory);
  const sample = useEngineState((s) => s.sample);
  const chopMode = useEngineState((s) => s.project.chopMode);
  const programMode = useEngineState((s) => s.project.programMode);

  // UI-local metronome click (the engine has none): WebAudio blips on the beat.
  const [metOn, setMetOn] = useState(isMetronomeOn);
  const clickRef = useRef<ClickScheduler | null>(null);
  useEffect(() => {
    if (!clickRef.current) clickRef.current = new ClickScheduler();
    const sched = clickRef.current;
    if (metOn) sched.start(() => getState().transport.tempo, () => getState().transport.playing);
    else sched.stop();
    return () => sched.stop();
  }, [metOn]);
  const showTransport = useVisible('chrome.transport');
  const showProgram = useVisible('chrome.program');
  const showReadouts = useVisible('chrome.readouts');
  const showMemory = useVisible('chrome.memory');
  const showImport = useVisible('chrome.import');

  const usedRatio = memory.liveCap > 0 ? memory.liveBytes / memory.liveCap : 0;

  return (
    <header className="chassis-frame relative flex min-h-[68px] shrink-0 flex-wrap items-center gap-x-4 gap-y-2 border-x-0 border-t-0 px-3 py-2 sm:px-[18px]">
      <div className="pointer-events-none absolute inset-x-0 top-0 h-px bg-white/12" />
      <div className="pointer-events-none absolute inset-x-0 bottom-0 h-px bg-black/55" />
      <div className="hw-screw pointer-events-none absolute left-2 top-2 opacity-90" />
      <div className="hw-screw pointer-events-none absolute left-2 bottom-2 opacity-90" />

      {/* Engraved metal identity plate */}
      <div className="flex shrink-0 items-center gap-3 sm:pl-3">
        <div className="brand-plate flex items-center gap-2 sm:gap-3">
          <img
            src={beathouseLogo}
            alt="BeatHouse-1 logo"
            className="brand-logo hidden h-8 min-[420px]:block sm:h-[42px]"
            draggable={false}
          />
          <div className="flex flex-col gap-1.5">
            <div className="flex items-center gap-2">
              <span className="engraved text-[15px] font-semibold leading-none sm:text-[17px]">BeatHouse</span>
              <span className="brand-model-chip">MPC·1</span>
            </div>
            <span className="brand-tagline hidden sm:block">sampler · sequencer · mixer</span>
          </div>
        </div>
      </div>

      <div className="hidden min-w-0 flex-1 md:flex">
        <div className="truncate font-mono-tech text-[12px] text-[var(--mpc-text)]" title={sample ? `${sample.name} · chop ${chopMode}` : 'No sample loaded'}>
          {sample?.name ?? 'No sample loaded'}
        </div>
      </div>

      {/* Transport cluster */}
      {(showTransport || showProgram) && (
      <div className="instrument-panel-inset flex shrink-0 items-center gap-1.5 rounded-lg px-2 py-1.5">
        {showTransport && (
          <>
            <TransportButton label="Rewind" onClick={() => engineActions.transport('rewind')}>
              <Rewind size={15} />
            </TransportButton>
            <TransportButton label="Play / Stop" tone="play" active={transport.playing} onClick={engineActions.toggleTransport}>
              {transport.playing ? <Square size={13} fill="currentColor" /> : <Play size={15} fill="currentColor" />}
            </TransportButton>
            <TransportButton label="Record" tone="record" active={transport.recording} onClick={() => engineActions.transport('record')}>
              <Circle size={12} fill="currentColor" />
            </TransportButton>
          </>
        )}
        {showTransport && showProgram && (
          <div className="mx-0.5 h-6 w-px bg-black/50 shadow-[1px_0_0_rgba(255,255,255,0.05)]" />
        )}
        {showProgram && (
          <button
            type="button"
            onClick={() => engineActions.setProgramMode(programMode === 'drum' ? 'sample' : 'drum')}
            aria-label={`Program mode ${programMode}. Click to switch.`}
            title={programMode === 'drum' ? 'Drum: pads trigger slices. Click for Sample.' : 'Sample: chromatic across pads. Click for Drum.'}
            className="transport-key !w-auto !px-2.5 gap-1.5"
          >
            <span
              aria-hidden
              className="led"
              style={{
                backgroundColor: programMode === 'sample' ? 'var(--mpc-lcd)' : 'var(--mpc-ok)',
                boxShadow:
                  programMode === 'sample'
                    ? '0 0 7px rgba(74,144,226,0.7), inset 0 1px 0 rgba(255,255,255,0.4)'
                    : '0 0 7px rgba(122,209,155,0.7), inset 0 1px 0 rgba(255,255,255,0.4)',
              }}
            />
            <span className="font-mono-tech text-[10px] font-medium uppercase tracking-[0.12em] text-[var(--mpc-muted)]">
              {programMode === 'drum' ? 'drum' : 'sample'}
            </span>
          </button>
        )}
      </div>
      )}

      {/* Amber instrument readouts */}
      {showReadouts && (
        <div className="readout-lcd hidden items-center gap-4 xl:flex">
          <Readout label="BBT" value={formatBarBeat(transport.positionBeats)} wide />
          <span className="h-6 w-px bg-[rgba(229,166,63,0.16)]" />
          <Readout label="BPM" value={transport.tempo.toFixed(1)} />
          <Readout label="SW" value={`${transport.swing.toFixed(0)}%`} />
        </div>
      )}

      <div className="ml-auto flex flex-1 items-center justify-end gap-3">
        {/* Fast production calls: one click from anywhere, no workspace hop. */}
        <div className="hidden items-center gap-1 md:flex" role="toolbar" aria-label="Quick production actions">
          <PatternQuickActions />
          <button type="button" onClick={() => engineActions.tapTempo()} aria-label="Tap tempo" title="Tap tempo: click repeatedly to set BPM" className="transport-key !w-auto px-2 font-mono-tech text-[10px] text-[var(--mpc-muted)]">TAP</button>
          <button type="button" aria-pressed={metOn} onClick={() => { const next = !metOn; setMetOn(next); setMetronomeOn(next); }} aria-label="Metronome click" title="Metronome click (UI-local)" className={`transport-key !w-auto px-2 font-mono-tech text-[10px] ${metOn ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`}>MET</button>
          <button type="button" onClick={() => engineActions.saveProject()} aria-label="Save project" title="Save project" className="transport-key !w-auto px-2 font-mono-tech text-[10px] text-[var(--mpc-muted)]">SAVE</button>
          <button type="button" onClick={() => engineActions.selectWorkspace('fx')} aria-label="Open FX" title="Open FX rack" className="transport-key !w-auto px-2 font-mono-tech text-[10px] text-[var(--mpc-muted)]">FX</button>
        </div>
        {showMemory && (
          <div className="hidden w-36 lg:block" title={`Sample RAM ${formatBytes(memory.liveBytes)} / ${formatBytes(memory.liveCap)}`}>
            <div className="seg-meter">
              {Array.from({ length: 24 }, (_, index) => {
                const on = index < Math.round(usedRatio * 24);
                const colour =
                  usedRatio > 0.9 ? 'var(--mpc-danger)' : index >= 20 ? 'var(--mpc-warn)' : 'var(--mpc-accent)';
                return (
                  <span
                    key={index}
                    aria-hidden
                    style={{
                      backgroundColor: on ? colour : undefined,
                      boxShadow: on ? `0 0 5px ${colour}66` : undefined,
                    }}
                  />
                );
              })}
            </div>
          </div>
        )}
        {showImport && (
          <button
            type="button"
            onClick={engineActions.importSample}
            className="transport-key"
            aria-label="Import sample"
            title="Import sample"
          >
            <Upload size={14} />
          </button>
        )}
      </div>
      <div className="hw-screw pointer-events-none absolute right-2 top-2 opacity-80" />
      <div className="hw-screw pointer-events-none absolute right-2 bottom-2 opacity-80" />
    </header>
  );
}

function Readout({ label, value, wide }: { label: string; value: string; wide?: boolean }) {
  return (
    <div className={wide ? 'min-w-[96px]' : 'min-w-[54px]'}>
      <div className="readout-lcd-label">{label}</div>
      <div className="font-mono-tech text-[14px] font-semibold leading-tight tnum">{value}</div>
    </div>
  );
}

export function LeftRail() {
  const workspace = useEngineState((s) => s.workspace);
  const preferences = usePreferences();
  const visibleWorkspaces = WORKSPACES.filter((item) => preferences.workspaces[item.id] !== false);
  const collapsed = preferences.railCollapsed === true;

  return (
    <nav
      aria-label="Workspaces"
      className={['relative flex min-h-0 shrink-0 flex-col gap-1 overflow-y-auto overflow-x-hidden border-r border-[var(--line-soft)] bg-[linear-gradient(180deg,var(--s-raised)_0%,var(--s-panel)_58%,var(--s-shell)_100%)] shadow-[inset_-1px_0_0_var(--line-soft)]', collapsed ? 'w-[40px] p-1' : 'w-[56px] p-2'].join(' ')}>
      <button
        type="button"
        onClick={() => setRailCollapsed(!collapsed)}
        aria-label={collapsed ? 'Expand workspace rail' : 'Collapse workspace rail'}
        title={collapsed ? 'Expand rail' : 'Collapse rail (more room for the workspace)'}
        className="rail-btn !py-1.5 text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
      >
        <span aria-hidden className="font-mono-tech text-[10px] leading-none">{collapsed ? '»' : '«'}</span>
      </button>
      <div className="pointer-events-none absolute inset-x-0 top-0 h-20 bg-[linear-gradient(180deg,rgba(255,255,255,0.045),transparent)]" />
      {visibleWorkspaces.map((item, index) => {
        const active = workspace === item.id;
        // Badge mirrors the Alt+number handler in App: same order, same filter.
        const keyDigit = workspaceShortcutKey(index);
        return (
          <button
            key={item.id}
            type="button"
            onClick={() => engineActions.selectWorkspace(item.id)}
            aria-current={active ? 'page' : undefined}
            aria-label={item.label}
            title={keyDigit ? `${item.label} (Alt+${keyDigit})` : item.label}
            className={['rail-btn relative !gap-0 !py-2.5', active ? 'rail-btn-active' : ''].join(' ')}
          >
            {item.icon}
            {!collapsed && keyDigit && (
              <span aria-hidden className="rail-key font-mono-tech">
                {keyDigit}
              </span>
            )}
          </button>
        );
      })}
      <div className="mt-auto flex flex-col gap-1 pt-1">
        <button
          type="button"
          onClick={() => engineActions.selectWorkspace('settings')}
          aria-current={workspace === 'settings' ? 'page' : undefined}
          aria-label="Settings"
          title="Settings"
          className={['rail-btn !gap-0 !py-2.5', workspace === 'settings' ? 'rail-btn-active' : ''].join(' ')}
        >
          <Settings size={18} strokeWidth={1.8} />
        </button>
      </div>
      {!collapsed && (
        <div aria-hidden className="mt-1 flex flex-col items-center gap-2 py-1 opacity-70">
          <div className="hw-screw" />
          <div className="vent-grille h-3 w-9" />
          <div className="hw-screw" />
        </div>
      )}
    </nav>
  );
}

export function StatusBar() {
  const bridgeMode = useEngineState((s) => s.bridgeMode);
  const error = useEngineState((s) => s.error);
  const slots = useEngineState((s) => s.memory.slotsUsed);

  return (
    <footer className="relative flex h-8 shrink-0 items-center gap-3 border-t border-[var(--line-soft)] bg-[linear-gradient(180deg,var(--s-raised)_0%,var(--s-shell)_100%)] px-4 font-mono-tech text-[10px] text-[var(--t-low)] shadow-[inset_0_1px_0_var(--seam-hi)]">
      <div className="pointer-events-none absolute inset-x-0 top-0 h-px bg-[linear-gradient(90deg,transparent,rgba(229,166,63,0.2),transparent)]" />
      <span className="flex items-center gap-1.5" title={`${bridgeMode === 'native' ? 'JUCE engine' : 'Mock backend'} · ${slots}/128 slots · 16-bit · 44.1 kHz`}>
        <span className={`led ${bridgeMode === 'native' ? 'on-green' : 'on-amber'} !h-1.5 !w-1.5`} />
        {bridgeMode === 'native' ? 'engine' : 'mock'}
      </span>
      {error && (
        <>
          <span role="status" aria-live="polite" className="ml-auto min-w-0 truncate text-[var(--mpc-faint)]">
            {error}
          </span>
          <button type="button" onClick={engineActions.clearError} className="text-[var(--mpc-danger)] hover:underline">
            dismiss
          </button>
        </>
      )}
    </footer>
  );
}
