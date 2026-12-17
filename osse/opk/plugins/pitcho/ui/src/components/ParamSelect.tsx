import * as Juce from "../opkBridge";
import { useRelayState } from "../juceHooks";
import { useMidiMenu } from "../MidiLearn";

// Long choice lists (scales, note names) use a select instead of a segmented.
export function ParamSelect({ id, inline = false }: { id: string; inline?: boolean }) {
  const state = useRelayState(Juce.getComboBoxState(id));
  const openMidiMenu = useMidiMenu();

  return (
    <label
      className={inline ? "select-field select-inline" : "select-field"}
      onContextMenu={(e) => {
        e.preventDefault();
        openMidiMenu(id, e.clientX, e.clientY);
      }}
    >
      <span className="select-label">{state.properties.name}</span>
      <select
        className="select"
        title={state.properties.name}
        value={state.getChoiceIndex()}
        onChange={(e) => state.setChoiceIndex(parseInt(e.currentTarget.value, 10))}
      >
        {(state.properties.choices as string[]).map((choice, i) => (
          <option key={i} value={i}>
            {choice}
          </option>
        ))}
      </select>
    </label>
  );
}
