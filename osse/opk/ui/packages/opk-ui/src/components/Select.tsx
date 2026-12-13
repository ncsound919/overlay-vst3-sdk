import { send, type ParamInfo } from '../bridge';

export function Select({ param, options }: { param: ParamInfo; options: string[] }) {
  const count = options.length;
  const current = Math.round(param.normalized * Math.max(0, count - 1));

  const choose = (index: number) => {
    send({ type: 'param.begin', id: param.id });
    send({ type: 'param.set', id: param.id, value: count > 1 ? index / (count - 1) : 0 });
    send({ type: 'param.end', id: param.id });
  };

  return (
    <label className="select-field">
      <span className="select-name">{param.name}</span>
      <select
        className="select-input"
        value={current}
        onChange={(event) => choose(Number(event.target.value))}
      >
        {options.map((option, index) => (
          <option key={option} value={index}>
            {option}
          </option>
        ))}
      </select>
    </label>
  );
}
