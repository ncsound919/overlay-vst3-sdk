import { send, type ParamInfo } from '../bridge';
import { formatValue } from '../lib/format';
import type { WidgetSize } from '../surface';
import { EditableValue } from './EditableValue';

const KEYS = new Set([
  'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight',
  'PageUp', 'PageDown', 'Home', 'End',
]);

export function Fader({ param, size = 'md' }: { param: ParamInfo; size?: WidgetSize }) {
  const begin = () => send({ type: 'param.begin', id: param.id });
  const end = () => send({ type: 'param.end', id: param.id });
  const set = (value: number) => send({ type: 'param.set', id: param.id, value });

  const reset = () => {
    const range = param.max - param.min;
    begin();
    set(range > 0 ? (param.default - param.min) / range : 0);
    end();
  };

  return (
    <label className={`fader fader-${size}`}>
      <span className="fader-name">{param.name}</span>
      <input
        className="fader-input"
        type="range"
        min={0}
        max={1}
        step={0.001}
        value={param.normalized}
        aria-label={param.name}
        aria-valuetext={formatValue(param)}
        onPointerDown={(event) => {
          event.currentTarget.setPointerCapture(event.pointerId);
          begin();
        }}
        onPointerUp={end}
        onPointerCancel={end}
        onKeyDown={(event) => {
          if (KEYS.has(event.key)) begin();
        }}
        onKeyUp={(event) => {
          if (KEYS.has(event.key)) end();
        }}
        onBlur={end}
        onDoubleClick={reset}
        onChange={(event) => set(Number(event.target.value))}
      />
      <EditableValue param={param} />
    </label>
  );
}
