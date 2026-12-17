import { useEngineState } from '../../state/store';

/**
 * Shown when the host and the UI disagree about the wire format.
 *
 * There is deliberately no dismiss button. A mismatched pair keeps producing
 * values that mean something else, and hiding the warning is exactly how a
 * version skew turns into a long debugging session. Fixing it means rebuilding
 * the plugin (or restarting the UI) until both halves agree.
 */
export function ProtocolMismatchBanner() {
  const mismatch = useEngineState((s) => s.protocolMismatch);
  if (!mismatch) return null;

  return (
    <div
      role="alert"
      className="flex shrink-0 flex-wrap items-center gap-x-3 gap-y-1 border-b border-[rgba(255,90,74,0.4)] bg-[rgba(255,90,74,0.1)] px-[18px] py-1.5"
    >
      <span aria-hidden className="led on-red !h-1.5 !w-1.5" />
      <span className="silkscreen text-[10px] text-[var(--mpc-danger)]">protocol mismatch</span>
      <span className="font-mono-tech text-[11px] text-[var(--mpc-text)] tnum">
        ui {mismatch.expected} · engine {mismatch.received}
      </span>
      <span className="min-w-0 flex-1 truncate font-mono-tech text-[11px] text-[var(--mpc-muted)]">
        Rebuild the plugin or restart the UI so both halves speak the same protocol.
      </span>
    </div>
  );
}
