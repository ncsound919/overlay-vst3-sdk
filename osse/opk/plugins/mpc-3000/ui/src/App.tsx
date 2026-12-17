import { Suspense, lazy, useEffect, useRef, useState, type ComponentType } from 'react';
import { LeftRail, StatusBar, TopBar } from './components/layout/Shell';
import { ProtocolMismatchBanner } from './components/layout/ProtocolMismatchBanner';
import { WorkflowAutomation } from './components/layout/WorkflowAutomation';
import { advanceWorkflow, WorkflowBar } from './components/layout/WorkflowBar';
import { WorkspaceBoundary } from './components/layout/WorkspaceBoundary';
import { engineActions, useEngine } from './hooks/useEngine';
import { onIdle } from './lib/idle';
import { labelProgramChannel } from './lib/mixerAssign';
import { getState, useEngineState } from './state/store';
import { clampUiScale, getPreferences, setUiScale, visibleWorkspaceIds, usePreferences } from './lib/preferences';
import { KEY_TO_PAD, isModalOpen, isTypingTarget, resolveShortcut, workspaceShortcutIndex } from './lib/keymap';
import { bankOffset } from './lib/pads';

// Workspaces are code-split: only the active screen ships in the first chunk.
const workspaceModule = <T extends Record<string, unknown>>(
  loader: () => Promise<T>,
  name: keyof T,
) => lazy(() => loader().then((mod) => ({ default: mod[name] as ComponentType })));

const EditorWorkspace = workspaceModule(() => import('./workspaces/EditorWorkspace'), 'EditorWorkspace');
const FxWorkspace = workspaceModule(() => import('./workspaces/FxWorkspace'), 'FxWorkspace');
const MidiWorkspace = workspaceModule(() => import('./workspaces/MidiWorkspace'), 'MidiWorkspace');
const MixerWorkspace = workspaceModule(() => import('./workspaces/MixerWorkspace'), 'MixerWorkspace');
const PerformanceWorkspace = workspaceModule(() => import('./workspaces/PerformanceWorkspace'), 'PerformanceWorkspace');
const PianoRollWorkspace = workspaceModule(() => import('./workspaces/PianoRollWorkspace'), 'PianoRollWorkspace');
const PlaylistWorkspace = workspaceModule(() => import('./workspaces/PlaylistWorkspace'), 'PlaylistWorkspace');
const SynthWorkspace = workspaceModule(() => import('./workspaces/SynthWorkspace'), 'SynthWorkspace');
const BrowserWorkspace = workspaceModule(() => import('./workspaces/BrowserWorkspace'), 'BrowserWorkspace');
const MixologyWorkspace = workspaceModule(() => import('./workspaces/MixologyWorkspace'), 'MixologyWorkspace');
const SettingsWorkspace = workspaceModule(() => import('./workspaces/SettingsWorkspace'), 'SettingsWorkspace');

// Same modules as the lazy screens above: warmed once the browser is idle so
// the first visit to another screen renders instantly instead of flashing the
// Suspense fallback. The bundler still emits one chunk per module.
const WORKSPACE_PRELOADS: (() => Promise<unknown>)[] = [
  () => import('./workspaces/EditorWorkspace'),
  () => import('./workspaces/PerformanceWorkspace'),
  () => import('./workspaces/PianoRollWorkspace'),
  () => import('./workspaces/PlaylistWorkspace'),
  () => import('./workspaces/MixerWorkspace'),
  () => import('./workspaces/SynthWorkspace'),
  () => import('./workspaces/FxWorkspace'),
  () => import('./workspaces/MixologyWorkspace'),
  () => import('./workspaces/MidiWorkspace'),
  () => import('./workspaces/BrowserWorkspace'),
  () => import('./workspaces/SettingsWorkspace'),
];

function WorkspaceFallback() {
  return (
    <div className="flex h-full items-center justify-center text-[11px] uppercase tracking-[0.2em] text-[var(--mpc-text-dim)]">
      Loading workspace…
    </div>
  );
}

