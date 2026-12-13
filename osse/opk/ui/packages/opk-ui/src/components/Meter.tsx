import { useRef } from 'react';
import { useMeter, useMeterInfo } from '../meters';

export function Meter({ id }: { id: string }) {
  const value = useMeter(id);
  const descriptor = useMeterInfo(id);

  const min = descriptor?.min ?? -60;
  const max = descriptor?.max ?? 0;
  const label = descriptor?.name ?? id;
  const finite = Number.isFinite(value);
  const clamped = Math.min(max, Math.max(min, finite ? value : min));
  const normalised = (clamped - min) / (max - min || 1);

  // Peak hold: jumps to the level, decays 1.2 dB per 30 Hz frame.
  const hold = useRef(min);
  hold.current = Math.max(hold.current - 1.2, clamped, min);
  const holdNormalised = (hold.current - min) / (max - min || 1);

  // Clip latch: 0 dBFS for 1.5 s, cleared by later frames.
  const clipUntil = useRef(0);
  if (finite && value >= 0) clipUntil.current = Date.now() + 1500;
  const clipped = Date.now() < clipUntil.current;

  const hue = 140 - normalised * 140;

  return (
    <div
      className="meter"
      role="meter"
      aria-label={label}
      aria-valuemin={min}
      aria-valuemax={max}
      aria-valuenow={finite ? value : min}
      aria-valuetext={finite ? `${value.toFixed(1)} dB` : 'silence'}
    >
      <span className="meter-name">{label}</span>
      <div className="meter-track">
        <div
          className="meter-fill"
          style={{ height: `${normalised * 100}%`, background: `hsl(${hue} 85% 55%)` }}
        />
        <div className="meter-peak" style={{ bottom: `${holdNormalised * 100}%` }} />
        <span className={`meter-clip${clipped ? ' is-on' : ''}`} />
      </div>
      <span className="meter-value">{finite ? `${value.toFixed(1)} dB` : '-\u221e'}</span>
    </div>
  );
}
