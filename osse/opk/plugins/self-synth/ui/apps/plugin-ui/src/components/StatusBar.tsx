// StatusBar — link state, engine facts, shortcuts — AGPL-3.0-or-later

export interface StatusBarProps {
  linked: boolean;
  connected: boolean;
  isPaused: boolean;
}

export function StatusBar({ linked, connected, isPaused }: StatusBarProps) {
  const linkLabel = linked ? (connected ? "Bridge live" : "Bridge waiting") : "No bridge";

  return (
    <footer className="ss-statusbar" data-testid="status-bar">
      <div className="ss-status-group">
        <span className="ss-led" data-state={linked ? "live" : "off"} />
        <span>{linkLabel}</span>
        <span className="ss-status-sep" aria-hidden />
        {/* Only a snapshot from the host proves the engine is running; an
         * unlinked editor is idle, whatever the pause button says. */}
        <span>{!connected ? "Idle" : isPaused ? "Paused" : "Running"}</span>
      </div>

      <div className="ss-status-group">
        <span>Local only</span>
        <span className="ss-status-sep" aria-hidden />
        <kbd className="ss-kbd">Space</kbd>
        <span>pause</span>
        <kbd className="ss-kbd">N</kbd>
        <span>next</span>
        <kbd className="ss-kbd">1–8</kbd>
        <span>bars</span>
      </div>
    </footer>
  );
}
