import { PARAM_BY_ID, denormalise } from '../../types/protocol';
import { useEngineState } from '../../state/store';
import { ParamFader, ParamVFader } from '../controls/Fader';
import type { FxModuleSpec } from './rackModules';

function useParamReal(id: string): number {
  const spec = PARAM_BY_ID[id];
  const norm = useEngineState((s) => s.params[id] ?? 0);
  return spec ? denormalise(spec, norm) : 0;
}

function compactHz(value: number): string {
  if (value >= 1000) return `${(value / 1000).toFixed(1)}k`;
  return String(Math.round(value));
}

function MotifFrame({ label, children }: { label: string; children: React.ReactNode }) {
  return (
    <div className="flex w-11 shrink-0 flex-col items-center justify-between self-stretch rounded-[2px] border border-black/45 bg-[var(--mpc-bg)] px-1 py-0.5 shadow-[inset_0_1px_2px_rgba(0,0,0,0.7),0_1px_0_rgba(255,255,255,0.03)]">
      {children}
      <span className="silkscreen text-[7px] text-[var(--mpc-faint)]">{label}</span>
    </div>
  );
}

function FaderRow({ ids }: { ids: string[] }) {
  return (
    <div className="flex min-w-0 flex-1 items-start gap-1.5">
      {ids.map((id) => (
        <div key={id} className="min-w-0 flex-1">
          <ParamFader id={id} compact />
        </div>
      ))}
    </div>
  );
}

function VuMotif({ level, label = 'VU' }: { level: number; label?: string }) {
  const angle = -68 + Math.min(1, Math.max(0, level)) * 136;
  return (
    <MotifFrame label={label}>
      <svg viewBox="0 0 48 28" className="h-6 w-10" aria-hidden>
        <path d="M6 24 A18 18 0 0 1 42 24" fill="none" stroke="var(--mpc-console-metal)" strokeWidth="1.5" />
        {[-60, -30, 0, 30, 60].map((tick) => {
          const rad = ((tick - 90) * Math.PI) / 180;
          return (
            <line
              key={tick}
              x1={24 + Math.cos(rad) * 15}
              y1={24 + Math.sin(rad) * 15}
              x2={24 + Math.cos(rad) * 18}
              y2={24 + Math.sin(rad) * 18}
              stroke={tick > 30 ? 'var(--mpc-danger)' : 'var(--mpc-faint)'}
              strokeWidth="1"
            />
          );
        })}
        <line
          x1="24"
          y1="24"
          x2="24"
          y2="9"
          stroke="var(--mpc-console-amber-hi)"
          strokeWidth="1.5"
          strokeLinecap="round"
          transform={`rotate(${angle} 24 24)`}
          style={{ filter: 'drop-shadow(0 0 2px rgba(232,163,61,0.5))' }}
        />
        <circle cx="24" cy="24" r="2" fill="var(--mpc-border)" stroke="var(--mpc-faint)" strokeWidth="0.8" />
      </svg>
    </MotifFrame>
  );
}

function LedMotif({ level, label = 'LED' }: { level: number; label?: string }) {
  const lit = Math.round(Math.min(1, Math.max(0, level)) * 7);
  return (
    <MotifFrame label={label}>
      <div className="flex h-6 flex-col-reverse justify-center gap-[2px]">
        {Array.from({ length: 7 }, (_, index) => {
          const on = index < lit;
          const colour = index > 5 ? 'var(--mpc-danger)' : index > 3 ? 'var(--mpc-warn)' : 'var(--mpc-ok)';
          return (
            <span
              key={index}
              className="h-[2px] w-7 rounded-[1px]"
              style={{
                backgroundColor: on ? colour : 'rgba(255,255,255,0.07)',
                boxShadow: on ? `0 0 4px ${colour}` : undefined,
              }}
            />
          );
        })}
      </div>
    </MotifFrame>
  );
}

