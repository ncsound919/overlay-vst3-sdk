import { Check, Eye, EyeOff, RotateCcw } from 'lucide-react';
import { Panel } from '../components/layout/Panel';
import {
  SECTION_CATALOGUE,
  WORKSPACE_CATALOGUE,
  applyPreset,
  resetPreferences,
  setDensity,
  setRailCollapsed,
  setSectionVisible,
  setUiScale,
  setWorkspaceVisible,
  usePreferences,
  type PresetId,
  type SectionDef,
} from '../lib/preferences';
import { resetWorkflowPrefs, setWorkflowPrefs, useWorkflowPrefs } from '../lib/workflowPrefs';

const PRESETS: { id: PresetId; label: string; blurb: string }[] = [
  { id: 'simple', label: 'Simple', blurb: 'Core screens only, advanced panels hidden.' },
  { id: 'standard', label: 'Standard', blurb: 'Every screen, with secondary panels tucked away.' },
  { id: 'advanced', label: 'Advanced', blurb: 'Everything visible.' },
];

function ToggleRow({
  label,
  description,
  checked,
  onChange,
}: {
  label: string;
  description?: string;
  checked: boolean;
  onChange: (next: boolean) => void;
}) {
  return (
    <button
      type="button"
      role="switch"
      aria-checked={checked}
      onClick={() => onChange(!checked)}
      className={[
        'flex w-full items-start gap-3 rounded-md border px-2.5 py-2 text-left transition-colors',
        checked
          ? 'border-[rgba(255,255,255,0.16)] bg-[rgba(255,255,255,0.05)] hover:border-[rgba(255,255,255,0.26)]'
          : 'border-[rgba(255,255,255,0.06)] bg-[rgba(0,0,0,0.14)] hover:border-[rgba(255,255,255,0.14)]',
      ].join(' ')}
    >
      <span
        aria-hidden
        className={[
          'mt-0.5 flex h-4 w-7 shrink-0 items-center rounded-full border px-0.5 transition-colors',
          checked ? 'border-[rgba(255,255,255,0.34)] bg-[rgba(255,255,255,0.16)]' : 'border-[var(--mpc-border)] bg-black/35',
        ].join(' ')}
      >
        <span
          className={[
            'h-2.5 w-2.5 rounded-full transition-transform',
            checked ? 'translate-x-2.5 bg-[var(--mpc-text)]' : 'bg-[var(--mpc-faint)]',
          ].join(' ')}
        />
      </span>
      <span className="min-w-0 flex-1">
        <span className="block text-[12px] leading-tight text-[var(--mpc-text)]">{label}</span>
        {description && (
          <span className="mt-0.5 block text-[10.5px] leading-snug text-[var(--mpc-faint)]">{description}</span>
        )}
      </span>
      <span
        className={[
          'mt-0.5 font-mono-tech text-[9px] uppercase tracking-[0.1em]',
          checked ? 'text-[var(--mpc-text)]' : 'text-[var(--mpc-faint)]',
        ].join(' ')}
      >
        {checked ? 'on' : 'off'}
      </span>
    </button>
  );
}

const GROUP_LABELS: Record<string, string> = {
  global: 'Top bar & status',
  ...Object.fromEntries(WORKSPACE_CATALOGUE.map((ws) => [ws.id, ws.label])),
};

// Both derive only from the static catalogue, so they are built once rather
// than on every settings render.
const SECTIONS_BY_GROUP = SECTION_CATALOGUE.reduce<Record<string, SectionDef[]>>((groups, section) => {
  (groups[section.workspace] ??= []).push(section);
  return groups;
}, {});
const GROUP_ORDER = ['global', ...WORKSPACE_CATALOGUE.filter((ws) => SECTIONS_BY_GROUP[ws.id]).map((ws) => ws.id)];

