import { useState } from 'react';

interface Route {
  source: string;
  destination: string;
  amount: string;
  row: number;
  column: number;
}

const ROUTES: Route[] = [
  { source: 'LFO 1', destination: 'FILTER CUTOFF', amount: '+24', row: 0, column: 0 },
  { source: 'ENV 2', destination: 'DELAY MIX', amount: '-12', row: 2, column: 1 },
  { source: 'VELOCITY', destination: 'SATURATION', amount: '+18', row: 3, column: 2 },
  { source: 'LFO 2', destination: 'PITCH', amount: '+07', row: 1, column: 3 },
];

/**
 * A deliberately tiny modulation matrix: one physical STEP button cycles
 * through the four factory routes while the LED grid shows source × destination.
 */
export function MiniModMatrix() {
  const [index, setIndex] = useState(0);
  const route = ROUTES[index];

  return (
    <section className="instrument-panel relative shrink-0 overflow-hidden rounded-lg p-3">
      <div className="hw-screw pointer-events-none absolute left-2 top-2 scale-75 opacity-50" />
      <div className="hw-screw pointer-events-none absolute right-2 top-2 scale-75 opacity-50" />

      <div className="mb-2 flex items-center gap-2 pl-3 pr-3">
        <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">mini mod matrix</div>
        <div className="etched-line flex-1" />
        <span className="font-mono-tech text-[9px] text-[var(--mpc-faint)] tnum">
          {String(index + 1).padStart(2, '0')}/{String(ROUTES.length).padStart(2, '0')}
        </span>
      </div>

      <div className="flex gap-3">
        <div className="instrument-panel-inset grid shrink-0 grid-cols-4 gap-1.5 rounded-md p-2">
          {Array.from({ length: 16 }, (_, cell) => {
            const row = Math.floor(cell / 4);
            const column = cell % 4;
            const active = row === route.row && column === route.column;
            const guide = row === route.row || column === route.column;
            return (
              <span
                key={cell}
                aria-hidden
                className="h-2 w-2 rounded-full transition-all"
                style={{
                  backgroundColor: active
                    ? 'var(--mpc-accent)'
                    : guide
                      ? 'rgba(232,163,61,0.22)'
                      : 'rgba(255,255,255,0.06)',
                  boxShadow: active
                    ? '0 0 7px rgba(232,163,61,0.7), inset 0 1px 0 rgba(255,255,255,0.35)'
                    : 'inset 0 1px 1px rgba(0,0,0,0.55)',
                }}
              />
            );
          })}
        </div>

        <div className="flex min-w-0 flex-1 flex-col justify-between gap-1.5">
          <div className="space-y-0.5 font-mono-tech text-[9px] leading-tight">
            <div className="flex gap-1.5">
              <span className="w-7 shrink-0 text-[var(--mpc-faint)]">src</span>
              <span className="truncate text-[var(--mpc-text)]">{route.source}</span>
            </div>
            <div className="flex gap-1.5">
              <span className="w-7 shrink-0 text-[var(--mpc-faint)]">dest</span>
              <span className="truncate text-[var(--mpc-text)]">{route.destination}</span>
            </div>
            <div className="flex gap-1.5">
              <span className="w-7 shrink-0 text-[var(--mpc-faint)]">amt</span>
              <span className="text-[var(--mpc-accent)] tnum">{route.amount}%</span>
            </div>
          </div>

          <button
            type="button"
            onClick={() => setIndex((current) => (current + 1) % ROUTES.length)}
            className="hardware-btn rounded px-2 py-1 font-mono-tech text-[9px] uppercase tracking-[0.12em] text-[var(--mpc-muted)] hover:text-[var(--mpc-accent)]"
          >
            step route
          </button>
        </div>
      </div>
    </section>
  );
}
