import { useState } from 'react';
import { send, type ParamInfo } from '../bridge';
import { formatValue } from '../lib/format';

// Click the readout to type a value. Enter/blur commits, Escape cancels.
// Typed values are clamped to the parameter range before being sent.
export function EditableValue({ param, disabled = false }: { param: ParamInfo; disabled?: boolean }) {
  const [draft, setDraft] = useState<string | null>(null);

  const commit = () => {
    if (disabled || draft === null) return;
    setDraft(null);
    const parsed = Number.parseFloat(draft);
    if (!Number.isFinite(parsed)) return;

    const clamped = Math.min(param.max, Math.max(param.min, parsed));
    const normalized = param.max > param.min ? (clamped - param.min) / (param.max - param.min) : 0;
    send({ type: 'param.begin', id: param.id });
    send({ type: 'param.set', id: param.id, value: normalized });
    send({ type: 'param.end', id: param.id });
  };

  if (draft !== null) {
    return (
      <input
        className="value-entry"
        autoFocus
        aria-label={`Edit ${param.name}`}
        value={draft}
        onChange={(event) => setDraft(event.target.value)}
        onBlur={commit}
        onPointerDown={(event) => event.stopPropagation()}
        onKeyDown={(event) => {
          if (event.key === 'Enter') commit();
          if (event.key === 'Escape') setDraft(null);
        }}
      />
    );
  }

  if (disabled) {
    return (
      <span className="value-readout is-disabled" aria-label={`${param.name} value: ${formatValue(param)}`}>
        {formatValue(param)}
      </span>
    );
  }

  return (
    <button
      type="button"
      className="value-readout"
      aria-label={`Edit ${param.name} value: ${formatValue(param)}`}
      title="Click to type a value"
      onPointerDown={(event) => event.stopPropagation()}
      onClick={() => setDraft(param.value.toFixed(2))}
    >
      {formatValue(param)}
    </button>
  );
}