export function SettingsWorkspace() {
  const preferences = usePreferences();
  const workflow = useWorkflowPrefs();

  return (
    <div className="flex h-full min-h-0 flex-col gap-3 overflow-y-auto pr-1">
      <div className="instrument-panel flex shrink-0 flex-wrap items-center gap-3 rounded-lg px-4 py-3">
        <div className="min-w-0">
          <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">interface settings</div>
          <div className="mt-0.5 text-[12px] text-[var(--mpc-muted)]">
            Pick a preset, or trim screens and panels one at a time.
          </div>
        </div>
        <div className="ml-auto flex flex-wrap items-center gap-1.5">
          {PRESETS.map((preset) => {
            const active = preferences.preset === preset.id;
            return (
              <button
                key={preset.id}
                type="button"
                title={preset.blurb}
                onClick={() => applyPreset(preset.id)}
                className={[
                  'hardware-btn flex items-center gap-1.5 rounded-md px-2.5 py-1.5 font-mono-tech text-[10px] uppercase tracking-[0.08em]',
                  active ? 'hardware-btn-active text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]',
                ].join(' ')}
              >
                {active && <Check size={11} />}
                {preset.label}
              </button>
            );
          })}
          <button
            type="button"
            onClick={resetPreferences}
            className="hardware-btn flex items-center gap-1.5 rounded-md px-2.5 py-1.5 font-mono-tech text-[10px] uppercase tracking-[0.08em] text-[var(--mpc-faint)]"
            title="Restore the standard layout"
          >
            <RotateCcw size={11} />
            Reset
          </button>
        </div>
      </div>

      <div className="grid min-h-0 gap-3 xl:grid-cols-[340px_minmax(0,1fr)]">
        <div className="flex h-fit flex-col gap-3">
          <Panel title="Layout" bodyClassName="flex flex-col gap-2">
            <div className="flex flex-col gap-1 rounded-md border border-[rgba(255,255,255,0.06)] bg-[rgba(0,0,0,0.14)] px-2.5 py-2">
              <label htmlFor="ui-scale" className="flex items-center justify-between text-[12px] text-[var(--mpc-text)]">
                <span>Interface zoom</span>
                <span className="font-mono-tech text-[10px] text-[var(--mpc-accent)]">
                  {Math.round((preferences.uiScale ?? 1) * 100)}%
                </span>
              </label>
              <input
                id="ui-scale"
                type="range"
                min={0.85}
                max={1.25}
                step={0.05}
                value={preferences.uiScale ?? 1}
                onChange={(e) => setUiScale(Number(e.target.value))}
                aria-label="Interface zoom"
                title="Interface zoom (Ctrl+= / Ctrl+- / Ctrl+0)"
                className="w-full accent-[#e5a63f]"
              />
            </div>
            <ToggleRow
              label="Compact density"
              description="Tighter padding on panels and headers for small screens."
              checked={(preferences.density ?? 'comfortable') === 'compact'}
              onChange={(next) => setDensity(next ? 'compact' : 'comfortable')}
            />
            <ToggleRow
              label="Collapse workspace rail"
              description="Slim icon rail without number badges or grille."
              checked={preferences.railCollapsed === true}
              onChange={(next) => setRailCollapsed(next)}
            />
          </Panel>

          <Panel title="Screens" bodyClassName="flex flex-col gap-1.5">
            {WORKSPACE_CATALOGUE.map((ws) => (
              <ToggleRow
                key={ws.id}
                label={ws.label}
                checked={preferences.workspaces[ws.id] !== false}
                onChange={(next) => setWorkspaceVisible(ws.id, next)}
              />
            ))}
            <p className="text-[10.5px] leading-snug text-[var(--mpc-faint)]">
              Unchecked screens leave the rail; the last one stays protected.
            </p>
          </Panel>
        </div>

        <div className="flex h-fit flex-col gap-3">
          <Panel title="Workflow automation" bodyClassName="grid gap-1.5 md:grid-cols-2">
            <p className="col-span-full mb-1 text-[11px] leading-relaxed text-[var(--mpc-faint)]">
              The one-tap beat path: detect after import, commit after detect, Editor handoff after send, pad advance
              after send-to-pad. Turn a step off to do it by hand.
            </p>
            <ToggleRow
              label="Auto-detect on import"
              description="Run threshold slice detection when a sample arrives with no slices."
              checked={workflow.autoDetectOnImport}
              onChange={(next) => setWorkflowPrefs({ autoDetectOnImport: next })}
            />
            <ToggleRow
              label="Auto-commit after detect"
              description="Send fresh slices to pads automatically (drum programs, clears unmapped). Off: only Build writes pads."
              checked={workflow.autoCommitAfterDetect}
              onChange={(next) => setWorkflowPrefs({ autoCommitAfterDetect: next })}
            />
            <ToggleRow
              label="Open Editor on send"
              description="Jump to the Editor when Browser sends a sample to it."
              checked={workflow.autoOpenEditorOnSend}
              onChange={(next) => setWorkflowPrefs({ autoOpenEditorOnSend: next })}
            />
            <ToggleRow
              label="Advance pad after send"
              description="Move the Browser target to the next empty pad after Send to Pad."
              checked={workflow.autoAdvancePad}
              onChange={(next) => setWorkflowPrefs({ autoAdvancePad: next })}
            />
            <div className="col-span-full flex flex-wrap items-center gap-2">
              <label className="font-mono-tech text-[10px] text-[var(--mpc-faint)]" htmlFor="workflow-autoroute">
                auto-commit mixer route
              </label>
              <select
                id="workflow-autoroute"
                className="rounded border border-[var(--mpc-border)] bg-black/20 px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)]"
                value={workflow.autoRoute}
                onChange={(e) => setWorkflowPrefs({ autoRoute: e.target.value as typeof workflow.autoRoute })}
                title="Mixer routing applied by the automatic commit"
              >
                <option value="none">unchanged</option>
                <option value="by-bank">by bank</option>
                <option value="by-pad-group">by pad group</option>
                <option value="single">single channel</option>
              </select>
              <button
                type="button"
                onClick={resetWorkflowPrefs}
                className="hardware-btn rounded-md px-2.5 py-1.5 font-mono-tech text-[10px] uppercase tracking-[0.08em] text-[var(--mpc-faint)]"
                title="Restore workflow automation defaults"
              >
                Reset workflow
              </button>
            </div>
            <p className="col-span-full text-[11px] leading-relaxed text-[var(--mpc-faint)]">
              If Build disables with “Bank H full”, pick any fresh bank/pad to unblock.
            </p>
          </Panel>

          <Panel title="Panels" bodyClassName="flex flex-col gap-3">
            {GROUP_ORDER.map((group) => {
              const sections = SECTIONS_BY_GROUP[group] ?? [];
              const allOn = sections.every((section) => preferences.sections[section.id] !== false);
              const visible = sections.filter((section) => preferences.sections[section.id] !== false).length;
              return (
                <div key={group} className="flex flex-col gap-1.5 border-t border-[rgba(255,255,255,0.05)] pt-2 first:border-t-0 first:pt-0">
                  <div className="flex items-center justify-between gap-2">
                    <h3 className="silkscreen text-[10px] text-[var(--mpc-faint)]">{GROUP_LABELS[group] ?? group}</h3>
                    <div className="flex items-center gap-2">
                      <span className="text-[10px] text-[var(--mpc-faint)]">
                        {visible}/{sections.length} visible
                      </span>
                      <button
                        type="button"
                        onClick={() => sections.forEach((section) => setSectionVisible(section.id, !allOn))}
                        className="flex items-center gap-1 font-mono-tech text-[9px] uppercase tracking-[0.08em] text-[var(--mpc-faint)] hover:text-[var(--mpc-muted)]"
                      >
                        {allOn ? <EyeOff size={10} /> : <Eye size={10} />}
                        {allOn ? 'hide all' : 'show all'}
                      </button>
                    </div>
                  </div>
                  <div className="grid gap-1.5 md:grid-cols-2">
                    {sections.map((section) => (
                      <ToggleRow
                        key={section.id}
                        label={section.label}
                        checked={preferences.sections[section.id] !== false}
                        onChange={(next) => setSectionVisible(section.id, next)}
                      />
                    ))}
                  </div>
                </div>
              );
            })}
          </Panel>
        </div>
      </div>
    </div>
  );
}
