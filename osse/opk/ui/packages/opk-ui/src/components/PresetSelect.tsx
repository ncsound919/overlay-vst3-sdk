// Program (preset) selector plus user preset files. The adapter owns the
// program list, the host parameter resync and the preset files, so the widget
// only forwards the chosen index or the load/save action.
import { send } from '../bridge';
import { usePrograms } from '../pluginState';

export function PresetSelect() {
  const { programs, program } = usePrograms();

  return (
    <div className="preset-select">
      {programs.length > 0 && (
        <label className="preset-program">
          <span className="preset-select-label">Preset</span>
          <select
            value={program}
            onChange={(event) =>
              send({ type: 'action', id: 'program.set', payload: event.target.value })
            }
          >
            {programs.map((name, index) => (
              <option key={index} value={index}>
                {name || `Program ${index + 1}`}
              </option>
            ))}
          </select>
        </label>
      )}
      <button
        type="button"
        className="preset-action"
        onClick={() => send({ type: 'action', id: 'preset.load', file: true })}
      >
        Load
      </button>
      <button
        type="button"
        className="preset-action"
        onClick={() => send({ type: 'action', id: 'preset.save', file: true })}
      >
        Save
      </button>
    </div>
  );
}
