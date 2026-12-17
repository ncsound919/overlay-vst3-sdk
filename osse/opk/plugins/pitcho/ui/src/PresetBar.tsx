import { useCallback, useEffect, useRef, useState } from "react";
import * as Juce from "./opkBridge";

const getPresetList = Juce.getNativeFunction("getPresetList");
const savePreset = Juce.getNativeFunction("savePreset");
const loadPreset = Juce.getNativeFunction("loadPreset");
const resetParameters = Juce.getNativeFunction("resetParameters");
const switchAB = Juce.getNativeFunction("switchAB");
const getAB = Juce.getNativeFunction("getAB");
const getPresetTags = Juce.getNativeFunction("getPresetTags");
const undo = Juce.getNativeFunction("undo");
const redo = Juce.getNativeFunction("redo");

// Compact preset cluster for the header: browse, A/B, undo/redo stay visible;
// save/name/tags/reset live in a small popover so the header keeps its height.
export function PresetBar() {
  const [presets, setPresets] = useState<string[]>([]);
  const [selected, setSelected] = useState("");
  const [selectedTags, setSelectedTags] = useState("");
  const [status, setStatus] = useState("");
  const [abSlot, setAbSlot] = useState(0);
  const [menuOpen, setMenuOpen] = useState(false);
  const menuRef = useRef<HTMLDivElement>(null);
  const statusTimer = useRef<number | undefined>(undefined);

  const refresh = useCallback(async () => {
    const list = await getPresetList();
    setPresets(Array.isArray(list) ? list : []);
  }, []);

  useEffect(() => {
    void refresh();
  }, [refresh]);

  // The processor keeps the active A/B slot across editor instances - mirror it on mount.
  useEffect(() => {
    void getAB().then((slot: number | null) => {
      if (slot === 0 || slot === 1) setAbSlot(slot);
    });
  }, []);

  useEffect(() => () => window.clearTimeout(statusTimer.current), []);

  useEffect(() => {
    if (!menuOpen) return;
    const onDown = (e: PointerEvent) => {
      if (!menuRef.current?.contains(e.target as Node)) setMenuOpen(false);
    };
    window.addEventListener("pointerdown", onDown);
    return () => window.removeEventListener("pointerdown", onDown);
  }, [menuOpen]);

  const flash = (message: string) => {
    setStatus(message);
    window.clearTimeout(statusTimer.current);
    statusTimer.current = window.setTimeout(() => setStatus(""), 1600);
  };

  const doSave = async () => {
    // The OPK adapter owns preset files: it opens the save dialog and writes
    // the state chunk, so there is no name/tags payload from the UI.
    const ok = await savePreset("", "");
    if (ok) {
      await refresh();
      flash("saved");
    } else {
      flash("save failed");
    }
  };

  const choosePreset = async (preset: string) => {
    setSelected(preset);
    if (!preset) {
      setSelectedTags("");
      return;
    }
    const ok = await loadPreset(preset);
    const t = await getPresetTags(preset);
    setSelectedTags(typeof t === "string" ? t : "");
    flash(ok ? `loaded ${preset}` : "load failed");
  };

  const stepPreset = async (direction: number) => {
    if (presets.length === 0) return;
    const current = presets.indexOf(selected);
    const next = (current + direction + presets.length) % presets.length;
    await choosePreset(presets[next]);
  };

  return (
    <div className="preset-bar" ref={menuRef}>
      <span className="hlabel">Preset</span>
      <div className="preset-row">
        <button className="pstep" onClick={() => void stepPreset(-1)} disabled={presets.length === 0} title="Previous preset">
          ◀
        </button>
        <span className="preset-chip">
          <span className="dot" />
          <select
            aria-label="Preset"
            value={selected}
            onChange={async (e) => {
              await choosePreset(e.currentTarget.value);
            }}
          >
            <option value="">Init</option>
            {presets.map((preset) => (
              <option key={preset} value={preset}>
                {preset}
              </option>
            ))}
          </select>
        </span>
        <button className="pstep" onClick={() => void stepPreset(1)} disabled={presets.length === 0} title="Next preset">
          ▶
        </button>
        <button
          className="pstep ab"
          title="A/B compare"
          onClick={async () => setAbSlot(Number(await switchAB()))}
        >
          {abSlot === 0 ? "A" : "B"}
        </button>
        <button
          className={menuOpen ? "pstep on" : "pstep"}
          title="Preset options"
          aria-expanded={menuOpen}
          onClick={() => setMenuOpen((o) => !o)}
        >
          ▾
        </button>
        {selectedTags && <span className="tag preset-tag" title={selectedTags}>{selectedTags}</span>}
        {status && <span className="preset-status">{status}</span>}
      </div>

      {menuOpen && (
        <div className="preset-menu">
          <span className="midi-menu-title">Preset</span>
          <div className="preset-menu-actions">
            <button className="btn" onClick={() => void doSave()}>
              Save to file…
            </button>
            <button className="btn" title="Undo" onClick={() => void undo()}>
              ↶
            </button>
            <button className="btn" title="Redo" onClick={() => void redo()}>
              ↷
            </button>
            <button
              className="btn"
              onClick={async () => {
                await resetParameters();
                setSelected("");
                setSelectedTags("");
                flash("reset to defaults");
              }}
            >
              Reset
            </button>
          </div>
        </div>
      )}
    </div>
  );
}
