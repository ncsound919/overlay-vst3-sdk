import { ChevronDown, ChevronUp, Trash2 } from 'lucide-react';
import { FxFace } from './FxFace';
import type { FxModuleSpec } from './rackModules';

interface FxRackUnitProps {
  spec: FxModuleSpec;
  position: number;
  total: number;
  bypassed: boolean;
  level: number;
  onToggle: () => void;
  onMoveUp: () => void;
  onMoveDown: () => void;
  onRemove: () => void;
}

export function FxRackUnit({
  spec,
  position,
  total,
  bypassed,
  level,
  onToggle,
  onMoveUp,
  onMoveDown,
  onRemove,
}: FxRackUnitProps) {
  const active = !bypassed;

  return (
    <article className="rack-unit" title={`${spec.note} — master bus insert`}>
      <div className="rack-ear" aria-hidden>
        <span className="hw-screw scale-75" />
        <span className="rack-ear-label">{String(position).padStart(2, '0')}</span>
        <span className="hw-screw scale-75" />
      </div>

      <div className="rack-face relative px-2.5 py-1.5">
        <span
          className="pointer-events-none absolute inset-y-0 left-0 w-[2px]"
          style={{ backgroundColor: spec.accent, opacity: 0.55 }}
        />
        <span
          className="pointer-events-none absolute inset-x-0 top-0 h-px"
          style={{ background: `linear-gradient(90deg, ${spec.accent}66, transparent 55%)` }}
        />
        <span
          className="pointer-events-none absolute inset-0 opacity-[0.035] mix-blend-overlay"
          style={{
            backgroundImage:
              "url(\"data:image/svg+xml,%3Csvg viewBox='0 0 140 140' xmlns='http://www.w3.org/2000/svg'%3E%3Cfilter id='n'%3E%3CfeTurbulence type='fractalNoise' baseFrequency='0.9' numOctaves='2' stitchTiles='stitch'/%3E%3C/filter%3E%3Crect width='100%25' height='100%25' filter='url(%23n)'/%3E%3C/svg%3E\")",
          }}
        />

        <div className="relative flex items-center justify-between gap-2">
          <div className="flex min-w-0 items-baseline gap-1.5">
            <span className="nameplate shrink-0 rounded px-1 py-0.5 font-mono-tech text-[8px] tracking-[0.04em] text-[var(--mpc-muted)]">
              {spec.model}
            </span>
            <h2 className="truncate text-[11px] font-semibold tracking-wide text-[var(--mpc-text)]">
              {spec.name}
            </h2>
            <span
              className={[
                'silkscreen shrink-0 text-[8px]',
                spec.kind === 'mpc' ? 'text-[var(--mpc-accent)]/80' : 'text-[var(--mpc-faint)]',
              ].join(' ')}
            >
              {spec.kind === 'mpc' ? 'mpc' : 'insert'}
            </span>
          </div>

          <div className="flex shrink-0 items-center gap-1">
            <span
              aria-hidden
              className="mr-0.5 h-1.5 w-1.5 rounded-full transition-all"
              style={{
                backgroundColor: active ? 'var(--mpc-ok)' : 'var(--mpc-border)',
                boxShadow: active
                  ? '0 0 6px rgba(111,207,151,0.65), inset 0 1px 0 rgba(255,255,255,0.35)'
                  : 'inset 0 1px 2px rgba(0,0,0,0.6)',
              }}
            />
            <button
              type="button"
              onClick={onToggle}
              aria-pressed={active}
              aria-label={`${active ? 'Bypass' : 'Enable'} ${spec.name}`}
              className={[
                'hardware-btn w-7 rounded px-1 py-0.5 font-mono-tech text-[8px] uppercase tracking-wider',
                active ? 'hardware-btn-active' : 'text-[var(--mpc-faint)]',
              ].join(' ')}
            >
              {active ? 'on' : 'byp'}
            </button>
            <button
              type="button"
              onClick={onMoveUp}
              disabled={position === 1}
              aria-label={`Move ${spec.name} up`}
              className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--mpc-faint)] disabled:opacity-30"
            >
              <ChevronUp size={10} />
            </button>
            <button
              type="button"
              onClick={onMoveDown}
              disabled={position === total}
              aria-label={`Move ${spec.name} down`}
              className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--mpc-faint)] disabled:opacity-30"
            >
              <ChevronDown size={10} />
            </button>
            <button
              type="button"
              onClick={onRemove}
              aria-label={`Remove ${spec.name}`}
              className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--mpc-faint)] hover:text-[var(--mpc-danger)]"
            >
              <Trash2 size={10} />
            </button>
          </div>
        </div>

        <div className="relative mt-1">
          <FxFace spec={spec} level={active ? level : 0} />
        </div>
      </div>

      <div className="rack-ear rack-ear-right" aria-hidden>
        <span className="hw-screw scale-75" />
        <span className="rack-ear-label">bus</span>
        <span className="hw-screw scale-75" />
      </div>
    </article>
  );
}
