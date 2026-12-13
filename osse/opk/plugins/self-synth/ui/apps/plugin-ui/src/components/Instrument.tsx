// Instrument — centre column: patch header, macros, visualiser, bars, feedback
// AGPL-3.0-or-later

import type { MutableRefObject } from "react";
import type {
  ChordSnapshot,
  FeelSettings,
  MacroName,
  SynthEngine,
  VisualFrame,
} from "selfsynth-ui-protocol";
import type { PatchInfo } from "../data/demo";
import { FeedbackBar, type FeedbackButton } from "./FeedbackBar";
import { MacroKnob } from "./MacroKnob";
import { ProgressionGrid } from "./ProgressionGrid";
import { Visualizer } from "./Visualizer";

export interface InstrumentProps {
  patch: PatchInfo;
  chords: ChordSnapshot[];
  bars: number;
  playingBar: number;
  selectedBar: number;
  pinnedBars: number[];
  macros: Record<MacroName, number>;
  feel: FeelSettings;
  engine: SynthEngine;
  frameRef: MutableRefObject<VisualFrame | null>;
  live: boolean;
  pressed: Partial<Record<FeedbackButton, boolean>>;
  kept: boolean;
  onMacro: (name: MacroName, value: number) => void;
  onFeel: (patch: Partial<FeelSettings>) => void;
  onEngine: (engine: SynthEngine) => void;
  onSelectBar: (bar: number) => void;
  onPinBar: (bar: number) => void;
  onRegenerateBar: (bar: number) => void;
  onFeedback: (button: FeedbackButton) => void;
  onKeep: () => void;
}

function Meta({ label, value }: { label: string; value: string }) {
  return (
    <div className="ss-hed-meta-item">
      <span className="ss-eyebrow">{label}</span>
      <span className="ss-mono ss-hed-meta-value">{value}</span>
    </div>
  );
}

export function Instrument({
  patch,
  chords,
  bars,
  playingBar,
  selectedBar,
  pinnedBars,
  macros,
  feel,
  engine,
  frameRef,
  live,
  pressed,
  kept,
  onMacro,
  onFeel,
  onEngine,
  onSelectBar,
  onPinBar,
  onRegenerateBar,
  onFeedback,
  onKeep,
}: InstrumentProps) {
  return (
    <section className="ss-instrument" aria-label="Instrument">
      <header className="ss-hed">
        <div className="ss-hed-left">
          <span className="ss-eyebrow">Patch · {patch.bank}</span>
          <h1 className="ss-patch-title">{patch.name}</h1>
        </div>
        <div className="ss-hed-meta">
          <Meta label="Pack" value={patch.pack} />
          <Meta label="Key" value={patch.key} />
          <Meta label="Tempo" value={`${patch.bpm} BPM`} />
          <Meta label="Bars" value={String(patch.bars)} />
        </div>
      </header>

      <div className="ss-macros">
        <div className="ss-macros-head">
          <span className="ss-eyebrow">Macros</span>
          <span className="ss-mono ss-macros-hint">style tilt · engine bus</span>
        </div>
        <div className="ss-macro-row">
          <MacroKnob
            label="Brightness"
            sublabel="Cutoff"
            value={macros.brightness}
            onChange={(value) => onMacro("brightness", value)}
          />
          <MacroKnob
            label="Width"
            sublabel="Unison"
            value={macros.width}
            onChange={(value) => onMacro("width", value)}
          />
          <MacroKnob
            label="Character"
            sublabel="Drive"
            value={macros.character}
            onChange={(value) => onMacro("character", value)}
          />
          <MacroKnob
            label="Space"
            sublabel="Reverb"
            value={macros.space}
            onChange={(value) => onMacro("space", value)}
          />
        </div>
      </div>

      <div className="ss-feel">
        <div className="ss-macros-head">
          <span className="ss-eyebrow">Engine</span>
          <span className="ss-mono ss-macros-hint">native · dexed FM · helm WT</span>
        </div>
        <div className="ss-strip-flags">
          {(
            [
              { id: "native", label: "Native" },
              { id: "dexed", label: "Dexed FM" },
              { id: "helm", label: "Helm WT" },
            ] as const
          ).map((option) => (
            <button
              key={option.id}
              type="button"
              className={`ss-chip${engine === option.id ? " is-on" : ""}`}
              aria-pressed={engine === option.id}
              onClick={() => onEngine(option.id)}
            >
              {option.label}
            </button>
          ))}
        </div>
      </div>

      <div className="ss-feel">
        <div className="ss-macros-head">
          <span className="ss-eyebrow">Feel</span>
          <span className="ss-mono ss-macros-hint">shuffle · backbeat · nudge</span>
        </div>
        <div className="ss-strip-grid">
          <label className="ss-strip-field">
            <span>Nudge drums · {feel.nudgeMs.toFixed(0)} ms</span>
            <input
              className="ss-pan"
              type="range"
              min={0}
              max={40}
              value={feel.nudgeMs}
              aria-label="Drum nudge in milliseconds"
              onChange={(event) => onFeel({ nudgeMs: Number(event.target.value) })}
            />
          </label>
          <div className="ss-strip-field">
            <span>Groove</span>
            <div className="ss-strip-flags">
              <button
                type="button"
                className={`ss-chip${feel.swing > 0.45 ? " is-on" : ""}`}
                aria-pressed={feel.swing > 0.45}
                title="Delays off-beat eighths to step 4/8/12/16 (75 % shuffle)"
                onClick={() => onFeel({ swing: feel.swing > 0.45 ? 0 : 0.75 })}
              >
                Shuffle
              </button>
              <button
                type="button"
                className={`ss-chip${feel.push ? " is-on" : ""}`}
                aria-pressed={feel.push}
                onClick={() => onFeel({ push: !feel.push })}
              >
                Push
              </button>
              <button
                type="button"
                className={`ss-chip${feel.laidBack ? " is-on" : ""}`}
                aria-pressed={feel.laidBack}
                onClick={() => onFeel({ laidBack: !feel.laidBack })}
              >
                Laid-back
              </button>
            </div>
          </div>
        </div>
      </div>

      <Visualizer frameRef={frameRef} live={live} />

      <ProgressionGrid
        chords={chords}
        bars={bars}
        playingBar={playingBar}
        selectedBar={selectedBar}
        pinnedBars={pinnedBars}
        onSelect={onSelectBar}
        onPin={onPinBar}
        onRegenerate={onRegenerateBar}
      />

      <FeedbackBar pressed={pressed} onFeedback={onFeedback} onKeep={onKeep} kept={kept} />
    </section>
  );
}
