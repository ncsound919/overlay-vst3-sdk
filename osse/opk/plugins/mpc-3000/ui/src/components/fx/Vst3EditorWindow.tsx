import { useEffect } from 'react';
import { X } from 'lucide-react';
import type { HostedPluginState } from '../../types/protocol';

export function Vst3EditorWindow({
  hosted,
  onClose,
}: {
  hosted: HostedPluginState;
  onClose: () => void;
}) {
  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape') onClose();
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [onClose]);

  return (
    <div
      className="fixed inset-0 z-[60] grid place-items-center bg-black/65 p-6"
      role="dialog"
      aria-modal="true"
      aria-label={`${hosted.name} editor`}
      onPointerDown={(event) => {
        if (event.target === event.currentTarget) onClose();
      }}
    >
      <div className="instrument-panel w-full max-w-2xl overflow-hidden rounded-xl p-3">
        <div className="mb-2 flex items-center gap-3">
          <span className="nameplate rounded px-2 py-1 font-mono-tech text-[11px] tracking-[0.08em] text-[var(--mpc-console-blue-hi)]">
            VST3 EDITOR
          </span>
          <div className="min-w-0">
            <div className="truncate text-[13px] font-semibold text-[var(--mpc-text)]">{hosted.name}</div>
            <div className="truncate font-mono-tech text-[11px] text-[var(--mpc-faint)]">
              {hosted.vendor} · {hosted.category} · {hosted.latencyMs.toFixed(1)} ms
            </div>
          </div>
          <button
            type="button"
            onClick={onClose}
            aria-label="Close plugin editor"
            autoFocus
            className="hardware-btn ml-auto grid h-8 w-8 place-items-center rounded-md text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
          >
            <X size={14} />
          </button>
        </div>

        <div className="instrument-panel-inset relative overflow-hidden rounded-lg p-3">
          <div className="mb-2 flex items-center justify-between">
            <span className="silkscreen text-[11px] text-[var(--mpc-faint)]">native editor preview</span>
            <span className="rounded border border-[var(--mpc-console-blue-lo)] bg-[var(--mpc-elevated)] px-1.5 py-0.5 font-mono-tech text-[11px] uppercase tracking-[0.1em] text-[var(--mpc-console-blue-hi)]">
              {hosted.status}
            </span>
          </div>

          <div
            className="relative h-40 overflow-hidden rounded-md border border-black/50"
            style={{
              background:
                'radial-gradient(120% 90% at 50% 0%, rgba(90,140,210,0.12), transparent 62%), linear-gradient(180deg,var(--mpc-panel),var(--mpc-bg))',
              boxShadow: 'inset 0 0 40px rgba(40,80,130,0.18)',
            }}
          >
            <div className="absolute inset-x-4 top-3 flex justify-between font-mono-tech text-[11px] text-[var(--mpc-console-slate)]">
              <span>INPUT</span>
              <span>VST3 · 64-BIT</span>
              <span>OUTPUT</span>
            </div>
            <svg viewBox="0 0 600 120" className="absolute inset-x-4 bottom-4 h-20 w-[calc(100%-2rem)]" aria-hidden>
              <defs>
                <linearGradient id="vst-editor-fill" x1="0" y1="0" x2="0" y2="1">
                  <stop offset="0%" stopColor="rgba(141,183,242,0.28)" />
                  <stop offset="100%" stopColor="rgba(141,183,242,0)" />
                </linearGradient>
              </defs>
              <path
                d="M0 60 C40 16, 70 16, 110 60 S180 104, 220 60 S290 16, 330 60 S400 104, 440 60 S510 16, 550 60 S590 90, 600 60 L600 120 L0 120 Z"
                fill="url(#vst-editor-fill)"
              />
              <path
                d="M0 60 C40 16, 70 16, 110 60 S180 104, 220 60 S290 16, 330 60 S400 104, 440 60 S510 16, 550 60 S590 90, 600 60"
                fill="none"
                stroke="var(--mpc-console-blue-hi)"
                strokeWidth="1.5"
                opacity="0.8"
              />
            </svg>
            <span className="absolute left-4 top-1/2 -translate-y-1/2 font-mono-tech text-[11px] uppercase tracking-[0.18em] text-[var(--mpc-console-blue-lo)]">
              mock window
            </span>
          </div>

          <p className="mt-2 text-[12px] leading-relaxed text-[var(--mpc-faint)]">
            The browser mock shows a preview here. In the native JUCE build the VST3&apos;s own editor opens in a
            floating window and its state is saved with the MPC program.
          </p>
        </div>
      </div>
    </div>
  );
}
