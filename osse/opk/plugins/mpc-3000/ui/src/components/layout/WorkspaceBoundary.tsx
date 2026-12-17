import { Component, type ErrorInfo, type ReactNode } from 'react';

/**
 * Keeps one broken workspace from blanking the whole editor.
 *
 * A render throw inside a lazily imported workspace used to unmount the app.
 * Inside the embedded WebView2 there are no devtools and no way back, so that
 * failure was unrecoverable mid-session. This boundary sits inside the workspace
 * bed, which means the transport, rail, readouts and status bar all survive.
 *
 * The parent keys it on the workspace id, so switching screens clears a previous
 * failure without any reset bookkeeping here.
 *
 * Retry re-renders the children, which fixes a transient render throw. It cannot
 * rescue a lazy chunk whose import promise already rejected — React caches that
 * rejection and never calls the loader again — which is why the fallback also
 * offers a full reload.
 */
export interface WorkspaceBoundaryProps {
  workspace: string;
  children: ReactNode;
}

interface WorkspaceBoundaryState {
  error: Error | null;
}

export class WorkspaceBoundary extends Component<WorkspaceBoundaryProps, WorkspaceBoundaryState> {
  state: WorkspaceBoundaryState = { error: null };

  static getDerivedStateFromError(error: Error): WorkspaceBoundaryState {
    return { error };
  }

  componentDidCatch(error: Error, info: ErrorInfo): void {
    // The fallback is the user-facing report; this keeps the component stack
    // reachable from a dev build or a console-attached webview.
    console.error(`[workspace:${this.props.workspace}]`, error, info.componentStack);
  }

  private retry = (): void => {
    this.setState({ error: null });
  };

  private reload = (): void => {
    window.location.reload();
  };

  render(): ReactNode {
    const { error } = this.state;
    if (!error) return this.props.children;

    return (
      <div role="alert" className="flex h-full items-center justify-center p-4">
        <div className="instrument-panel w-full max-w-[460px] rounded-lg p-4">
          <div className="flex items-baseline justify-between gap-2">
            <span className="silkscreen text-[11px] text-[var(--mpc-danger)]">
              workspace failed to render
            </span>
            <span className="font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-faint)]">
              {this.props.workspace}
            </span>
          </div>
          <p className="mt-2 break-words font-mono-tech text-[11px] leading-snug text-[var(--mpc-muted)]">
            {error.message || 'Unknown error'}
          </p>
          <div className="mt-3 flex gap-2">
            <button
              type="button"
              onClick={this.retry}
              className="hardware-btn rounded px-3 py-1.5 text-[11px] font-medium text-[var(--mpc-text)]"
            >
              Retry
            </button>
            <button
              type="button"
              onClick={this.reload}
              className="hardware-btn rounded px-3 py-1.5 text-[11px] text-[var(--mpc-muted)]"
              title="Reload the whole editor. Needed when a screen failed while loading."
            >
              Reload UI
            </button>
          </div>
        </div>
      </div>
    );
  }
}
