import { useEffect, useRef, useState } from 'react';
import { ParamKnob } from '../components/controls/Knob';
import { Panel } from '../components/layout/Panel';
import { PadGrid } from '../components/pads/PadGrid';
import { padLabel, parsePadLabel } from '../lib/pads';
import { engineActions } from '../hooks/useEngine';
import { getState, useEngineState } from '../state/store';
import { PAD_PARAM_DEFS, padParamId } from '../types/protocol';

type PadClipboard = { kind: 'params'; pad: number; values: Record<string, number> } | null;

function readPadParams(pad: number): Record<string, number> {
  const params = getState().params;
  const values: Record<string, number> = {};
  for (const def of PAD_PARAM_DEFS) values[def.key] = params[padParamId(pad, def.key)] ?? 0;
  return values;
}

function writePadParams(pad: number, values: Record<string, number>): void {
  for (const def of PAD_PARAM_DEFS) {
    const v = values[def.key];
    if (typeof v === 'number') engineActions.setParamNormalised(padParamId(pad, def.key), v);
  }
}

export function PadsWorkspace() {
  const selectedPad = useEngineState((s) => s.selectedPad);
  const pads = useEngineState((s) => s.pads);
  const bank = useEngineState((s) => s.project.bank);
  const [clipboard, setClipboard] = useState<PadClipboard>(null);
  const [menu, setMenu] = useState<{ pad: number; x: number; y: number } | null>(null);
  const [chokeGroup, setChokeGroup] = useState(0);
  const menuRef = useRef<HTMLDivElement | null>(null);

  const pad = pads[selectedPad];
  const selectedLabel = padLabel(selectedPad);

  useEffect(() => {
    if (!menu) return;
    const close = (e: MouseEvent) => { if (menuRef.current && !menuRef.current.contains(e.target as Node)) setMenu(null); };
    const onKey = (e: KeyboardEvent) => { if (e.key === 'Escape') setMenu(null); };
    window.addEventListener('mousedown', close);
    window.addEventListener('keydown', onKey);
    return () => { window.removeEventListener('mousedown', close); window.removeEventListener('keydown', onKey); };
  }, [menu]);

  const copyPad = (padIndex: number) => {
    setClipboard({ kind: 'params', pad: padIndex, values: readPadParams(padIndex) });
    setMenu(null);
  };
  const pastePad = (padIndex: number) => {
    if (!clipboard) return;
    writePadParams(padIndex, clipboard.values);
    setMenu(null);
  };
  const swapPad = (padIndex: number) => {
    if (!clipboard) return;
    const targetValues = readPadParams(padIndex);
    writePadParams(padIndex, clipboard.values);
    writePadParams(clipboard.pad, targetValues);
    setClipboard({ kind: 'params', pad: padIndex, values: targetValues });
    setMenu(null);
  };
  const clearPad = (padIndex: number) => { engineActions.clearPad(padIndex); setMenu(null); };
  const assignSample = (padIndex: number) => {
    engineActions.selectPad(padIndex);
    engineActions.selectWorkspace('browser');
    setMenu(null);
  };
  const setPadChokeGroup = (padIndex: number, group: number) => {
    engineActions.setPadProgram(padIndex, { muteGroup: Math.max(0, Math.min(16, Math.round(group))) });
  };
  // Asymmetric choke: this pad cuts the named pad (engine muteTargets are pad
  // indices, not groups — e.g. the open hat cuts the closed hat, not vice
  // versa). The symmetric half stays on the choke-group number above.
  const [cutPadText, setCutPadText] = useState('');
  useEffect(() => { setCutPadText(''); }, [selectedPad]);
  const setPadCutTarget = (padIndex: number, text: string) => {
    const target = parsePadLabel(text);
    if (target === null || target === padIndex) return;
    engineActions.setPadProgram(padIndex, { muteTargets: [target, -1, -1, -1] });
  };
  const clearPadCutTarget = (padIndex: number) => {
    engineActions.setPadProgram(padIndex, { muteTargets: [-1, -1, -1, -1] });
    setCutPadText('');
  };

  return (
    <div className="flex h-full min-h-0 gap-3" onContextMenu={(e) => { if ((e.target as HTMLElement).closest('button')) return; e.preventDefault(); }}>
      <div className="flex min-w-0 flex-1 items-start">
        <div className="instrument-panel w-full max-w-[520px] rounded-lg p-3">
          <div className="mb-3 flex items-center gap-2">
            <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">pad matrix</div>
            <div className="etched-line flex-1" />
            <div className="text-[10px] text-[var(--mpc-faint)] font-mono-tech">right-click pad for actions</div>
          </div>
          <PadGrid onPadContextMenu={(padIndex, event) => { engineActions.selectPad(padIndex); setMenu({ pad: padIndex, x: event.clientX, y: event.clientY }); }} />
        </div>
      </div>

      <aside className="flex w-[320px] shrink-0 flex-col gap-2 overflow-y-auto pr-0.5">
        <Panel title="Pad">
          <div className="mb-1 flex items-baseline justify-between">
            <span className="text-[11px] text-[var(--mpc-faint)]">selected</span>
            <span className="font-mono-tech text-[13px] text-[var(--mpc-text)]">{selectedLabel}</span>
          </div>
          <div className="flex items-baseline justify-between">
            <span className="text-[11px] text-[var(--mpc-faint)]">slice</span>
            <span className="font-mono-tech text-[11px] text-[var(--mpc-muted)]">
              {pad?.sliceIndex === null || pad?.sliceIndex === undefined
                ? 'empty'
                : String(pad.sliceIndex + 1).padStart(2, '0')}
            </span>
          </div>
          <div className="flex items-baseline justify-between">
            <span className="text-[11px] text-[var(--mpc-faint)]">voices</span>
            <span className="font-mono-tech text-[11px] text-[var(--mpc-muted)] tnum">{pad?.voices ?? 0}</span>
          </div>
          <div className="mt-2 grid grid-cols-2 gap-1.5">
            <button type="button" className="hardware-btn rounded px-2 py-1.5 font-mono-tech text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-text)]" onClick={() => copyPad(selectedPad)}>Copy</button>
            <button type="button" disabled={!clipboard} className="hardware-btn rounded px-2 py-1.5 font-mono-tech text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-text)] disabled:opacity-40" onClick={() => pastePad(selectedPad)}>Paste</button>
            <button type="button" disabled={!clipboard} className="hardware-btn rounded px-2 py-1.5 font-mono-tech text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-text)] disabled:opacity-40" onClick={() => swapPad(selectedPad)}>Swap</button>
            <button type="button" className="hardware-btn rounded px-2 py-1.5 font-mono-tech text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-danger)]" onClick={() => clearPad(selectedPad)}>Clear</button>
          </div>
          <button type="button" className="hardware-btn mt-1.5 w-full rounded px-2 py-1.5 font-mono-tech text-[10px] text-[var(--mpc-muted)] hover:text-[var(--mpc-text)]" onClick={() => assignSample(selectedPad)}>Assign Sample…</button>
          <label className="mt-2 flex items-center justify-between gap-2 text-[11px] text-[var(--mpc-faint)]">
            <span title="Symmetric: every pad in this group cuts the others">Choke group</span>
            <div className="flex items-center gap-1">
              <input type="number" min={0} max={16} value={chokeGroup} onChange={(e) => setChokeGroup(Math.max(0, Math.min(16, Number(e.target.value) || 0)))} className="w-14 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 font-mono-tech text-[11px] text-[var(--mpc-text)]" />
              <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => setPadChokeGroup(selectedPad, chokeGroup)}>Set</button>
            </div>
          </label>
          <label className="mt-1.5 flex items-center justify-between gap-2 text-[11px] text-[var(--mpc-faint)]">
            <span title="Asymmetric: this pad cuts the named pad (e.g. open hat cuts closed hat)">Cut pad</span>
            <div className="flex items-center gap-1">
              <input value={cutPadText} onChange={(e) => setCutPadText(e.target.value)} placeholder="B02" className="w-14 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 font-mono-tech text-[11px] text-[var(--mpc-text)]" />
              <button type="button" title="Set cut pad" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => setPadCutTarget(selectedPad, cutPadText)}>Set</button>
              <button type="button" title="Clear cut pad" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => clearPadCutTarget(selectedPad)}>Clear</button>
            </div>
          </label>
          <div className="mt-1 text-[10px] text-[var(--mpc-faint)]">{clipboard ? `Clipboard: ${padLabel(clipboard.pad)} params` : 'Clipboard: empty'}</div>
        </Panel>

        <Panel title="Voice" bodyClassName="grid grid-cols-3 gap-x-2 gap-y-3">
          {PAD_PARAM_DEFS.map((def) => (
            <ParamKnob key={def.key} id={padParamId(selectedPad, def.key)} size={58} />
          ))}
        </Panel>

        <p className="px-1 text-[12px] leading-relaxed text-[var(--mpc-faint)]">
          Velocity comes from where you hit the pad — top is a hard hit. Right-click a pad for copy/paste/swap/clear/assign. Keyboard: 1-4 / Q-R / A-F / Z-V.
        </p>
      </aside>

      {menu && (
        <div ref={menuRef} className="fixed z-50 min-w-[180px] rounded-md border border-[var(--mpc-border)] bg-[var(--mpc-panel)] p-1 shadow-lg" style={{ left: Math.min(menu.x, window.innerWidth - 200), top: Math.min(menu.y, window.innerHeight - 260) }}>
          <div className="px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">{padLabel(menu.pad)}</div>
          <button type="button" className="block w-full rounded px-2 py-1.5 text-left text-[11px] text-[var(--mpc-text)] hover:bg-[rgba(255,255,255,0.06)]" onClick={() => assignSample(menu.pad)}>Assign Sample…</button>
          <button type="button" className="block w-full rounded px-2 py-1.5 text-left text-[11px] text-[var(--mpc-text)] hover:bg-[rgba(255,255,255,0.06)]" onClick={() => copyPad(menu.pad)}>Copy Pad Params</button>
          <button type="button" disabled={!clipboard} className="block w-full rounded px-2 py-1.5 text-left text-[11px] text-[var(--mpc-text)] hover:bg-[rgba(255,255,255,0.06)] disabled:opacity-40" onClick={() => pastePad(menu.pad)}>Paste Pad Params</button>
          <button type="button" disabled={!clipboard} className="block w-full rounded px-2 py-1.5 text-left text-[11px] text-[var(--mpc-text)] hover:bg-[rgba(255,255,255,0.06)] disabled:opacity-40" onClick={() => swapPad(menu.pad)}>Swap With Copied</button>
          <button type="button" className="block w-full rounded px-2 py-1.5 text-left text-[11px] text-[var(--mpc-muted)] hover:bg-[rgba(255,255,255,0.06)]" onClick={() => { setPadChokeGroup(menu.pad, chokeGroup); setMenu(null); }}>Set Choke Group ({chokeGroup})</button>
          <div className="my-1 h-px bg-[var(--mpc-border)]" />
          <button type="button" className="block w-full rounded px-2 py-1.5 text-left text-[11px] text-[var(--mpc-danger)] hover:bg-[rgba(255,255,255,0.06)]" onClick={() => clearPad(menu.pad)}>Clear Pad</button>
        </div>
      )}
    </div>
  );
}
