// Inspector — session facts, port-in blend, taste profile, dev mode
// AGPL-3.0-or-later

import { useState } from "react";
import type { SessionSnapshot } from "selfsynth-ui-protocol";

export interface InspectorProps {
  snapshot: SessionSnapshot | null;
  onPortIn: (id: string, ratio: number) => void;
  onImportReference: () => void;
  onRequestSnapshot: () => void;
  onProto: (message: string) => void;
}

const TASTE_LABELS: Array<[keyof NonNullable<SessionSnapshot["taste"]>, string]> = [
  ["harmonicColour", "Harmonic colour"],
  ["rootMotion", "Root motion"],
  ["chordDensity", "Chord density"],
  ["keyLift", "Key lift"],
  ["swing", "Swing"],
  ["brightness", "Brightness"],
  ["width", "Width"],
  ["temperature", "Temperature"],
];

function Fact({ label, value }: { label: string; value: string }) {
  return (
    <div className="ss-kv-row">
      <span className="ss-kv-key">{label}</span>
      <span className="ss-mono ss-kv-value">{value}</span>
    </div>
  );
}

export function Inspector({
  snapshot,
  onPortIn,
  onImportReference,
  onRequestSnapshot,
  onProto,
}: InspectorProps) {
  const [source, setSource] = useState("#018");
  const [ratio, setRatio] = useState(35);
  const [devMode, setDevMode] = useState(false);

  const taste = snapshot?.taste;

  return (
    <div className="ss-inspector" data-testid="session-panel">
      <section>
        <div className="ss-section-head">
          <span className="ss-eyebrow">Session</span>
          <button type="button" className="ss-link" onClick={onRequestSnapshot}>
            Refresh
          </button>
        </div>
        <div className="ss-kv">
          <Fact label="Session" value={snapshot?.sessionId ?? "—"} />
          <Fact label="Seed" value={snapshot ? String(snapshot.seed) : "—"} />
          <Fact label="State" value={snapshot?.state ?? "—"} />
          <Fact label="Bar" value={snapshot ? String(snapshot.bar) : "—"} />
          <Fact label="Key" value={snapshot?.key ?? "—"} />
          <Fact label="BPM" value={snapshot ? String(snapshot.bpm) : "—"} />
        </div>
      </section>

      <section>
        <div className="ss-section-head">
          <span className="ss-eyebrow">Port-in blend</span>
          <span className="ss-mono ss-section-value">{ratio}%</span>
        </div>
        <div className="ss-portin">
          <div className="ss-portin-row">
            <select
              className="ss-select"
              value={source}
              aria-label="Port-in source session"
              onChange={(event) => setSource(event.target.value)}
            >
              {(snapshot?.sessionIds ?? []).map((id) => (
                <option key={id} value={id}>
                  {id}
                </option>
              ))}
            </select>
            <input
              className="ss-fader"
              type="range"
              min={0}
              max={100}
              step={1}
              value={ratio}
              aria-label="Port-in blend"
              onChange={(event) => setRatio(Number(event.target.value))}
            />
          </div>
          <button
            type="button"
            className="ss-btn"
            data-testid="portin-apply"
            onClick={() => onPortIn(source, ratio / 100)}
          >
            Apply blend
          </button>
          <p className="ss-note">
            Interpolates this session's taste towards another log entry. Your
            saved progressions are never overwritten.
          </p>
        </div>
      </section>

      <section>
        <div className="ss-section-head">
          <span className="ss-eyebrow">References</span>
        </div>
        <div className="ss-portin">
          <button
            type="button"
            className="ss-btn"
            data-testid="import-reference"
            onClick={onImportReference}
          >
            Import reference…
          </button>
          <p className="ss-note">
            Analyses a WAV and moves this session's taste towards it. Only
            features are kept — the audio itself is never stored.
          </p>
        </div>
      </section>

      <section>
        <div className="ss-section-head">
          <span className="ss-eyebrow">Taste profile</span>
          <span className="ss-mono ss-section-value">
            {snapshot?.profileEntries.length ?? 0} kept
          </span>
        </div>
        <div className="ss-taste">
          {TASTE_LABELS.map(([key, label]) => {
            const value = taste ? taste[key] : 0;
            return (
              <div className="ss-taste-row" key={key}>
                <span className="ss-taste-label">{label}</span>
                <div className="ss-taste-track">
                  <div
                    className="ss-taste-fill"
                    style={{ transform: `scaleX(${Math.max(0, Math.min(1, value))})` }}
                  />
                </div>
                <span className="ss-mono ss-taste-value">{Math.round(value * 100)}</span>
              </div>
            );
          })}
        </div>
      </section>

      <section>
        <div className="ss-section-head">
          <span className="ss-eyebrow">Dev mode</span>
          <button
            type="button"
            className={`ss-mini${devMode ? " is-on" : ""}`}
            aria-pressed={devMode}
            onClick={() => {
              setDevMode((on) => !on);
              onProto(
                devMode
                  ? "Dev mode closed"
                  : "Dev mode preview — harness and engine editors land in Phase 10",
              );
            }}
          >
            {devMode ? "On" : "Off"}
          </button>
        </div>
        {devMode && (
          <div className="ss-dev">
            <Fact label="Engine" value="parts=5 · voices 24" />
            <Fact label="Harness" value="universal · Δ0" />
            <Fact label="Protocol" value="v1 · JSON" />
            <button
              type="button"
              className="ss-btn"
              onClick={() => onProto("Provenance inspector is a Phase 10 stream")}
            >
              Provenance…
            </button>
          </div>
        )}
      </section>
    </div>
  );
}
