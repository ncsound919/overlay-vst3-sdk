import type { MouseEvent } from "react";
import * as Juce from "../opkBridge";
import { useRelayState } from "../juceHooks";
import { useMidiMenu } from "../MidiLearn";

// Protocol switch: 34x18 track, 12px thumb, amber when on, aria role=switch.
// `pill` renders the same state as a compact 24px text toggle for tight rails.
export function Switch({
  id,
  label,
  variant = "track",
}: {
  id: string;
  label?: string;
  variant?: "track" | "pill";
}) {
  const state = useRelayState(Juce.getToggleState(id));
  const openMidiMenu = useMidiMenu();
  const name = state.properties.name as string;
  const on = state.getValue() as boolean;
  const shown = label ?? name;

  const onContext = (e: MouseEvent) => {
    e.preventDefault();
    openMidiMenu(id, e.clientX, e.clientY);
  };

  if (variant === "pill") {
    return (
      <button
        type="button"
        role="switch"
        aria-checked={on}
        aria-label={name}
        title={name}
        className={on ? "pill-toggle on" : "pill-toggle"}
        onClick={() => state.setValue(!on)}
        onContextMenu={onContext}
      >
        {shown}
      </button>
    );
  }

  return (
    <span className="switch-field" onContextMenu={onContext}>
      <button
        type="button"
        role="switch"
        aria-checked={on}
        aria-label={name}
        title={name}
        className="switch"
        onClick={() => state.setValue(!on)}
      >
        <span className="switch-thumb" />
      </button>
      <span className="switch-label">{shown}</span>
    </span>
  );
}
