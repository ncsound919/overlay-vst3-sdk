// Per-parameter MIDI CC automation editor (the Modi "automation panel").
//
// The plugin owns the mappings; this widget is a thin view over the plugin
// state payload { automation: { [paramId]: { cc, min, max, slew } }, learning }
// and forwards edits as `action` messages:
//   automation.set   id=<param>;cc=<n>;min=<0..1>;max=<0..1>;slew=<ms>
//   automation.learn <param id>   (the next incoming CC binds to it)
//   automation.clear <param id>
import { useEffect, useState } from 'react';
import { send, type ParamInfo } from '../bridge';
import { usePluginState } from '../pluginState';

interface Mapping {
  cc: number;
  min: number;
  max: number;
  slew: number;
}

const DEFAULT_MAPPING: Mapping = { cc: -1, min: 0, max: 1, slew: 0 };

function asMappings(value: unknown): Record<string, Mapping> {
  if (!value || typeof value !== 'object') return {};
  const out: Record<string, Mapping> = {};
  for (const [id, raw] of Object.entries(value as Record<string, unknown>)) {
    if (!raw || typeof raw !== 'object') continue;
    const entry = raw as Record<string, unknown>;
    out[id] = {
      cc: Number(entry.cc ?? -1),
      min: Number(entry.min ?? 0),
      max: Number(entry.max ?? 1),
      slew: Number(entry.slew ?? 0),
    };
  }
  return out;
}

function payloadFor(id: string, mapping: Mapping): string {
  return `id=${id};cc=${mapping.cc};min=${mapping.min};max=${mapping.max};slew=${mapping.slew}`;
}

export function AutomationPanel({ params }: { params: Record<string, ParamInfo> }) {
  const pluginState = usePluginState();
  const automation = asMappings(pluginState.automation);
  const learning = typeof pluginState.learning === 'string' ? pluginState.learning : null;

  const [selected, setSelected] = useState('');
  const [armed, setArmed] = useState<string | null>(null);

  // No async push tells us the CC arrived; the indicator times out.
  useEffect(() => {
    if (!armed) return;
    const timer = setTimeout(() => setArmed(null), 5000);
    return () => clearTimeout(timer);
  }, [armed]);

  const ids = Object.keys(params).sort((a, b) => params[a].name.localeCompare(params[b].name));
  const entries = Object.entries(automation).sort(([a], [b]) =>
    (params[a]?.name ?? a).localeCompare(params[b]?.name ?? b),
  );

  const update = (id: string, patch: Partial<Mapping>) => {
    const next = { ...(automation[id] ?? DEFAULT_MAPPING), ...patch };
    send({ type: 'action', id: 'automation.set', payload: payloadFor(id, next) });
  };

  const learn = () => {
    if (!selected) return;
    send({ type: 'action', id: 'automation.learn', payload: selected });
    setArmed(selected);
  };

  const learningName = learning ? (params[learning]?.name ?? learning) : null;
  const armedName = armed ? (params[armed]?.name ?? armed) : null;

  return (
    <div className="automation">
      <div className="automation-learn">
        <select
          value={selected}
          aria-label="Parameter to map"
          onChange={(event) => setSelected(event.target.value)}
        >
          <option value="">Map a controller…</option>
          {ids.map((id) => (
            <option key={id} value={id}>
              {params[id].name}
            </option>
          ))}
        </select>
        <button type="button" disabled={!selected} onClick={learn}>
          Learn
        </button>
        {(learningName ?? armedName) && (
          <span className="automation-armed">
            Waiting for CC · {learningName ?? armedName}
          </span>
        )}
      </div>

      {entries.length === 0 ? (
        <p className="automation-empty">
          No CC mappings. Arm Learn, then move a controller.
        </p>
      ) : (
        <table className="automation-table">
          <thead>
            <tr>
              <th>Parameter</th>
              <th>CC</th>
              <th>Live</th>
              <th>Min</th>
              <th>Max</th>
              <th>Slew ms</th>
              <th />
            </tr>
          </thead>
          <tbody>
            {entries.map(([id, mapping]) => (
              <tr key={id}>
                <td className="automation-name">{params[id]?.name ?? id}</td>
                <td>
                  <input
                    type="number"
                    min={-1}
                    max={127}
                    step={1}
                    value={mapping.cc}
                    aria-label={`${id} CC`}
                    onChange={(event) =>
                      update(id, { cc: Math.max(-1, Math.min(127, Number(event.target.value))) })
                    }
                  />
                </td>
                <td
                  className="automation-live"
                  title="Current parameter value as its CC equivalent (0-127)"
                >
                  {params[id] ? Math.round(params[id].normalized * 127) : '\u2013'}
                </td>
                <td>
                  <input
                    type="number"
                    min={0}
                    max={1}
                    step={0.01}
                    value={mapping.min}
                    aria-label={`${id} min`}
                    onChange={(event) => update(id, { min: Number(event.target.value) })}
                  />
                </td>
                <td>
                  <input
                    type="number"
                    min={0}
                    max={1}
                    step={0.01}
                    value={mapping.max}
                    aria-label={`${id} max`}
                    onChange={(event) => update(id, { max: Number(event.target.value) })}
                  />
                </td>
                <td>
                  <input
                    type="number"
                    min={0}
                    max={2000}
                    step={10}
                    value={mapping.slew}
                    aria-label={`${id} slew`}
                    onChange={(event) => update(id, { slew: Number(event.target.value) })}
                  />
                </td>
                <td>
                  <button
                    type="button"
                    onClick={() => send({ type: 'action', id: 'automation.clear', payload: id })}
                  >
                    Clear
                  </button>
                </td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </div>
  );
}
