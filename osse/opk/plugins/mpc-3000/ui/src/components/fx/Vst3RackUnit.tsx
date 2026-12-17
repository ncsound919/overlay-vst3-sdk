import { ChevronDown, ChevronUp, ExternalLink, Trash2 } from 'lucide-react';
import type { HostedPluginState } from '../../types/protocol';

interface Vst3RackUnitProps {
  hosted?: HostedPluginState;
  position: number;
  total: number;
  onToggle: () => void;
  onOpenEditor: () => void;
  /** Only for units whose order the audio path actually follows. */
  onMoveUp?: () => void;
  onMoveDown?: () => void;
  onRemove: () => void;
  /** Instruments only: opt-in multi-instrument render + MIDI channel filter. */
  onRoutingChange?: (midiChannel: number, receivesMidi: boolean) => void;
}

export function Vst3RackUnit({
  hosted,
  position,
  total,
  onToggle,
  onOpenEditor,
  onMoveUp,
  onMoveDown,
  onRemove,
  onRoutingChange,
}: Vst3RackUnitProps) {
  const status = hosted?.status ?? 'loading';
  const active = status === 'loaded' && !hosted?.bypassed;
  const ready = status === 'loaded';
  const failed = status === 'failed' || status === 'missing';
  const instrument = hosted?.role === 'instrument';
  const activeInstrument = instrument && hosted?.active === true;

  return (
    <article className="rack-unit" title={hosted?.error ?? (instrument ? 'Hosted VST3 instrument' : 'Hosted VST3 effect')}>
      <div className="rack-ear" aria-hidden>
        <span className="hw-screw scale-75" />
        <span className="rack-ear-label">{String(position).padStart(2, '0')}</span>
        <span className="hw-screw scale-75" />
      </div>

      <div className="rack-face relative px-2.5 py-1.5">
        <span className="pointer-events-none absolute inset-y-0 left-0 w-[2px] bg-[var(--mpc-console-blue-hi)]/55" />
        <span className="pointer-events-none absolute inset-x-0 top-0 h-px bg-gradient-to-r from-[var(--mpc-console-blue-hi)]/40 to-transparent" />
        <span
          className="pointer-events-none absolute inset-0 opacity-[0.03] mix-blend-overlay"
          style={{
            backgroundImage:
              "url(\"data:image/svg+xml,%3Csvg viewBox='0 0 140 140' xmlns='http://www.w3.org/2000/svg'%3E%3Cfilter id='n'%3E%3CfeTurbulence type='fractalNoise' baseFrequency='0.9' numOctaves='2' stitchTiles='stitch'/%3E%3C/filter%3E%3Crect width='100%25' height='100%25' filter='url(%23n)'/%3E%3C/svg%3E\")",
          }}
        />

        <div className="relative flex items-center justify-between gap-2">
          <div className="flex min-w-0 items-baseline gap-1.5">
            <span className="nameplate shrink-0 rounded px-1 py-0.5 font-mono-tech text-[8px] tracking-[0.04em] text-[var(--mpc-console-blue-hi)]">
              {instrument ? (activeInstrument ? 'VST3 ACTIVE' : 'VST3 INSTR') : 'VST3 HOST'}
            </span>
            <h2 className="truncate text-[11px] font-semibold tracking-wide text-[var(--mpc-text)]">
              {hosted?.name ?? 'Loading plugin…'}
            </h2>
            <span className="silkscreen shrink-0 text-[8px] text-[var(--mpc-faint)]">
              {hosted?.vendor ?? 'external'}
            </span>
          </div>

          <div className="flex shrink-0 items-center gap-1">
            <span
              aria-hidden
              className="mr-0.5 h-1.5 w-1.5 rounded-full transition-all"
              style={{
                backgroundColor: failed
                  ? 'var(--mpc-danger)'
                  : active
                    ? 'var(--mpc-ok)'
                    : status === 'loading'
                      ? 'var(--mpc-warn)'
                      : 'var(--mpc-border)',
                boxShadow: failed
                  ? '0 0 6px rgba(224,108,90,0.65)'
                  : active
                    ? '0 0 6px rgba(111,207,151,0.65)'
                    : status === 'loading'
                      ? '0 0 6px rgba(226,176,74,0.55)'
                      : undefined,
              }}
            />
            <button
              type="button"
              onClick={onToggle}
              disabled={!ready}
              aria-pressed={active}
              aria-label={`${active ? 'Bypass' : 'Enable'} ${hosted?.name ?? 'plugin'}`}
              className={[
                'hardware-btn w-7 rounded px-1 py-0.5 font-mono-tech text-[8px] uppercase tracking-wider disabled:opacity-30',
                active ? 'hardware-btn-active' : 'text-[var(--mpc-faint)]',
              ].join(' ')}
            >
              {active ? 'on' : 'byp'}
            </button>
            <button
              type="button"
              onClick={onOpenEditor}
              disabled={!ready}
              aria-label={`Open ${hosted?.name ?? 'plugin'} editor`}
              className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--mpc-console-blue-hi)] disabled:opacity-30"
            >
              <ExternalLink size={10} />
            </button>
            {onMoveUp && onMoveDown && (
              <>
                <button
                  type="button"
                  onClick={onMoveUp}
                  disabled={position === 1}
                  aria-label={`Move ${hosted?.name ?? 'plugin'} up`}
                  className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--mpc-faint)] disabled:opacity-30"
                >
                  <ChevronUp size={10} />
                </button>
                <button
                  type="button"
                  onClick={onMoveDown}
                  disabled={position === total}
                  aria-label={`Move ${hosted?.name ?? 'plugin'} down`}
                  className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--mpc-faint)] disabled:opacity-30"
                >
                  <ChevronDown size={10} />
                </button>
              </>
            )}
            <button
              type="button"
              onClick={onRemove}
              aria-label={`Remove ${hosted?.name ?? 'plugin'}`}
              className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--mpc-faint)] hover:text-[var(--mpc-danger)]"
            >
              <Trash2 size={10} />
            </button>
          </div>
        </div>

        <div className="relative mt-1 flex items-stretch gap-2">
          <div className="instrument-panel-inset flex min-w-0 flex-1 items-center gap-3 rounded-[3px] px-2 py-1">
            <div className="flex h-6 w-7 shrink-0 flex-col items-center justify-center rounded-[2px] bg-[var(--mpc-panel)] shadow-[inset_0_0_10px_rgba(80,140,220,0.15)]">
              <span className="font-mono-tech text-[9px] font-semibold leading-none tracking-[0.06em] text-[var(--mpc-console-blue-hi)]">
                VST3
              </span>
              <span className="font-mono-tech text-[6px] leading-none text-[var(--mpc-console-blue-lo)]">64</span>
            </div>
            <div className="min-w-0 flex-1">
              <div className="flex items-baseline gap-2">
                <span
                  className={[
                    'font-mono-tech text-[9px] uppercase tracking-[0.08em]',
                    failed ? 'text-[var(--mpc-danger)]' : active ? 'text-[var(--mpc-ok)]' : 'text-[var(--mpc-warn)]',
                  ].join(' ')}
                >
                  {failed ? 'failed' : status === 'loading' ? 'loading' : active ? 'ready' : 'bypassed'}
                </span>
                <span className="truncate font-mono-tech text-[8px] uppercase tracking-wider text-[var(--mpc-faint)]">
                  {hosted?.category ?? 'effect'}
                  {ready ? ` · ${hosted?.latencyMs.toFixed(1)} ms` : ''}
                </span>
              </div>
              <div className="mt-0.5 flex items-center gap-2 font-mono-tech text-[8px] text-[var(--mpc-faint)]">
                <span className="truncate">
                  {hosted?.error ??
                    (instrument
                      ? (activeInstrument ? 'active instrument · pads send MIDI 36–99' : 'instrument loaded · set active in the synth rack')
                      : 'external effect insert · separate editor window')}
                </span>
              </div>
              {instrument && ready && onRoutingChange && (
                <div className="mt-1 flex items-center gap-2 font-mono-tech text-[8px] uppercase tracking-wider text-[var(--mpc-faint)]">
                  <label className="flex items-center gap-1" title="Render this instrument alongside the active one">
                    <input
                      type="checkbox"
                      checked={hosted?.receivesMidi === true}
                      onChange={(event) => onRoutingChange(hosted?.midiChannel ?? 0, event.target.checked)}
                      className="h-2.5 w-2.5 accent-[var(--mpc-accent)]"
                    />
                    multi
                  </label>
                  <select
                    value={hosted?.midiChannel ?? 0}
                    onChange={(event) => onRoutingChange(Number(event.target.value), hosted?.receivesMidi === true)}
                    aria-label="MIDI channel"
                    className="rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 text-[8px] normal-case tracking-normal text-[var(--mpc-text)] outline-none focus-ring"
                  >
                    <option value={0}>omni</option>
                    {Array.from({ length: 16 }, (_, index) => (
                      <option key={index + 1} value={index + 1}>{`ch ${index + 1}`}</option>
                    ))}
                  </select>
                </div>
              )}
            </div>
          </div>

          <button
            type="button"
            onClick={onOpenEditor}
            disabled={!ready}
            className="hardware-btn flex w-[92px] shrink-0 flex-col items-center justify-center gap-0.5 rounded-[3px] border-[var(--mpc-console-blue-lo)] bg-[linear-gradient(180deg,var(--mpc-border),var(--mpc-elevated))] text-[var(--mpc-console-blue-hi)] disabled:opacity-30"
          >
            <ExternalLink size={11} />
            <span className="font-mono-tech text-[8px] uppercase tracking-[0.1em]">editor</span>
          </button>
        </div>
      </div>

      <div className="rack-ear rack-ear-right" aria-hidden>
        <span className="hw-screw scale-75" />
        <span className="rack-ear-label">vst</span>
        <span className="hw-screw scale-75" />
      </div>
    </article>
  );
}
