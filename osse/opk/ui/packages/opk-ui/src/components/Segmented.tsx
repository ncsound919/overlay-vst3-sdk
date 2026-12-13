import { send, type ParamInfo } from '../bridge';

export function Segmented({ param, options }: { param: ParamInfo; options: string[] }) {
  const count = options.length;
  const current = Math.round(param.normalized * Math.max(0, count - 1));

  const choose = (index: number) => {
    send({ type: 'param.begin', id: param.id });
    send({ type: 'param.set', id: param.id, value: count > 1 ? index / (count - 1) : 0 });
    send({ type: 'param.end', id: param.id });
  };

  return (
    <div className="segmented" role="radiogroup" aria-label={param.name}>
      {options.map((option, index) => (
        <button
          key={option}
          type="button"
          role="radio"
          aria-checked={index === current}
          className={index === current ? 'is-on' : ''}
          onClick={() => choose(index)}
        >
          {option}
        </button>
      ))}
    </div>
  );
}
