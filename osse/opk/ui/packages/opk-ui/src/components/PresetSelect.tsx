// Program (preset) selector. The adapter owns the program list and the host
// parameter resync, so the widget only forwards the chosen index.
import { send } from '../bridge';
import { usePrograms } from '../pluginState';

export function PresetSelect() {
  const { programs, program } = usePrograms();
  if (programs.length === 0) return null;

  return (
    <label className="preset-select">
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
  );
}
