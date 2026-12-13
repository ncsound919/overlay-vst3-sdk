import { send } from '../bridge';

/** Button that forwards a plain action to the plugin (no file chooser). */
export function ButtonAction({ action, label }: { action: string; label: string }) {
  return (
    <button
      type="button"
      className="file-action"
      onClick={() => send({ type: 'action', id: action })}
    >
      {label}
    </button>
  );
}
