// Mixer — per-part channels, sends, master strip and meters — AGPL-3.0-or-later
//
// Meter animation is a rAF loop writing transforms straight into the DOM, so
// 30 Hz peaks never trigger a React render. The strip controls are plain
// controlled inputs: a move dispatches once and the host echoes the state back.

import { useEffect, useRef } from "react";
import type { ChangeEvent, MutableRefObject } from "react";
import type {
  DrumSlot,
  MasterStripSettings,
  MixerSnapshot,
  PartId,
  VisualFrame,
} from "selfsynth-ui-protocol";

export interface MixerProps {
  mixer: MixerSnapshot;
  visualRef: MutableRefObject<VisualFrame | null>;
  onGain: (part: PartId, value: number) => void;
  onPan: (part: PartId, value: number) => void;
  onMute: (part: PartId) => void;
  onSolo: (part: PartId) => void;
  onSound: (part: PartId, id: string) => void;
  onMaster: (value: number) => void;
  onDelaySend: (part: PartId, value: number) => void;
  onStrip: (patch: Partial<MasterStripSettings>) => void;
  onAudition: (part: PartId) => void;
  onUploadOneShot: (drum: DrumSlot, file: File) => void;
}

const KIT_SLOTS: { slot: DrumSlot; label: string }[] = [
  { slot: "kick", label: "Kick" },
  { slot: "snare", label: "Snare" },
  { slot: "hat", label: "Hat" },
  { slot: "clap", label: "Clap" },
];

function panLabel(pan: number): string {
  if (Math.abs(pan) < 0.03) {
    return "C";
  }
  return `${pan < 0 ? "L" : "R"}${Math.round(Math.abs(pan) * 100)}`;
}

function gainLabel(gain: number): string {
  if (gain <= 0.002) {
    return "−∞";
  }
  return `${(20 * Math.log10(gain)).toFixed(1)}`;
}

function dbLabel(value: number): string {
  return `${value > 0 ? "+" : ""}${value.toFixed(1)}`;
}

