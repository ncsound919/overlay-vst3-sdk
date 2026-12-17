import { ChevronLeft, ChevronRight } from 'lucide-react';
import { LcdCanvas } from '../components/machine/LcdCanvas';
import { Panel } from '../components/layout/Panel';
import { engineActions } from '../hooks/useEngine';

const SOFT_KEYS = ['MAIN', 'PROGRAM', 'SEQ', 'MIX', 'FX'];

function sendKey(code: number) {
  engineActions.machineKey(code);
}

export function MachineWorkspace() {
  return (
    <div className="flex h-full min-h-0 items-start gap-6">
      <div className="flex flex-col items-center gap-4">
        <LcdCanvas />

        <div className="instrument-panel flex items-center gap-3 rounded-lg px-3 py-2">
          <button
            type="button"
            aria-label="Previous field"
            onClick={() => sendKey(0)}
            className="hardware-btn grid h-9 w-9 place-items-center rounded-md text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
          >
            <ChevronLeft size={15} />
          </button>
          <div
            className="grid h-14 w-14 place-items-center rounded-full border border-[var(--mpc-console-metal)]"
            style={{
              background: 'radial-gradient(circle at 35% 30%, var(--mpc-console-metal) 0%, var(--mpc-border-soft) 45%, var(--mpc-panel-2) 100%)',
              boxShadow: 'inset 0 1px 0 rgba(255,255,255,0.08), inset 0 -8px 14px rgba(0,0,0,0.35), 0 2px 6px rgba(0,0,0,0.35)',
            }}
            aria-hidden
          >
            <div className="h-8 w-8 rounded-full border border-black/30 bg-[radial-gradient(circle_at_35%_30%,var(--mpc-border),var(--mpc-panel-2))] shadow-[inset_0_1px_2px_rgba(255,255,255,0.06)]" />
          </div>
          <button
            type="button"
            aria-label="Next field"
            onClick={() => sendKey(1)}
            className="hardware-btn grid h-9 w-9 place-items-center rounded-md text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
          >
            <ChevronRight size={15} />
          </button>
        </div>
      </div>

      <aside className="flex w-[300px] shrink-0 flex-col gap-3">
        <Panel title="Soft keys">
          <div className="grid grid-cols-5 gap-1.5">
            {SOFT_KEYS.map((label, index) => (
              <button
                key={label}
                type="button"
                onClick={() => sendKey(index + 2)}
                className="hardware-btn rounded-md py-2 font-mono-tech text-[11px] text-[var(--mpc-muted)] hover:text-[var(--mpc-accent)]"
              >
                {label}
              </button>
            ))}
          </div>
        </Panel>

        <Panel title="Why this pane exists">
          <p className="text-[12px] leading-relaxed text-[var(--mpc-faint)]">
            This is the real 240×64 framebuffer, read from the emulated HD61830. Anything the modern UI has not
            re-skinned yet is still reachable here — sequence edit, song mode, disk operations — because the original
            firmware is drawing it.
          </p>
        </Panel>

        <Panel title="Contract">
          <p className="text-[12px] leading-relaxed text-[var(--mpc-faint)]">
            Pixels arrive as <span className="font-mono-tech">/machine/frame/&lt;seq&gt;.png</span>. The event channel
            only carries the sequence number, so this pane costs a few bytes per frame instead of kilobytes.
          </p>
        </Panel>
      </aside>
    </div>
  );
}
