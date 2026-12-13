import { send } from '../bridge';

/** Button that forwards an action to the plugin; file actions open a native
 *  chooser first. */
export function FileAction({ action, label }: { action: string; label: string }) {
  return (
    <button
      type="button"
      className="file-action"
      onClick={() => send({ type: 'action', id: action, file: true })}
    >
      {label}
    </button>
  );
}
