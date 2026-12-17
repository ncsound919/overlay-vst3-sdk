// Trimmed SuperSynth panel kit: the section / readout / meter / action /
// hardware primitives, without the synth-engine dependencies of the original.

import type { ReactNode } from 'react';

// Lifts a #rrggbb accent toward white for text on dark surfaces so kit accents
// such as #ef4444 keep WCAG AA contrast.
export const liftInk = (hex: string, amount = 0.34): string => {
  const m = /^#?([0-9a-f]{6})$/i.exec(hex);
  if (!m) return hex;
  const n = parseInt(m[1], 16);
  const mix = (c: number) => Math.round(c + (255 - c) * amount);
  return `rgb(${mix((n >> 16) & 255)}, ${mix((n >> 8) & 255)}, ${mix(n & 255)})`;
};

export const SynthSection = ({
  title,
  accent,
  right,
  children,
  className = '',
}: {
  title: string;
  accent: string;
  right?: ReactNode;
  children: ReactNode;
  className?: string;
}) => (
  <section
    className={`drumo-section relative flex h-full min-w-0 flex-col gap-1.5 rounded-[4px] border p-2 ${className}`}
    style={{ borderColor: `${accent}38` }}
  >
    <div className="flex min-h-[15px] items-center justify-between gap-2">
      <div className="flex min-w-0 items-center gap-2">
        <span
          className="h-[13px] w-[3px] shrink-0 rounded-[1px]"
          style={{ background: `linear-gradient(180deg, ${liftInk(accent)}, ${accent})` }}
        />
        <h3
          className="font-tech text-[13px] uppercase leading-none tracking-[0.16em]"
          style={{ color: liftInk(accent) }}
        >
          {title}
        </h3>
      </div>
      {right}
    </div>
    {children}
  </section>
);

export const SynthReadout = ({
  label,
  value,
  accent,
  wide,
}: {
  label: string;
  value: string;
  accent: string;
  wide?: boolean;
}) => (
  <div
    className={`rounded-[3px] border px-2 py-1 ${wide ? 'col-span-full' : ''}`}
    style={{
      borderColor: '#232a33',
      background: '#040609',
      boxShadow: `inset 0 0 12px ${accent}0d, inset 0 1px 0 rgba(255,255,255,0.035)`,
    }}
  >
    <div className="font-tech text-[11px] uppercase tracking-[0.14em] text-[#93a0ad]">{label}</div>
    <div className="font-tech text-[12px] tabular-nums leading-tight" style={{ color: accent }}>
      {value}
    </div>
  </div>
);

export const SynthMeter = ({
  value,
  accent,
  label,
  segments = 16,
  className = '',
}: {
  value: number; // 0..1
  accent: string;
  label?: string;
  segments?: number;
  className?: string;
}) => (
  <div className={`flex flex-col gap-1 ${className}`}>
    {label && (
      <span className="font-tech text-[11px] uppercase tracking-[0.18em] text-[#93a0ad]">{label}</span>
    )}
    <div className="flex h-2.5 gap-[2px]">
      {Array.from({ length: segments }, (_, i) => (
        <span
          key={i}
          className="flex-1 rounded-[1px]"
          style={{
            background: i / segments < value ? accent : '#171c22',
            boxShadow: i / segments < value ? `0 0 5px ${accent}88` : 'none',
            opacity: i / segments < value ? 0.95 : 0.7,
          }}
        />
      ))}
    </div>
  </div>
);

export const SynthAction = ({
  children,
  accent,
  onClick,
  primary,
}: {
  children: ReactNode;
  accent: string;
  onClick: () => void;
  primary?: boolean;
}) => (
  <button
    type="button"
    onClick={onClick}
    className="inline-flex items-center gap-1.5 rounded-md border-2 px-3 py-1.5 font-plate text-[11px] font-bold uppercase tracking-wider transition-all hover:brightness-110"
    style={{
      borderColor: primary ? accent : `${accent}55`,
      background: primary ? `${accent}1a` : '#080b0f',
      color: accent,
      boxShadow: primary ? `0 0 12px ${accent}22` : 'none',
    }}
  >
    {children}
  </button>
);

export const HardwareScrew = ({ className = '' }: { className?: string }) => (
  <span
    className={`inline-block h-2 w-2 rounded-full border border-[#59616b] bg-[radial-gradient(circle_at_35%_35%,#9aa3ad,#2b2f35)] shadow-inner ${className}`}
    aria-hidden="true"
  />
);

export const HardwareVent = ({ className = '' }: { className?: string }) => (
  <span
    className={`inline-block h-1.5 w-20 rounded-sm border border-[#2c3138] bg-[#0c0f13] shadow-[inset_0_1px_2px_rgba(0,0,0,0.8)] ${className}`}
    aria-hidden="true"
  />
);