function SegMotif({ value, unit, label }: { value: string; unit: string; label: string }) {
  return (
    <MotifFrame label={label}>
      <div className="flex h-6 flex-col items-center justify-center rounded-[1px] bg-[var(--mpc-bg)] px-1 shadow-[inset_0_0_8px_rgba(64,255,160,0.08)]">
        <span className="font-mono-tech text-[13px] leading-none text-[var(--mpc-ok)] [text-shadow:0_0_5px_rgba(126,240,176,0.5)] tnum">
          {value}
        </span>
        <span className="font-mono-tech text-[6px] uppercase leading-none tracking-wider text-[var(--mpc-console-blue-lo)]">{unit}</span>
      </div>
    </MotifFrame>
  );
}

function WaveMotif({ label = 'LFO' }: { label?: string }) {
  return (
    <MotifFrame label={label}>
      <svg viewBox="0 0 48 22" className="h-6 w-10" aria-hidden>
        <path
          d="M2 11 C8 2, 12 2, 18 11 S28 20, 34 11 S42 4, 46 9"
          fill="none"
          stroke="var(--mpc-console-blue-hi)"
          strokeWidth="1.3"
          strokeLinecap="round"
          style={{ filter: 'drop-shadow(0 0 2px rgba(127,212,232,0.45))' }}
        />
        <line x1="2" y1="11" x2="46" y2="11" stroke="rgba(255,255,255,0.08)" strokeWidth="0.7" />
      </svg>
    </MotifFrame>
  );
}

function TubeMotif({ drive }: { drive: number }) {
  const glow = 0.35 + Math.min(1, Math.max(0, drive / 100)) * 0.65;
  return (
    <MotifFrame label="TUBE">
      <div className="flex h-6 items-center justify-center">
        <div
          className="relative h-6 w-4 rounded-full border border-black/50"
          style={{
            background: `radial-gradient(ellipse at 50% 60%, rgba(255,154,66,${glow}) 0%, rgba(196,76,28,${glow * 0.7}) 45%, var(--mpc-console-ink) 100%)`,
            boxShadow: `inset 0 0 8px rgba(255,140,60,${glow * 0.7}), 0 0 8px rgba(255,120,40,${glow * 0.35})`,
          }}
        >
          <span className="absolute inset-x-[3px] top-[3px] h-[2px] rounded-full bg-white/25" />
        </div>
      </div>
    </MotifFrame>
  );
}

function PlateMotif({ decay }: { decay: number }) {
  return (
    <MotifFrame label={`${decay.toFixed(1)}s`}>
      <div
        className="h-6 w-9 rounded-[1px] border border-black/50"
        style={{
          backgroundImage:
            "url(\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='10' height='5'%3E%3Crect width='10' height='1' y='1' fill='%23000000' fill-opacity='0.55'/%3E%3Crect width='10' height='1' fill='%23ffffff' fill-opacity='0.045'/%3E%3C/svg%3E\")",
          backgroundSize: '10px 5px',
          backgroundColor: 'var(--mpc-elevated)',
          boxShadow: 'inset 0 1px 3px rgba(0,0,0,0.6)',
        }}
      />
    </MotifFrame>
  );
}

function FreqMotif({ cutoff }: { cutoff: number }) {
  const norm = Math.min(1, Math.max(0, (Math.log10(Math.max(20, cutoff)) - Math.log10(20)) / (Math.log10(18000) - Math.log10(20))));
  return (
    <MotifFrame label="Hz">
      <div className="relative h-6 w-10">
        <div className="absolute inset-x-0 bottom-1 h-1 rounded-full bg-[var(--mpc-bg)] shadow-[inset_0_1px_2px_rgba(0,0,0,0.7)]" />
        {[0, 0.25, 0.5, 0.75, 1].map((tick) => (
          <span
            key={tick}
            className="absolute bottom-1 h-2 w-px bg-white/15"
            style={{ left: `${tick * 100}%` }}
          />
        ))}
        <span
          className="absolute bottom-[3px] h-3 w-1 -translate-x-1/2 rounded-[1px] bg-[var(--mpc-accent)]"
          style={{ left: `${norm * 100}%`, boxShadow: '0 0 5px rgba(232,163,61,0.6)' }}
        />
        <span className="absolute inset-x-0 top-0 flex justify-between font-mono-tech text-[6px] text-[var(--mpc-faint)]">
          <span>20</span>
          <span>1k</span>
          <span>18k</span>
        </span>
      </div>
    </MotifFrame>
  );
}

