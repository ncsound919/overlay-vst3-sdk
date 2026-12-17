import { useState, type ReactNode } from 'react';
import { ChevronDown } from 'lucide-react';

interface PanelProps {
  title?: string;
  children: ReactNode;
  className?: string;
  bodyClassName?: string;
  /** When true the header becomes a toggle that hides the body. Saves vertical space. */
  collapsible?: boolean;
  /** Initial open state for collapsible panels. */
  defaultOpen?: boolean;
  /** Controlled open state (pairs with onToggle). */
  open?: boolean;
  onToggle?: (next: boolean) => void;
}

export function Panel({
  title,
  children,
  className = '',
  bodyClassName = '',
  collapsible = false,
  defaultOpen = true,
  open: controlledOpen,
  onToggle,
}: PanelProps) {
  const [uncontrolledOpen, setUncontrolledOpen] = useState(defaultOpen);
  const open = controlledOpen ?? uncontrolledOpen;
  const setOpen = (next: boolean) => {
    if (controlledOpen === undefined) setUncontrolledOpen(next);
    onToggle?.(next);
  };
  const canCollapse = collapsible && !!title;
  return (
    <section className={['instrument-panel rounded-lg p-3', className].join(' ').trim()}>
      <span aria-hidden className="hw-screw pointer-events-none absolute left-2 top-2 opacity-45" />
      <span aria-hidden className="hw-screw pointer-events-none absolute right-2 top-2 opacity-45" />
      {title && (
        canCollapse ? (
          <button
            type="button"
            aria-expanded={open}
            onClick={() => setOpen(!open)}
            title={open ? `Collapse ${title}` : `Expand ${title}`}
            className="mb-2.5 flex w-full items-center gap-2 rounded pl-4 pr-4 text-left focus-ring"
          >
            <span aria-hidden className="h-1.5 w-1.5 rounded-full bg-[var(--mpc-accent)]/70 shadow-[0_0_6px_rgba(232,163,61,0.35)]" />
            <h2 className="silkscreen text-[11px] text-[var(--mpc-faint)]">{title}</h2>
            <div className="etched-line flex-1" />
            <ChevronDown
              size={13}
              aria-hidden
              className={['shrink-0 text-[var(--mpc-faint)] transition-transform', open ? '' : '-rotate-90'].join(' ')}
            />
          </button>
        ) : (
          <div className="mb-2.5 flex items-center gap-2 pl-4 pr-4">
            <span aria-hidden className="h-1.5 w-1.5 rounded-full bg-[var(--mpc-accent)]/70 shadow-[0_0_6px_rgba(232,163,61,0.35)]" />
            <h2 className="silkscreen text-[11px] text-[var(--mpc-faint)]">{title}</h2>
            <div className="etched-line flex-1" />
          </div>
        )
      )}
      {(!canCollapse || open) && <div className={bodyClassName}>{children}</div>}
    </section>
  );
}

export function PanelRow({ label, value, mono }: { label: string; value: string; mono?: boolean }) {
  return (
    <div className="flex items-baseline justify-between gap-2">
      <span className="text-[11px] text-[var(--mpc-faint)]">{label}</span>
      <span
        className={['truncate text-[12px] text-[var(--mpc-muted)]', mono ? 'font-mono-tech tnum' : ''].join(' ')}
        title={value}
      >
        {value}
      </span>
    </div>
  );
}
