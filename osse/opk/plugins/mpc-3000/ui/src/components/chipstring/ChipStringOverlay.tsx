import { useEffect, useMemo, useRef, useState } from 'react';
import { RefreshCw, X } from 'lucide-react';
import { installChipStringBridge } from '../../lib/chipstringBridge';

/**
 * The original ChipString studio-rack interface, embedded unchanged.
 *
 * It keeps its own fonts, retro panels, preset cartridges, automation menus,
 * RPG layer and playable keybed. The iframe is same-origin and its JUCE bridge
 * is redirected to the MPC engine, so notes and parameters come out of the
 * instrument you are editing — not a second WebAudio synth.
 */
export function ChipStringOverlay({ onClose }: { onClose: () => void }) {
  // Install before the iframe mounts so the child finds the host bridge during
  // module evaluation. The cleanup removes only this bridge instance.
  const cleanup = useMemo(() => installChipStringBridge(), []);
  useEffect(() => cleanup, [cleanup]);
  const iframeRef = useRef<HTMLIFrameElement>(null);
  const [reloadKey, setReloadKey] = useState(0);
  const [failed, setFailed] = useState(false);

  // Same-origin document, so an empty #root is a reliable "the resource
  // provider did not serve the app" signal. Keep the frame mounted and offer a
  // retry instead of silently showing a black rectangle.
  useEffect(() => {
    setFailed(false);
    const timer = window.setTimeout(() => {
      try {
        const root = iframeRef.current?.contentDocument?.getElementById('root');
        if (!root || root.childElementCount === 0) setFailed(true);
      } catch {
        setFailed(true);
      }
    }, 6000);
    return () => window.clearTimeout(timer);
  }, [reloadKey]);

  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape') onClose();
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [onClose]);

  return (
    <div className="fixed inset-0 z-[80] flex flex-col bg-[#0a0b10]" role="dialog" aria-modal="true" aria-label="ChipString synth editor">
      <div className="flex h-9 shrink-0 items-center gap-3 border-b border-[rgba(229,166,63,0.3)] bg-[linear-gradient(180deg,#22252e,#14161c)] px-3 shadow-[0_1px_0_rgba(255,255,255,0.06)]">
        <span className="led on-amber !h-1.5 !w-1.5" />
        <span className="nameplate rounded px-1.5 py-0.5 font-mono-tech text-[9px] uppercase tracking-[0.14em] text-[var(--mpc-accent)]">
          ChipString
        </span>
        <span className="font-mono-tech text-[9px] uppercase tracking-[0.14em] text-[#8f96a8]">
          built-in synth · original studio-rack UI
        </span>
        <span className="ml-auto hidden font-mono-tech text-[9px] uppercase tracking-[0.12em] text-[#6f7688] sm:inline">
          esc to close
        </span>
        <button
          type="button"
          onClick={() => setReloadKey((v) => v + 1)}
          aria-label="Reload ChipString UI"
          title="Reload the embedded UI"
          className="hardware-btn grid h-6 w-6 place-items-center rounded text-[#b9bfcc] hover:text-white"
        >
          <RefreshCw size={12} />
        </button>
        <button
          type="button"
          onClick={onClose}
          aria-label="Close ChipString editor"
          autoFocus
          className="hardware-btn grid h-6 w-6 place-items-center rounded text-[#b9bfcc] hover:text-white"
        >
          <X size={14} />
        </button>
      </div>
      <div className="relative min-h-0 flex-1">
        <iframe
          key={reloadKey}
          ref={iframeRef}
          src="chipstring.html"
          title="ChipString synth editor"
          className="h-full w-full border-0 bg-[#141528]"
          allow="autoplay"
        />
        {failed && (
          <div className="absolute inset-x-0 bottom-0 flex items-center gap-2 border-t border-[rgba(229,166,63,0.35)] bg-[#1a1305]/95 px-3 py-2 font-mono-tech text-[10px] text-[#f0c36a]">
            <span className="flex-1">
              The embedded UI did not load. Use reload, or close and reopen the synth.
            </span>
            <button
              type="button"
              onClick={() => setReloadKey((v) => v + 1)}
              className="hardware-btn rounded px-2 py-1 text-[10px] text-[#f0c36a]"
            >
              Reload
            </button>
          </div>
        )}
      </div>
    </div>
  );
}