function BitMotif({ bits }: { bits: number }) {
  return (
    <MotifFrame label="WORD">
      <div className="flex h-6 items-baseline gap-0.5">
        <span className="font-mono-tech text-[14px] leading-none text-[var(--mpc-ok)] [text-shadow:0_0_5px_rgba(126,240,176,0.5)] tnum">
          {Math.round(bits)}
        </span>
        <span className="font-mono-tech text-[6px] uppercase text-[var(--mpc-console-blue-lo)]">bit</span>
      </div>
    </MotifFrame>
  );
}

export function FxFace({ spec, level }: { spec: FxModuleSpec; level: number }) {
  const delayTime = useParamReal('fx.delay.time');
  const filterCutoff = useParamReal('fx.filter.cutoff');
  const reverbDecay = useParamReal('fx.reverb.decay');
  const crushBits = useParamReal('fx.crush.bits');
  const satDrive = useParamReal('fx.sat.drive');

  switch (spec.type) {
    case 'comp':
      return (
        <div className="flex items-stretch gap-2">
          <VuMotif level={level} label="gain" />
          <FaderRow ids={spec.params} />
        </div>
      );
    case 'eq':
      return (
        <div className="flex items-stretch gap-2">
          <div className="flex w-10 shrink-0 flex-col items-center justify-end gap-0.5 pb-1">
            <span className="font-mono-tech text-[7px] text-[var(--mpc-faint)]">+12</span>
            <div className="relative w-6 flex-1">
              <div className="absolute left-1/2 top-0 h-full w-px -translate-x-1/2 bg-white/10" />
              <div className="absolute left-0 top-1/2 h-px w-full bg-white/20" />
            </div>
            <span className="font-mono-tech text-[7px] text-[var(--mpc-faint)]">-12</span>
            <span className="silkscreen text-[7px] text-[var(--mpc-faint)]">dB</span>
          </div>
          <div className="flex flex-1 items-start justify-around gap-1">
            {spec.params.map((id) => (
              <ParamVFader key={id} id={id} />
            ))}
          </div>
        </div>
      );
    case 'delay':
      return (
        <div className="flex items-stretch gap-2">
          <SegMotif value={String(Math.round(delayTime))} unit="ms" label="time" />
          <FaderRow ids={spec.params} />
        </div>
      );
    case 'sat':
      return (
        <div className="flex items-stretch gap-2">
          <TubeMotif drive={satDrive} />
          <FaderRow ids={spec.params} />
        </div>
      );
    case 'limiter':
      return (
        <div className="flex items-stretch gap-2">
          <LedMotif level={level} label="gr" />
          <FaderRow ids={spec.params} />
        </div>
      );
    case 'chorus':
      return (
        <div className="flex items-stretch gap-2">
          <WaveMotif label="lfo" />
          <FaderRow ids={spec.params} />
        </div>
      );
    case 'phaser':
      return (
        <div className="flex items-stretch gap-2">
          <WaveMotif label="sweep" />
          <FaderRow ids={spec.params} />
        </div>
      );
    case 'reverb':
      return (
        <div className="flex items-stretch gap-2">
          <PlateMotif decay={reverbDecay} />
          <FaderRow ids={spec.params} />
        </div>
      );
    case 'filter':
      return (
        <div className="flex items-stretch gap-2">
          <FreqMotif cutoff={filterCutoff} />
          <FaderRow ids={spec.params} />
        </div>
      );
    case 'crush':
      return (
        <div className="flex items-stretch gap-2">
          <BitMotif bits={crushBits} />
          <FaderRow ids={spec.params} />
        </div>
      );
    default:
      return <FaderRow ids={spec.params} />;
  }
}
