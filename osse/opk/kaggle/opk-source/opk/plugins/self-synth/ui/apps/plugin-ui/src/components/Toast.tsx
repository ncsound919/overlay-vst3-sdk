// Toast — transient honest feedback — AGPL-3.0-or-later

export interface ToastProps {
  message: string | null;
}

export function Toast({ message }: ToastProps) {
  return (
    <div className={`ss-toast${message ? " is-visible" : ""}`} role="status" aria-live="polite" data-testid="toast">
      {message ?? ""}
    </div>
  );
}