export function Mixer({
  mixer,
  visualRef,
  onGain,
  onPan,
  onMute,
  onSolo,
  onSound,
  onMaster,
  onDelaySend,
  onStrip,
  onAudition,
  onUploadOneShot,
}: MixerProps) {
  const meters = useRef<Array<HTMLDivElement | null>>([]);
  const masterMeter = useRef<HTMLDivElement | null>(null);
  const soloActive = mixer.tracks.some((track) => track.soloed);
  const strip = mixer.masterStrip;

  useEffect(() => {
    const levels = new Array<number>(mixer.tracks.length).fill(0);
    let masterLevel = 0;
    let raf = 0;

    const tick = () => {
      const frame = visualRef.current;
      const peaks = frame?.partPeaks ?? [];
      for (let index = 0; index < mixer.tracks.length; index += 1) {
        const target = peaks[index] ?? 0;
        levels[index] = target > levels[index] ? target : levels[index] * 0.9;
        const element = meters.current[index];
        if (element) {
          element.style.transform = `scaleX(${Math.min(1, levels[index] * 2.1)})`;
        }
      }
      const targetMaster = frame?.peak ?? 0;
      masterLevel = targetMaster > masterLevel ? targetMaster : masterLevel * 0.92;
      if (masterMeter.current) {
        masterMeter.current.style.transform = `scaleX(${Math.min(1, masterLevel * 1.7)})`;
      }
      raf = requestAnimationFrame(tick);
    };

    raf = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(raf);
  }, [mixer.tracks.length, visualRef]);

  return (
    <div className="ss-mixer" data-testid="mixer">
      <div className="ss-mixer-master">
        <div className="ss-mixer-master-row">
          <span className="ss-eyebrow">Master</span>
          <span className="ss-mono ss-mixer-value">{gainLabel(mixer.masterGain)} dB</span>
        </div>
        <input
          className="ss-fader"
          type="range"
          min={0}
          max={1.5}
          step={0.01}
          value={mixer.masterGain}
          aria-label="Master level"
          onChange={(event: ChangeEvent<HTMLInputElement>) =>
            onMaster(Number(event.target.value))
          }
        />
        <div className="ss-meter ss-meter-master">
          <div className="ss-meter-fill is-master" ref={masterMeter} />
        </div>

        <div className="ss-strip">
          <div className="ss-strip-head">
            <span className="ss-eyebrow">Strip</span>
            <div className="ss-strip-flags">
              <button
                type="button"
                className={`ss-chip${strip.eqEnabled ? " is-on" : ""}`}
                aria-pressed={strip.eqEnabled}
                onClick={() => onStrip({ eqEnabled: !strip.eqEnabled })}
              >
                EQ
              </button>
              <button
                type="button"
                className={`ss-chip${strip.compEnabled ? " is-on" : ""}`}
                aria-pressed={strip.compEnabled}
                onClick={() => onStrip({ compEnabled: !strip.compEnabled })}
              >
                Glue
              </button>
              <button
                type="button"
                className={`ss-chip${strip.limiterEnabled ? " is-on" : ""}`}
                aria-pressed={strip.limiterEnabled}
                onClick={() => onStrip({ limiterEnabled: !strip.limiterEnabled })}
              >
                Ceiling
              </button>
            </div>
          </div>

          <div className="ss-strip-grid">
            <label className="ss-strip-field">
              <span>Low · {dbLabel(strip.lowDb)}</span>
              <input
                className="ss-pan"
                type="range"
                min={-12}
                max={12}
                step={0.5}
                value={strip.lowDb}
                aria-label="Low shelf"
                onChange={(event: ChangeEvent<HTMLInputElement>) =>
                  onStrip({ lowDb: Number(event.target.value) })
                }
              />
            </label>
            <label className="ss-strip-field">
              <span>Mid · {dbLabel(strip.midDb)}</span>
              <input
                className="ss-pan"
                type="range"
                min={-12}
                max={12}
                step={0.5}
                value={strip.midDb}
                aria-label="Mid presence"
                onChange={(event: ChangeEvent<HTMLInputElement>) =>
                  onStrip({ midDb: Number(event.target.value) })
                }
              />
            </label>
            <label className="ss-strip-field">
              <span>High · {dbLabel(strip.highDb)}</span>
              <input
                className="ss-pan"
                type="range"
                min={-12}
                max={12}
                step={0.5}
                value={strip.highDb}
                aria-label="High shelf"
                onChange={(event: ChangeEvent<HTMLInputElement>) =>
                  onStrip({ highDb: Number(event.target.value) })
                }
              />
            </label>
          </div>

          <div className="ss-strip-grid">
            <label className="ss-strip-field">
              <span>Thresh · {strip.thresholdDb.toFixed(0)}</span>
              <input
                className="ss-pan"
                type="range"
                min={-40}
                max={0}
                step={1}
                value={strip.thresholdDb}
                aria-label="Glue threshold"
                onChange={(event: ChangeEvent<HTMLInputElement>) =>
                  onStrip({ thresholdDb: Number(event.target.value) })
                }
              />
            </label>
            <label className="ss-strip-field">
              <span>Ratio · {strip.ratio.toFixed(1)}:1</span>
              <input
                className="ss-pan"
                type="range"
                min={1}
                max={10}
                step={0.5}
                value={strip.ratio}
                aria-label="Glue ratio"
                onChange={(event: ChangeEvent<HTMLInputElement>) =>
                  onStrip({ ratio: Number(event.target.value) })
                }
              />
            </label>
            <label className="ss-strip-field">
              <span>Ceiling · {strip.ceilingDb.toFixed(1)}</span>
              <input
                className="ss-pan"
                type="range"
                min={-12}
                max={0}
                step={0.5}
                value={strip.ceilingDb}
                aria-label="Limiter ceiling"
                onChange={(event: ChangeEvent<HTMLInputElement>) =>
                  onStrip({ ceilingDb: Number(event.target.value) })
                }
              />
            </label>
          </div>

          <div className="ss-strip-readout">
            <span className="ss-mono">
              GR {strip.reductionDb.toFixed(1)} dB
            </span>
            <span className="ss-mono">
              LIM {strip.limiterReductionDb.toFixed(1)} dB
            </span>
            <span className="ss-mono ss-strip-peak">
              peak {gainLabel(mixer.masterPeak)} dB
            </span>
          </div>
        </div>
      </div>

      <ul className="ss-tracks">
        {mixer.tracks.map((track, index) => {
          const dimmed = track.muted || (soloActive && !track.soloed);
          return (
            <li key={track.id} className={`ss-track${dimmed ? " is-dimmed" : ""}`} data-testid={`track-${track.id}`}>
              <div className="ss-track-top">
                <span className="ss-track-name">{track.name}</span>
                <select
                  className="ss-select"
                  value={track.soundId}
                  aria-label={`${track.name} sound`}
                  onChange={(event: ChangeEvent<HTMLSelectElement>) =>
                    onSound(track.id, event.target.value)
                  }
                >
                  {track.sounds.map((sound) => (
                    <option key={sound.id} value={sound.id}>
                      {sound.label}
                    </option>
                  ))}
                </select>
                <div className="ss-track-flags">
                  <button
                    type="button"
                    className="ss-mini"
                    aria-label={`Audition ${track.name}`}
                    title="Audition this sound"
                    onClick={() => onAudition(track.id)}
                  >
                    ▶
                  </button>
                  <button
                    type="button"
                    className={`ss-mini${track.muted ? " is-danger" : ""}`}
                    aria-pressed={track.muted}
                    aria-label={`Mute ${track.name}`}
                    onClick={() => onMute(track.id)}
                  >
                    M
                  </button>
                  <button
                    type="button"
                    className={`ss-mini${track.soloed ? " is-on" : ""}`}
                    aria-pressed={track.soloed}
                    aria-label={`Solo ${track.name}`}
                    onClick={() => onSolo(track.id)}
                  >
                    S
                  </button>
                </div>
              </div>

              <div className="ss-track-controls">
                <input
                  className="ss-fader"
                  type="range"
                  min={0}
                  max={1.5}
                  step={0.01}
                  value={track.gain}
                  aria-label={`${track.name} level`}
                  onChange={(event: ChangeEvent<HTMLInputElement>) =>
                    onGain(track.id, Number(event.target.value))
                  }
                />
                <span className="ss-mono ss-mixer-value">{gainLabel(track.gain)}</span>
                <div className="ss-meter">
                  <div
                    className="ss-meter-fill"
                    ref={(element) => {
                      meters.current[index] = element;
                    }}
                  />
                </div>
              </div>

              <div className="ss-track-pan">
                <span className="ss-mono ss-pan-label">{panLabel(track.pan)}</span>
                <input
                  className="ss-pan"
                  type="range"
                  min={-1}
                  max={1}
                  step={0.01}
                  value={track.pan}
                  aria-label={`${track.name} pan`}
                  onChange={(event: ChangeEvent<HTMLInputElement>) =>
                    onPan(track.id, Number(event.target.value))
                  }
                />
              </div>

              {track.id === "drums" ? (
                <div className="ss-kit-row">
                  {KIT_SLOTS.map(({ slot, label }) => (
                    <label key={slot} className="ss-chip ss-upload">
                      {label}
                      <input
                        type="file"
                        accept=".wav,audio/wav"
                        aria-label={`Load ${label} one-shot`}
                        onChange={(event) => {
                          const file = event.target.files?.[0];
                          if (file) {
                            onUploadOneShot(slot, file);
                          }
                          event.currentTarget.value = "";
                        }}
                      />
                    </label>
                  ))}
                </div>
              ) : null}

              {track.id === "bass" ? (
                <div className="ss-kit-row">
                  <label className="ss-chip ss-upload">
                    Load WAV
                    <input
                      type="file"
                      accept=".wav,audio/wav"
                      aria-label="Load Bass one-shot sample"
                      onChange={(event) => {
                        const file = event.target.files?.[0];
                        if (file) {
                          onUploadOneShot("bass" as any, file);
                        }
                        event.currentTarget.value = "";
                      }}
                    />
                  </label>
                </div>
              ) : null}

              <div className="ss-track-send">
                <span className="ss-send-label">DLY</span>
                <input
                  className="ss-pan"
                  type="range"
                  min={0}
                  max={1}
                  step={0.01}
                  value={track.delaySend}
                  aria-label={`${track.name} delay send`}
                  onChange={(event: ChangeEvent<HTMLInputElement>) =>
                    onDelaySend(track.id, Number(event.target.value))
                  }
                />
                <span className="ss-mono ss-pan-label">
                  {Math.round(track.delaySend * 100)}
                </span>
              </div>
            </li>
          );
        })}
      </ul>

      <p className="ss-mixer-hint">
        Swap any single sound without touching the rest of the mix; ▶ auditions
        it. DLY feeds the shared delay return. On the drum strip, the kit buttons
        load WAV one-shots into that slot. Every control is one atomic store —
        the engine resolves them at block boundaries.
      </p>
    </div>
  );
}
