import { useEffect, useMemo, useState } from 'react';
import { X } from 'lucide-react';
import { Knob } from '../controls/Knob';
import { engineActions } from '../../hooks/useEngine';
import { useEngineState } from '../../state/store';
import type { Vst3ParamInfo } from '../../types/protocol';

function formatVst3Value(param: Vst3ParamInfo, value: number): string {
  if (param.text && param.text.length > 0) return param.text;
  const steps = param.numSteps ?? 0;
  if (param.isDiscrete && steps > 1) return String(Math.round(value * (steps - 1)) + 1);
  return `${Math.round(value * 100)}%`;
}

function Vst3ParamKnob({ instanceId, param }: { instanceId: string; param: Vst3ParamInfo }) {
  const [value, setValue] = useState(param.value ?? 0);

  useEffect(() => {
    setValue(param.value ?? 0);
  }, [param.value, param.id]);

  return (
    <Knob
      label={param.name}
      norm={value}
      display={formatVst3Value(param, value)}
      size={38}
      onChange={(next) => {
        setValue(next);
        engineActions.setVst3Param(instanceId, param.id, next);
      }}
    />
  );
}

/**
 * Parameter surface for the internal sample-processing VST3s (VE-1 / Custom
 * Tape). It keeps the editor inside the plugin; the native editor remains an
 * explicit secondary action.
 */
export function SampleFxControls({ instanceId, onClose }: { instanceId: string; onClose?: () => void }) {
  const params = useEngineState((s) => s.vst3Params[instanceId]);
  const [loaded, setLoaded] = useState(false);

  // A different hosted instance starts from the loading state: `loaded`
  // belongs to the instance whose params are on screen, so switching must
  // request the new instance instead of staying stuck on "loaded".
  useEffect(() => {
    setLoaded(false);
  }, [instanceId]);

  useEffect(() => {
    if (loaded) return;
    engineActions.requestVst3Params(instanceId);
    // One request plus two short retries. Polling forever kept a big hosted
    // synth enumerating its whole parameter list on the message thread every
    // 1.5 s, which stalled the console while the Synths screen was open.
    const retries = [900, 2600].map((delay) =>
      window.setTimeout(() => engineActions.requestVst3Params(instanceId), delay),
    );
    return () => retries.forEach((timer) => window.clearTimeout(timer));
  }, [instanceId, loaded]);

  useEffect(() => {
    if (params && params.length > 0) setLoaded(true);
  }, [params]);

  const visible = useMemo(
    () => [...(params ?? [])].sort((a, b) => (b.rank ?? 0) - (a.rank ?? 0)).slice(0, 48),
    [params],
  );

  const groups = useMemo(() => {
    const map = new Map<string, Vst3ParamInfo[]>();
    for (const param of visible) {
      const group = (param.category && param.category.trim()) || 'Parameters';
      const list = map.get(group);
      if (list) list.push(param);
      else map.set(group, [param]);
    }
    return [...map.entries()];
  }, [visible]);

  if (!loaded || visible.length === 0) {
    return (
      <div className="instrument-panel-inset mt-2 rounded-md px-2 py-2 font-mono-tech text-[10px] text-[var(--t-low)]">
        <div className="flex items-center gap-2">
          <span className="flex-1">loading plugin parameters…</span>
          {onClose && (
            <button
              type="button"
              onClick={onClose}
              aria-label="Close plugin controls"
              className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--t-low)] hover:text-[var(--t-hi)]"
            >
              <X size={11} />
            </button>
          )}
        </div>
      </div>
    );
  }

  return (
    <div className="instrument-panel-inset mt-2 rounded-md p-2">
      <div className="mb-1.5 flex items-center gap-2">
        <span className="silkscreen text-[9px] text-[var(--t-low)]">plugin controls</span>
        <span className="etched-line flex-1" />
        <span className="font-mono-tech text-[9px] text-[var(--t-low)] tnum">
          {params && params.length > visible.length ? `top ${visible.length}/${params.length}` : visible.length}
        </span>
        {onClose && (
          <button
            type="button"
            onClick={onClose}
            aria-label="Close plugin controls"
            className="hardware-btn grid h-5 w-5 place-items-center rounded text-[var(--t-low)] hover:text-[var(--t-hi)]"
          >
            <X size={11} />
          </button>
        )}
      </div>
      <div className="max-h-[148px] space-y-2 overflow-y-auto pr-0.5">
        {groups.map(([group, items]) => (
          <section key={group}>
            <div className="mb-1 flex items-center gap-2">
              <span className="silkscreen truncate text-[9px] text-[var(--t-low)]" title={group}>{group}</span>
              <span className="etched-line flex-1" />
              <span className="font-mono-tech text-[9px] text-[var(--t-dim)] tnum">{items.length}</span>
            </div>
            <div className="grid grid-cols-4 gap-x-1 gap-y-1">
              {items.map((param) => (
                <Vst3ParamKnob key={param.id} instanceId={instanceId} param={param} />
              ))}
            </div>
          </section>
        ))}
      </div>
    </div>
  );
}