export default function App() {
  useEngine();
  const workspace = useEngineState((s) => s.workspace);
  const sampleName = useEngineState((s) => s.sample?.name);
  const preferences = usePreferences();
  const [showHelp, setShowHelp] = useState(false);
  const lastSampleName = useRef<string | undefined>(undefined);

  // Hiding the screen you are on should land you somewhere useful instead of
  // leaving an empty bed behind.
  useEffect(() => {
    if (workspace === 'settings') return;
    if (preferences.workspaces[workspace] === false) {
      engineActions.selectWorkspace(visibleWorkspaceIds()[0] ?? 'editor');
    }
  }, [workspace, preferences]);

  // Warm the code-split workspace chunks once the browser is idle, so
  // switching screens feels instant after first paint.
  useEffect(() => {
    return onIdle(() => {
      for (const load of WORKSPACE_PRELOADS) load().catch(() => { /* chunk optional */ });
    });
  }, []);

  // Give the program strip the loaded sample's name on first import, so the
  // console shows what is actually playing instead of "Ch 1".
  useEffect(() => {
    if (!sampleName || sampleName === lastSampleName.current) return;
    lastSampleName.current = sampleName;
    labelProgramChannel(sampleName);
  }, [sampleName]);

  useEffect(() => {
    const cycleWorkspace = () => {
      const visible = visibleWorkspaceIds();
      if (visible.length === 0) return;
      const index = visible.indexOf(getState().workspace);
      engineActions.selectWorkspace(visible[(index + 1) % visible.length]);
    };

    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape' && showHelp) { event.preventDefault(); setShowHelp(false); return; }
      if (isTypingTarget(event.target)) return;
      // Space/Enter already activate a focused button, select or link. Let
      // that control handle the key instead of also toggling transport.
      if (
        (event.code === 'Space' || event.code === 'Enter') &&
        event.target instanceof HTMLElement &&
        ['BUTTON', 'SELECT', 'OPTION', 'A'].includes(event.target.tagName)
      ) {
        return;
      }
      // A modal owns the keyboard: no workspace cycling, slice selection or
      // transport toggling while a confirmation is waiting on the user.
      if (isModalOpen()) return;
      if ((event.key === '?' || (event.key === '/' && event.shiftKey)) && !event.ctrlKey && !event.metaKey && !event.altKey) {
        event.preventDefault();
        setShowHelp((v) => !v);
        return;
      }

      // Alt+1..9, Alt+0 jumps straight to a visible workspace (Alt+0 is the
      // tenth) and never fights Tab focus.
      if (event.altKey && !event.ctrlKey && !event.metaKey) {
        const visible = visibleWorkspaceIds();
        const index = workspaceShortcutIndex(event.key, visible.length);
        if (index !== null) {
          event.preventDefault();
          engineActions.selectWorkspace(visible[index]);
          return;
        }
      }

      const shortcut = resolveShortcut(event);
      if (shortcut === 'toggle-transport') {
        event.preventDefault();
        engineActions.toggleTransport();
        return;
      }

      if (shortcut === 'next-workspace' && document.activeElement === document.body) {
        event.preventDefault();
        cycleWorkspace();
        return;
      }

      if (shortcut === 'next-slice' || shortcut === 'prev-slice') {
        const slices = getState().slices;
        if (slices.length === 0) return;
        event.preventDefault();
        const current = getState().selectedSlice ?? 0;
        const step = shortcut === 'next-slice' ? 1 : -1;
        const next = (current + step + slices.length) % slices.length;
        engineActions.selectSlice(next);
        // Hear the slice you land on so stepping through a chop needs no extra click.
        engineActions.auditionSlice(next);
        return;
      }

      // Global interface zoom: Ctrl+= / Ctrl+- / Ctrl+0, never fights typing.
      if ((event.ctrlKey || event.metaKey) && !event.altKey && (event.key === '=' || event.key === '+' || event.key === '-' || event.key === '_' || event.key === '0')) {
        event.preventDefault();
        const current = getPreferences().uiScale ?? 1;
        if (event.key === '0') setUiScale(1);
        else setUiScale(clampUiScale(current + (event.key === '=' || event.key === '+' ? 0.05 : -0.05)));
        return;
      }

      if (event.repeat) return;

      // The guided next step, same as the WorkflowBar action button.
      if (shortcut === 'next-action') {
        event.preventDefault();
        advanceWorkflow();
        return;
      }

      const localPad = KEY_TO_PAD[event.key.toLowerCase()];
      if (localPad !== undefined) {
        // Editor chop keys (S/A/D/F) never also fire their pad.
        const st = getState();
        if (st.workspace === 'editor' && ['s', 'a', 'd', 'f'].includes(event.key.toLowerCase())) return;
        event.preventDefault();
        const bank = st.project.bank;
        engineActions.triggerPad(bankOffset(bank) + localPad, 100);
      }
    };

    const onKeyUp = (event: KeyboardEvent) => {
      if (isTypingTarget(event.target)) return;
      const localPad = KEY_TO_PAD[event.key.toLowerCase()];
      if (localPad !== undefined) {
        const bank = getState().project.bank;
        engineActions.releasePad(bankOffset(bank) + localPad);
      }
    };

    window.addEventListener('keydown', onKeyDown);
    window.addEventListener('keyup', onKeyUp);
    return () => {
      window.removeEventListener('keydown', onKeyDown);
      window.removeEventListener('keyup', onKeyUp);
    };
  }, [showHelp]);

  const uiScale = preferences.uiScale ?? 1;
  const density = preferences.density ?? 'comfortable';
  return (
    <div className="h-full overflow-auto p-1 sm:p-2 lg:p-3">
      <div
        style={{ zoom: uiScale }}
        className={['app-chassis relative flex h-full min-h-[480px] min-w-0 flex-col overflow-hidden text-[var(--mpc-text)]', density === 'compact' ? 'density-compact' : ''].join(' ')}>

        <div className="pointer-events-none absolute inset-x-0 top-0 z-10 h-px bg-gradient-to-r from-transparent via-[rgba(255,246,226,0.16)] to-transparent" />
        <TopBar />
        <ProtocolMismatchBanner />
        <div className="flex min-h-0 flex-1">
          <LeftRail />
          <main className="flex min-w-0 flex-1 flex-col overflow-hidden p-1.5 sm:p-2">
            <WorkflowBar />
            <WorkflowAutomation />
            <div className="workspace-bed relative min-h-0 flex-1 overflow-auto rounded-md p-2 sm:p-3">
              <div className="ambient-glow pointer-events-none absolute inset-x-0 top-0 h-28" />
              <WorkspaceBoundary key={workspace} workspace={workspace}>
                <Suspense fallback={<WorkspaceFallback />}>
                  {workspace === 'editor' && <EditorWorkspace />}
                  {workspace === 'performance' && <PerformanceWorkspace />}
                  {workspace === 'piano-roll' && <PianoRollWorkspace />}
                  {workspace === 'playlist' && <PlaylistWorkspace />}
                  {workspace === 'mixer' && <MixerWorkspace />}
                  {workspace === 'synths' && <SynthWorkspace />}
                  {workspace === 'fx' && <FxWorkspace />}
                  {workspace === 'mixology' && <MixologyWorkspace />}
                  {workspace === 'midi' && <MidiWorkspace />}
                  {workspace === 'browser' && <BrowserWorkspace />}
                  {workspace === 'settings' && <SettingsWorkspace />}
                </Suspense>
              </WorkspaceBoundary>
            </div>
          </main>
        </div>
        {showHelp && (
          <div className="absolute inset-0 z-50 flex items-center justify-center bg-black/55 p-4" onClick={() => setShowHelp(false)}>
            <div
              role="dialog"
              aria-modal="true"
              aria-labelledby="shortcuts-help-title"
              className="max-h-full w-full max-w-3xl overflow-y-auto rounded-lg border border-[var(--mpc-border)] bg-[var(--mpc-panel,#1b1f24)] p-4 shadow-xl"
              onClick={(e) => e.stopPropagation()}
            >
              <div className="flex items-center justify-between">
                <h2 id="shortcuts-help-title" className="font-mono-tech text-[12px] uppercase tracking-[0.16em] text-[var(--mpc-accent)]">Shortcuts / Help</h2>
                <button type="button" autoFocus className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => setShowHelp(false)}>Close</button>
              </div>
              <div className="mt-3 grid grid-cols-1 gap-3 text-[11px] text-[var(--mpc-text)] sm:grid-cols-2">
                <div className="rounded border border-[rgba(255,255,255,0.06)] p-2"><div className="text-[var(--mpc-faint)] font-mono-tech text-[10px] uppercase">Global</div><div className="mt-1 space-y-0.5 font-mono-tech text-[10px]"><div><span className="text-[var(--mpc-accent)]">Space</span> Play/Stop</div><div><span className="text-[var(--mpc-accent)]">Alt+1..9, Alt+0</span> Switch workspace</div><div><span className="text-[var(--mpc-accent)]">[ / ]</span> Prev/next slice</div><div><span className="text-[var(--mpc-accent)]">?</span> Toggle this help</div><div><span className="text-[var(--mpc-accent)]">Flow</span> Find → Chop → Groove → Arrange (bar above)</div><div><span className="text-[var(--mpc-accent)]">N</span> Next step: Import → Chop → To pads → Arrange</div><div><span className="text-[var(--mpc-accent)]">Header</span> TAP tempo · MET click · DUP pattern · ↩/↪ pattern undo</div><div><span className="text-[var(--mpc-accent)]">Ctrl+= / - / 0</span> Interface zoom in/out/reset (Settings → Display)</div><div><span className="text-[var(--mpc-accent)]">Panels</span> Click a panel header to collapse it · rail « collapses</div></div></div>
                <div className="rounded border border-[rgba(255,255,255,0.06)] p-2"><div className="text-[var(--mpc-faint)] font-mono-tech text-[10px] uppercase">Editor / Chop</div><div className="mt-1 space-y-0.5 font-mono-tech text-[10px]"><div><span className="text-[var(--mpc-accent)]">Drag</span> Select range · <span className="text-[var(--mpc-accent)]">Dbl-click</span> Split/remove boundary</div><div><span className="text-[var(--mpc-accent)]">S</span> Split at playhead · <span className="text-[var(--mpc-accent)]">A</span> Audition range/slice</div><div><span className="text-[var(--mpc-accent)]">D</span> Detect slices · <span className="text-[var(--mpc-accent)]">B</span> Build program · <span className="text-[var(--mpc-accent)]">F</span> Fit view</div><div><span className="text-[var(--mpc-accent)]">Arrows</span> Nudge boundary · <span className="text-[var(--mpc-accent)]">Shift+Arrows</span> Nudge end</div><div><span className="text-[var(--mpc-accent)]">Del</span> Merge/remove slice · <span className="text-[var(--mpc-accent)]">Esc</span> Clear selection</div></div></div>
                <div className="rounded border border-[rgba(255,255,255,0.06)] p-2"><div className="text-[var(--mpc-faint)] font-mono-tech text-[10px] uppercase">Pads / Perform</div><div className="mt-1 space-y-0.5 font-mono-tech text-[10px]"><div><span className="text-[var(--mpc-accent)]">1-4 QWER ASDF ZXCV</span> Trigger pads</div><div><span className="text-[var(--mpc-accent)]">Right-click pad</span> Pad actions (copy/paste/swap/assign/clear)</div><div><span className="text-[var(--mpc-accent)]">Drag sample</span> Browser → pad to assign</div><div><span className="text-[var(--mpc-accent)]">Row header</span> Click groove · 2×click audition · Alt+click erase · drop sample loads pad</div><div><span className="text-[var(--mpc-accent)]">← / →</span> Nudge open row ±1 tick (Shift ±10)</div></div></div>
                <div className="rounded border border-[rgba(255,255,255,0.06)] p-2"><div className="text-[var(--mpc-faint)] font-mono-tech text-[10px] uppercase">Piano Roll</div><div className="mt-1 space-y-0.5 font-mono-tech text-[10px]"><div><span className="text-[var(--mpc-accent)]">Draw/Select</span> Add/move/resize notes</div><div><span className="text-[var(--mpc-accent)]">Q</span> Quantize · <span className="text-[var(--mpc-accent)]">TC</span> Timing correct · <span className="text-[var(--mpc-accent)]">Ctrl+D</span> Duplicate</div><div><span className="text-[var(--mpc-accent)]">Ctrl+C/V</span> Copy/Paste (Merge/Replace/Insert) · <span className="text-[var(--mpc-accent)]">Del</span> Delete</div><div><span className="text-[var(--mpc-accent)]">Strum/Arp/Human</span> Note tools (More) · <span className="text-[var(--mpc-accent)]">Q</span> Quantize</div><div><span className="text-[var(--mpc-accent)]">Ctrl+Wheel</span> Zoom · <span className="text-[var(--mpc-accent)]">Shift+Ctrl+Wheel</span> Row height</div></div></div>
                <div className="rounded border border-[rgba(255,255,255,0.06)] p-2"><div className="text-[var(--mpc-faint)] font-mono-tech text-[10px] uppercase">Playlist</div><div className="mt-1 space-y-0.5 font-mono-tech text-[10px]"><div><span className="text-[var(--mpc-accent)]">Paint/Select</span> Place/move/resize clips</div><div><span className="text-[var(--mpc-accent)]">Drag pattern</span> From list to timeline</div><div><span className="text-[var(--mpc-accent)]">Ctrl+D</span> Duplicate · <span className="text-[var(--mpc-accent)]">M</span> Mute · <span className="text-[var(--mpc-accent)]">U</span> Make unique</div><div><span className="text-[var(--mpc-accent)]">Split/Dup Range</span> Toolbar actions · <span className="text-[var(--mpc-accent)]">Del</span> Delete</div><div><span className="text-[var(--mpc-accent)]">+ SEC / SAVE</span> Song sections · snapshot arrangements</div></div></div>
                <div className="rounded border border-[rgba(255,255,255,0.06)] p-2"><div className="text-[var(--mpc-faint)] font-mono-tech text-[10px] uppercase">Mixer / Perform</div><div className="mt-1 space-y-0.5 font-mono-tech text-[10px]"><div><span className="text-[var(--mpc-accent)]">Strip colour</span> Pad bank colour · program colour (same as Perform)</div><div><span className="text-[var(--mpc-accent)]">Bank 1–8 … 41–48</span> 8 strips per screen, page through the console</div><div><span className="text-[var(--mpc-accent)]">Pages</span> Channels · Buses (sends) · Master (mastering chain)</div><div><span className="text-[var(--mpc-accent)]">Rows PADS / CHOPS / SONG</span> Re-role the step grid in one click</div></div></div>
              </div>
            </div>
          </div>
        )}
        <StatusBar />
      </div>
    </div>
  );
}
