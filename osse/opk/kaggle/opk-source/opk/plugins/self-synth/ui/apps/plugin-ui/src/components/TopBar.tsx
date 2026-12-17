// TopBar — brand · patch nav · transport — AGPL-3.0-or-later

import { ChevronLeft, ChevronRight, MoreHorizontal, Star } from "lucide-react";
import { useState } from "react";
import type { PatchInfo } from "../data/demo";
import { PackLogo } from "./PackLogo";

export interface TopBarProps {
  patch: PatchInfo;
  isPaused: boolean;
  connected: boolean;
  absoluteBar: number;
  seed: number;
  packId?: string;
  onNext: () => void;
  onPause: () => void;
  onPrevPatch: () => void;
  onNextPatch: () => void;
  onProto: (message: string) => void;
}

export function TopBar({
  patch,
  isPaused,
  connected,
  absoluteBar,
  seed,
  packId,
  onNext,
  onPause,
  onPrevPatch,
  onNextPatch,
  onProto,
}: TopBarProps) {
  const [starred, setStarred] = useState(true);

  return (
    <header className="ss-topbar">
      <div className="ss-brand">
        <PackLogo packId={packId ?? "synth-80s"} size={20} />
        <span className="ss-brand-sub">OVERLAY365</span>
        <span className="ss-brand-divider" aria-hidden />
        <span className="ss-brand-name">SELF-SYNTH</span>
        <span className="ss-pack-chip">{patch.pack}</span>
      </div>

      <nav className="ss-patch" aria-label="Preset browser">
        <button
          type="button"
          className="ss-icon-btn"
          aria-label="Previous preset"
          data-testid="prev-patch"
          onClick={onPrevPatch}
        >
          <ChevronLeft size={15} strokeWidth={1.5} />
        </button>

        <div className="ss-patch-box">
          <span className="ss-mono ss-patch-bank">{patch.bank}</span>
          <span className="ss-patch-name">{patch.name}</span>
          <button
            type="button"
            aria-label="Favourite preset"
            aria-pressed={starred}
            className="ss-star"
            onClick={() => setStarred((value) => !value)}
          >
            <Star size={12} strokeWidth={1.5} fill={starred ? "currentColor" : "none"} />
          </button>
        </div>

        <button
          type="button"
          className="ss-icon-btn"
          aria-label="Next preset"
          data-testid="next-patch"
          onClick={onNextPatch}
        >
          <ChevronRight size={15} strokeWidth={1.5} />
        </button>
      </nav>

      <div className="ss-transport">
        <span className="ss-pill" aria-live="polite" data-link={connected ? "live" : "off"}>
          <span className="ss-led" data-state={isPaused ? "paused" : connected ? "live" : "off"} />
          {/* Without a bridge there is no transport to report, so the pill must
           * not claim the engine is running. */}
          <span>{!connected ? "PREVIEW" : isPaused ? "PAUSED" : "RUNNING"}</span>
          <span className="ss-mono ss-pill-bar">BAR {absoluteBar}</span>
        </span>

        <span className="ss-mono ss-seed">SEED {seed}</span>

        <button type="button" className="ss-btn ss-btn-primary" data-testid="next-btn" onClick={onNext}>
          Next <kbd className="ss-kbd">N</kbd>
        </button>
        <button type="button" className="ss-btn" data-testid="pause-btn" onClick={onPause}>
          {isPaused ? "Resume" : "Pause"}
        </button>
        <button
          type="button"
          className="ss-icon-btn"
          aria-label="More session actions"
          onClick={() => onProto("Session actions: export, import, reset profile")}
        >
          <MoreHorizontal size={15} strokeWidth={1.5} />
        </button>
      </div>
    </header>
  );
}
