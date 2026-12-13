// ProgressionGrid — the editing surface — AGPL-3.0-or-later
//
// The playing bar is cyan-topped, the selected bar gold-bordered, pinned bars
// carry a PIN chip. Clicking selects; the pin button locks a bar.

import type { ChordSnapshot } from "selfsynth-ui-protocol";

export interface ProgressionGridProps {
  chords: ChordSnapshot[];
  bars: number;
  playingBar: number;
  selectedBar: number;
  pinnedBars: number[];
  onSelect: (bar: number) => void;
  onPin: (bar: number) => void;
  onRegenerate: (bar: number) => void;
}

const QUALITY_LABEL: Record<string, string> = {
  "": "",
  maj: "",
  min: "m",
  m: "m",
  "7": "7",
  maj7: "maj7",
  m7: "m7",
  "7sus4": "7sus4",
  dim: "dim",
  aug: "aug",
  "6": "6",
  m6: "m6",
  "9": "9",
  m9: "m9",
};

export function chordLabel(chord: ChordSnapshot): string {
  return `${chord.root}${QUALITY_LABEL[chord.quality] ?? chord.quality}`;
}

export function ProgressionGrid({
  chords,
  bars,
  playingBar,
  selectedBar,
  pinnedBars,
  onSelect,
  onPin,
  onRegenerate,
}: ProgressionGridProps) {
  const slots = Math.max(bars, chords.length, 1);

  return (
    <section className="ss-grid-block" aria-label="Progression" data-testid="progression-grid">
      <div className="ss-grid-head">
        <span className="ss-eyebrow">Progression · {slots} bars</span>
        <div className="ss-grid-actions">
          <span className="ss-mono ss-grid-hint">1–8 select</span>
          <button
            type="button"
            className="ss-link"
            onClick={() => onRegenerate(selectedBar)}
            aria-label={`Regenerate bar ${selectedBar}`}
            data-testid="regenerate-bar"
          >
            Regenerate bar {selectedBar}
          </button>
        </div>
      </div>
      <div className="ss-grid" style={{ gridTemplateColumns: `repeat(${slots}, minmax(0, 1fr))` }}>
        {Array.from({ length: slots }, (_, index) => {
          const chord = chords.find((entry) => entry.bar === index);
          const isPlaying = playingBar === index + 1;
          const isSelected = selectedBar === index + 1;
          const isPinned = pinnedBars.includes(index + 1);

          const classes = [
            "ss-bar",
            isPlaying ? "is-playing" : "",
            isSelected ? "is-selected" : "",
            isPinned ? "is-pinned" : "",
            chord ? "" : "is-empty",
          ]
            .filter(Boolean)
            .join(" ");

          return (
            <div key={index} className={classes} data-testid={`bar-${index + 1}`} data-playing={isPlaying} data-selected={isSelected} data-pinned={isPinned}>
              <button
                type="button"
                className="ss-bar-main"
                onClick={() => onSelect(index + 1)}
                aria-pressed={isSelected}
                aria-label={`Bar ${index + 1}${chord ? `, ${chordLabel(chord)}` : ", empty"}`}
              >
                <span className="ss-mono ss-bar-index">{String(index + 1).padStart(2, "0")}</span>
                <span className="ss-bar-chord">{chord ? chordLabel(chord) : "—"}</span>
              </button>
              <button
                type="button"
                className="ss-bar-pin"
                data-testid={`pin-bar-${index + 1}`}
                aria-label={`${isPinned ? "Unpin" : "Pin"} bar ${index + 1}`}
                aria-pressed={isPinned}
                onClick={() => onPin(index + 1)}
              >
                {isPinned ? "◆" : "◇"}
              </button>
            </div>
          );
        })}
      </div>
    </section>
  );
}
