import { send, type ParamInfo } from '../bridge';

export function Toggle({ param }: { param: ParamInfo }) {
  const on = param.normalized >= 0.5;
  const flip = () => {
    send({ type: 'param.begin', id: param.id });
    send({ type: 'param.set', id: param.id, value: on ? 0 : 1 });
    send({ type: 'param.end', id: param.id });
  };

  return (
    <button
      type="button"
      className={`toggle${on ? ' is-on' : ''}`}
      role="switch"
      aria-checked={on}
      aria-label={param.name}
      onClick={flip}
    >
      <span className="toggle-track">
        <span className="toggle-thumb" />
      </span>
      <span className="toggle-name">{param.name}</span>
    </button>
  );
}
