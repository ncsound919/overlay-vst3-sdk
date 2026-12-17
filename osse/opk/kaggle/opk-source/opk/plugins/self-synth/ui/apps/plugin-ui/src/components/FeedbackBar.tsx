// FeedbackBar — five feedback buttons + Keep — AGPL-3.0-or-later

export type FeedbackButton = "mix" | "vibe" | "chords" | "bop" | "feel";

export interface FeedbackBarProps {
  pressed: Partial<Record<FeedbackButton, boolean>>;
  onFeedback: (button: FeedbackButton) => void;
  onKeep: () => void;
  kept: boolean;
}

const BUTTONS: Array<{ id: FeedbackButton; label: string }> = [
  { id: "mix", label: "Mix" },
  { id: "vibe", label: "Vibe" },
  { id: "chords", label: "Chords" },
  { id: "bop", label: "Bop" },
  { id: "feel", label: "Feel" },
];

export function FeedbackBar({ pressed, onFeedback, onKeep, kept }: FeedbackBarProps) {
  return (
    <section className="ss-feedback" aria-label="Feedback">
      <div className="ss-feedback-buttons">
        {BUTTONS.map((button) => (
          <button
            key={button.id}
            type="button"
            className={`ss-fb${pressed[button.id] ? " is-pressed" : ""}`}
            aria-pressed={Boolean(pressed[button.id])}
            data-testid={`feedback-${button.id}`}
            onClick={() => onFeedback(button.id)}
          >
            <span className="ss-led" data-state={pressed[button.id] ? "live" : "off"} />
            {button.label}
          </button>
        ))}
      </div>

      <button
        type="button"
        className={`ss-keep${kept ? " is-kept" : ""}`}
        onClick={onKeep}
        aria-pressed={kept}
        data-testid="keep-btn"
      >
        {kept ? "Kept" : "Keep"}
      </button>
    </section>
  );
}
