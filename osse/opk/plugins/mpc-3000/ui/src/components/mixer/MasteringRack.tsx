import { engineActions } from '../../hooks/useEngine';
import { useEngineState } from '../../state/store';

/**
 * The master rack: the two plugins this console is mastered with, pinned to
 * the master output. Slots resolve by name from the VST3 scan (Overlay-Master
 * and Mixology), so nothing is hard-coded to a filesystem path.
 */
const MASTERING_TARGETS = [
  { key: 'overlay-master', label: 'Overlay Master', match: /overlay\s*master/i, blurb: 'Mastering console · terminal stage' },
  { key: 'mixology', label: 'Mixology', match: /mixology/i, blurb: 'Mix assistant · balance / collision' },
];

export function MasteringRack() {
  const pluginHost = useEngineState((s) => s.pluginHost);
  // Only effects in the global chain (no mixer channel) are mastered-on-master.
  const globalFx = pluginHost.hosted.filter((h) => h.role === 'effect' && (h.mixerChannel ?? -1) < 0);

  return (
    <div className="neve-master-controls" aria-label="Mastering chain">
      <div className="neve-section-label">MASTERING CHAIN</div>
      <div className="flex flex-col gap-1">
        {MASTERING_TARGETS.map((target, index) => {
          const plugin = pluginHost.plugins.find((p) => target.match.test(p.name));
          const hosted = plugin ? globalFx.find((h) => h.pluginId === plugin.id) : undefined;
          const on = !!hosted && !hosted.bypassed;
          const toggle = () => {
            if (!plugin) return;
            if (hosted) { engineActions.setVst3Bypass(hosted.instanceId, !hosted.bypassed); return; }
            engineActions.loadVst3(
              `master-${plugin.id.replace(/[^a-zA-Z0-9]/g, '').slice(0, 16)}-${Date.now()}`,
              plugin.id,
              'effect',
            );
          };
          return (
            <div key={target.key} className={`neve-master-rack-slot ${on ? 'is-on' : ''}`}>
              <span className="neve-fx-slot-num">{index + 1}</span>
              <div className="min-w-0 flex-1">
                <div className="truncate font-mono-tech text-[10px] text-[var(--mpc-console-paper-3)]">{target.label}</div>
                <div className="truncate font-mono-tech text-[8px] text-[var(--mpc-console-muted)]">
                  {plugin ? target.blurb : 'not in the VST3 scan yet'}
                </div>
              </div>
              {plugin ? (
                <>
                  <button
                    type="button"
                    className={`neve-btn text-[9px] !px-2 !py-0.5 ${on ? 'neve-btn-bypass' : ''}`}
                    onClick={(e) => { e.stopPropagation(); toggle(); }}
                    title={hosted ? (hosted.bypassed ? `Re-enable ${target.label}` : `Bypass ${target.label}`) : `Load ${target.label} on the master output`}
                  >
                    <span className={`neve-btn-led ${on ? 'on-blue' : ''}`} />{hosted ? (hosted.bypassed ? 'ON' : 'BYPASS') : 'LOAD'}
                  </button>
                  <button
                    type="button"
                    className="neve-btn text-[9px] !px-2 !py-0.5"
                    disabled={!hosted}
                    onClick={(e) => { e.stopPropagation(); if (hosted) engineActions.setVst3Editor(hosted.instanceId, true); }}
                    title={hosted ? `Open ${target.label} editor` : `${target.label} is not loaded yet`}
                  >
                    EDIT
                  </button>
                </>
              ) : (
                <button
                  type="button"
                  className="neve-btn text-[9px] !px-2 !py-0.5"
                  onClick={(e) => { e.stopPropagation(); if (!pluginHost.scanning) engineActions.scanVst3(); }}
                  title={`Scan the VST3 folders to find ${target.label}`}
                >
                  {pluginHost.scanning ? 'SCANNING…' : 'SCAN'}
                </button>
              )}
            </div>
          );
        })}
      </div>
      <p className="mt-1 font-mono-tech text-[8px] leading-snug text-[var(--mpc-console-muted)]">
        Pinned to the master output — load once, then it follows every pattern.
      </p>
    </div>
  );
}
