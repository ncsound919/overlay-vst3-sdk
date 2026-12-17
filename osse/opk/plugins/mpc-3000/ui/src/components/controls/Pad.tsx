import { useCallback, useState } from 'react';
import type { PadState } from '../../types/protocol';

const BANK_COLOR: Record<string, string> = {
  A: 'var(--bank-a)',
  B: 'var(--bank-b)',
  C: 'var(--bank-c)',
  D: 'var(--bank-d)',
  E: 'var(--bank-e)',
  F: 'var(--bank-f)',
  G: 'var(--bank-g)',
  H: 'var(--bank-h)',
};

export function bankColor(pad: number): string {
  return BANK_COLOR['ABCDEFGH'[Math.floor(pad / 16)] ?? 'A'] ?? 'var(--bank-a)';
}

interface PadProps {
  state: PadState;
  label: string;
  detailLabel: string | null;
  detailNoun?: 'slice' | 'note' | 'state';
  selected: boolean;
  muted?: boolean;
  /** Bank identity colour, drawn as the selected pad's ring for quick visual sorting. */
  accent?: string;
  onTrigger: (velocity: number) => void;
  onRelease: () => void;
  onSelect: () => void;
  onSampleDrop?: (path: string, paths?: string[]) => void;
  onContextMenu?: (event: React.MouseEvent<HTMLButtonElement>) => void;
}

/**
 * MPC-style rubber pad. Raised control face, protocol state grammar:
 * idle is neutral, live is amber, mute is luminance + dim text.
 */
export function Pad({ state, label, detailLabel, detailNoun = 'slice', selected, muted = false, accent, onTrigger, onRelease, onSelect, onSampleDrop, onContextMenu }: PadProps) {
  // Backlit pads brighten with how hard they were hit, so the last velocity
  // drives the glow rather than a fixed on/off. The press latch lights the
  // edge immediately on contact — PAD_STATE can arrive a frame later — and the
  // voices keep it lit while a released one-shot rings out.
  const [velocity, setVelocity] = useState(96);
  const [pressed, setPressed] = useState(false);
  const release = useCallback(() => {
    setPressed(false);
    onRelease();
  }, [onRelease]);
  const handlePointerDown = useCallback(
    (event: React.PointerEvent<HTMLButtonElement>) => {
      event.currentTarget.setPointerCapture(event.pointerId);
      const rect = event.currentTarget.getBoundingClientRect();
      const y = (event.clientY - rect.top) / rect.height;
      const velocity = Math.round(127 - y * 87);
      setVelocity(velocity);
      setPressed(true);
      onSelect();
      onTrigger(velocity);
    },
    [onSelect, onTrigger],
  );

  return (
    <button
      type="button"
      aria-label={`${label}${detailLabel ? ` ${detailNoun} ${detailLabel}` : ' empty'}`}
      aria-pressed={pressed || state.active}
      onPointerDown={handlePointerDown}
      onPointerUp={release}
      onPointerCancel={release}
      onPointerLeave={(event) => {
        if (event.buttons === 0) return;
        release();
      }}
      onContextMenu={(event) => {
        if (!onContextMenu) return;
        event.preventDefault();
        onContextMenu(event);
      }}
      onDragOver={(event) => {
        if (!onSampleDrop) return;
        const types = event.dataTransfer.types;
        if (types.includes('application/x-mpc-sample-path') || types.includes('application/x-mpc-sample-paths') || types.includes('text/plain')) {
          event.preventDefault();
          event.dataTransfer.dropEffect = 'copy';
        }
      }}
      onDrop={(event) => {
        if (!onSampleDrop) return;
        const multi = event.dataTransfer.getData('application/x-mpc-sample-paths');
        let paths: string[] | undefined;
        if (multi) {
          try { const parsed = JSON.parse(multi); if (Array.isArray(parsed)) paths = parsed.filter((p): p is string => typeof p === 'string' && p.length > 0); } catch { /* ignore */ }
        }
        const path = event.dataTransfer.getData('application/x-mpc-sample-path') || event.dataTransfer.getData('text/plain');
        if (!path && !(paths && paths.length > 0)) return;
        event.preventDefault();
        onSampleDrop(path || paths![0], paths);
      }}
      className={[
        'mpc-pad flex h-full min-h-[50px] w-full select-none flex-col items-center justify-center overflow-hidden rounded-[7px]',
        'focus-visible:outline-none',
        selected ? 'is-selected' : '',
        pressed || state.active ? 'is-active' : '',
        muted ? 'is-muted' : '',
      ].join(' ')}
      // The face itself (rubber grain, dome, seams, live glow) lives in CSS so the
      // texture stays put while the state only changes its tint.
      style={{
        ['--pad-edge' as any]: accent
          ? `color-mix(in srgb, ${accent} 58%, transparent)`
          : 'var(--line-strong)',
      }}
    >
      {/* Backlight through the rubber: edge-weighted, because the LED sits
          under the pad and the light escapes at the rim. */}
      <span
        aria-hidden
        className="mpc-pad-backlight"
        style={{
          ['--pad-glow' as any]: accent ?? 'var(--a)',
          ['--pad-vel' as any]: pressed || state.active || state.voices > 0 ? Math.min(1, velocity / 127) : 0,
        }}
      />

      {/* Silkscreened pad number, bottom-left like the printed pad legend. */}
      <span className="mpc-pad-label">{label}</span>
      <span
        className={[
          'mpc-pad-detail font-mono-tech',
          muted ? 'text-[var(--t-dim)]' : state.active || selected ? 'text-[var(--a-hot)]' : 'text-[var(--t-white)]',
        ].join(' ')}
      >
        {detailLabel ?? '\u2014'}
      </span>
      {state.voices > 0 && (
        <span className="mpc-pad-voices font-mono-tech">
          {state.voices}v
        </span>
      )}
    </button>
  );
}
