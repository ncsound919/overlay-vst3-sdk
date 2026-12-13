// App.tsx — root layout — AGPL-3.0-or-later
//
//   TopBar
//   Browser | Instrument (header · macros · visualiser · bars · feedback) | Aside
//   StatusBar
//
// The aside switches between the mixer and the session inspector, so the mixer
// gets real width for faders, meters and per-track sound replacement.

import { useCallback, useEffect, useRef, useState } from "react";
import type {
  DrumSlot,
  FeelSettings,
  MacroName,
  MasterStripSettings,
  MixerSnapshot,
  PartId,
  SynthEngine,
} from "selfsynth-ui-protocol";
import { Browser } from "./components/Browser";
import type { FeedbackButton } from "./components/FeedbackBar";
import { Instrument } from "./components/Instrument";
import { classifyIngest, type IngestSourceView } from "./components/Ingest";
import { Inspector } from "./components/Inspector";
import { Mixer } from "./components/Mixer";
import { StatusBar } from "./components/StatusBar";
import { Toast } from "./components/Toast";
import { TopBar } from "./components/TopBar";
import { DEMO_MIXER, DEMO_PACK, DEMO_PATCH, DEMO_SNAPSHOT } from "./data/demo";
import { useBridge } from "./hooks/useBridge";

type AsideView = "mix" | "session";

async function fileToBase64(file: File): Promise<string> {
  const bytes = new Uint8Array(await file.arrayBuffer());
  let binary = "";
  const chunkSize = 0x8000;
  for (let offset = 0; offset < bytes.length; offset += chunkSize) {
    binary += String.fromCharCode(...bytes.subarray(offset, offset + chunkSize));
  }
  return btoa(binary);
}

const DEFAULT_MACROS: Record<MacroName, number> = {
  brightness: 52,
  width: 58,
  character: 46,
  space: 34,
};

export function App() {
  const bridge = useBridge();
  const snapshot = bridge.snapshot ?? DEMO_SNAPSHOT;
  const live = bridge.linked && bridge.connected;
  const pack = bridge.pack ?? DEMO_PACK;

  const [activePatchId, setActivePatchId] = useState(pack.activePatchId);
  const [mixer, setMixer] = useState<MixerSnapshot>(DEMO_MIXER);
  const [macros, setMacros] = useState<Record<MacroName, number>>(DEFAULT_MACROS);
  const [feel, setFeel] = useState<FeelSettings>({
    swing: 0.55,
    push: true,
    laidBack: false,
    nudgeMs: 0,
  });
  const [view, setView] = useState<AsideView>("mix");
  const [isPaused, setIsPaused] = useState(false);
  const [absoluteBar, setAbsoluteBar] = useState(DEMO_SNAPSHOT.bar);
  const [playingBar, setPlayingBar] = useState(4);
  const [selectedBar, setSelectedBar] = useState(4);
  const [pinnedBars, setPinnedBars] = useState<number[]>([3]);
  const [pressed, setPressed] = useState<Partial<Record<FeedbackButton, boolean>>>({});
  const [kept, setKept] = useState(false);
  const [toast, setToast] = useState<string | null>(null);
  const [sources, setSources] = useState<IngestSourceView[]>([]);
  const toastTimer = useRef<ReturnType<typeof setTimeout> | null>(null);

  const bars = snapshot.progression?.bars ?? DEMO_PATCH.bars;
  const chords = snapshot.progression?.chords ?? [];

  // The header always names a real catalogue patch, never the demo constant.
  const activePatch =
    pack.patches.find((entry) => entry.id === activePatchId) ?? pack.patches[0];
  // Derive active pack id from the active patch's bank prefix
  const activePackId = (() => {
    const bank = activePatch?.bank ?? "";
    if (bank.startsWith("Y")) return "yacht-rock-80s";
    if (bank.startsWith("N")) return "neo-soul";
    if (bank.startsWith("S7")) return "synth-70s";
    if (bank.startsWith("C")) return "cinematic";
    if (bank.startsWith("V")) return "vibes";
    if (bank.startsWith("H")) return "house";
    if (bank.startsWith("S9")) return "synth-90s";
    return "synth-80s"; // default for A/B banks
  })();

  const activePackName =
    pack.libraries?.find((lib) => lib.id === activePackId)?.name ?? pack.name;

  const patchInfo = {
    bank: activePatch?.bank ?? DEMO_PATCH.bank,
    name: activePatch?.name ?? DEMO_PATCH.name,
    pack: activePackName,
    bpm: activePatch?.bpm ?? DEMO_PATCH.bpm,
    key: activePatch?.key ?? DEMO_PATCH.key,
    bars,
  };

  const showToast = useCallback((message: string) => {
    setToast(message);
    if (toastTimer.current) {
      clearTimeout(toastTimer.current);
    }
    toastTimer.current = setTimeout(() => setToast(null), 2400);
  }, []);

  // Host mixer state wins whenever it arrives.
  useEffect(() => {
    if (bridge.mixer) {
      setMixer(bridge.mixer);
    }
  }, [bridge.mixer]);

  // The engine reports which catalogue patch it installed last.
  useEffect(() => {
    if (bridge.pack && bridge.pack.activePatchId.length > 0) {
      setActivePatchId(bridge.pack.activePatchId);
    }
  }, [bridge.pack]);

  // Follow the engine's bar clock.
  useEffect(() => {
    if (snapshot.bar > 0) {
      setAbsoluteBar(snapshot.bar);
      setPlayingBar(((snapshot.bar - 1) % bars) + 1);
    }
  }, [snapshot.bar, bars]);

  useEffect(() => {
    if (bridge.lastError) {
      showToast(`Bridge error: ${bridge.lastError}`);
    }
  }, [bridge.lastError, showToast]);

  useEffect(() => {
    if (bridge.notice) {
      showToast(bridge.notice);
    }
  }, [bridge.notice, showToast]);

  const handleNext = useCallback(() => {
    bridge.dispatch({ type: "next" });
    setAbsoluteBar((bar) => bar + 1);
    setPlayingBar((bar) => (bar % bars) + 1);
    showToast(live ? "Next progression" : "Next — preview only, no engine attached");
  }, [bridge, bars, live, showToast]);

  const handlePause = useCallback(() => {
    setIsPaused((paused) => {
      const next = !paused;
      bridge.dispatch({ type: "pause", paused: next });
      showToast(next ? "Session paused" : "Session resumed");
      return next;
    });
  }, [bridge, showToast]);

  const handleKeep = useCallback(() => {
    bridge.dispatch({ type: "keep" });
    setKept(true);
    showToast(live ? "Progression kept" : "Kept locally — engine offline");
  }, [bridge, live, showToast]);

  const handleFeedback = useCallback(
    (button: FeedbackButton) => {
      bridge.dispatch({ type: "feedback", button });
      setPressed((current) => ({ ...current, [button]: !current[button] }));
      showToast(`${button} · bar ${absoluteBar} recorded`);
    },
    [bridge, absoluteBar, showToast],
  );

  // Pinning is a session marker: it never regenerates the bar it protects. The
  // log stores one pinned flag per progression, so per-bar protection is not
  // claimed here.
  const handlePin = useCallback(
    (bar: number) => {
      setPinnedBars((current) => {
        const isPinned = current.includes(bar);
        showToast(isPinned ? `Bar ${bar} unpinned` : `Bar ${bar} pinned · marker only`);
        return isPinned
          ? current.filter((entry) => entry !== bar)
          : [...current, bar];
      });
    },
    [showToast],
  );

  const handleRegenerateBar = useCallback(
    (bar: number) => {
      bridge.dispatch({ type: "regenerateBar", bar: bar - 1 });
      showToast(
        live ? `Regenerated bar ${bar}` : `Bar ${bar} — preview only, no engine attached`,
      );
    },
    [bridge, live, showToast],
  );

  const handleMacro = useCallback(
    (name: MacroName, value: number) => {
      setMacros((current) => ({ ...current, [name]: value }));
      bridge.dispatch({ type: "setMacro", name, value: value / 100 });
    },
    [bridge],
  );

  const updateTrack = useCallback(
    (part: PartId, patch: Partial<MixerSnapshot["tracks"][number]>) => {
      setMixer((current) => ({
        ...current,
        tracks: current.tracks.map((track) =>
          track.id === part ? { ...track, ...patch } : track,
        ),
      }));
    },
    [],
  );

  const handleGain = useCallback(
    (part: PartId, value: number) => {
      updateTrack(part, { gain: value });
      bridge.dispatch({ type: "setPartGain", part, value });
    },
    [bridge, updateTrack],
  );

  const handlePan = useCallback(
    (part: PartId, value: number) => {
      updateTrack(part, { pan: value });
      bridge.dispatch({ type: "setPartPan", part, value });
    },
    [bridge, updateTrack],
  );

  const handleMute = useCallback(
    (part: PartId) => {
      setMixer((current) => ({
        ...current,
        tracks: current.tracks.map((track) =>
          track.id === part ? { ...track, muted: !track.muted } : track,
        ),
      }));
      bridge.dispatch({ type: "togglePartMute", part });
    },
    [bridge],
  );

  const handleSolo = useCallback(
    (part: PartId) => {
      setMixer((current) => ({
        ...current,
        tracks: current.tracks.map((track) =>
          track.id === part ? { ...track, soloed: !track.soloed } : track,
        ),
      }));
      bridge.dispatch({ type: "togglePartSolo", part });
    },
    [bridge],
  );

  const handleSound = useCallback(
    (part: PartId, id: string) => {
      const label =
        mixer.tracks.find((track) => track.id === part)?.sounds.find((sound) => sound.id === id)
          ?.label ?? id;
      updateTrack(part, { soundId: id });
      bridge.dispatch({ type: "setPartSound", part, id });
      // Selecting a sound auditions it; the host also does this on the audio
      // thread, so this message is only the UI's request.
      showToast(`${part} → ${label}`);
    },
    [bridge, mixer.tracks, updateTrack, showToast],
  );

  const handleMaster = useCallback(
    (value: number) => {
      setMixer((current) => ({ ...current, masterGain: value }));
      bridge.dispatch({ type: "setMasterGain", value });
    },
    [bridge],
  );

  const handleFeel = useCallback(
    (patch: Partial<FeelSettings>) => {
      const next = { ...feel, ...patch };
      setFeel(next);
      // The host applies a complete feel, so a partial update cannot reset a
      // control the user did not touch.
      bridge.dispatch({ type: "setFeel", feel: next });
    },
    [bridge, feel],
  );

  const handleEngine = useCallback(
    (engine: SynthEngine) => {
      setMixer((current) => ({ ...current, engine }));
      bridge.dispatch({ type: "setEngine", engine });
      showToast(
        engine === "native"
          ? "Native voice engine"
          : engine === "dexed"
            ? "Dexed-style 6-operator FM"
            : "Helm-style dual wavetable",
      );
    },
    [bridge, showToast],
  );

  const handleAudition = useCallback(
    (part: PartId) => {
      bridge.dispatch({ type: "audition", part });
    },
    [bridge],
  );

  const handleUploadOneShot = useCallback(
    async (drum: DrumSlot, file: File) => {
      if (!live) {
        showToast(`${file.name}: open the plugin host to load one-shots`);
        return;
      }
      if (file.size > 4 * 1024 * 1024) {
        showToast("One-shot too large (max 4 MB)");
        return;
      }
      try {
        const data = await fileToBase64(file);
        bridge.dispatch({ type: "uploadOneShot", drum, name: file.name, data });
        showToast(`Loading ${file.name} into ${drum}…`);
      } catch {
        showToast("Could not read that file");
      }
    },
    [bridge, live, showToast],
  );

  // Ingestion: a dropped file becomes a profile reference. The panel reports
  // the host's own verdict — nothing here claims a result early.
  const handleIngestFiles = useCallback(
    async (files: File[]) => {
      const batch = files.slice(0, 12);
      const base = Date.now().toString(36);

      for (const [index, file] of batch.entries()) {
        const id = `${base}-${index}`;
        const kind = classifyIngest(file);
        setSources((current) => [
          { id, name: file.name, kind, bytes: file.size, status: "queued", detail: "" },
          ...current,
        ]);

        const settle = (status: IngestSourceView["status"], detail: string) =>
          setSources((current) =>
            current.map((entry) => (entry.id === id ? { ...entry, status, detail } : entry)),
          );

        // The kind verdict is the same in a DAW or in the browser, so it comes
        // first; only audio then depends on a host being attached.
        if (kind !== "audio") {
          settle(
            "unsupported",
            kind === "midi"
              ? "MIDI intake needs the symbolic analyser, which is not built yet — bounce the part to audio for now."
              : "Only audio is analysed today: WAV, AIFF, FLAC, OGG or MP3.",
          );
          continue;
        }
        if (!live) {
          settle("unsupported", "Open the plugin host to analyse this reference.");
          continue;
        }
        if (file.size > 48 * 1024 * 1024) {
          settle("failed", "Too large — keep references under 48 MB.");
          continue;
        }

        settle("analysing", "Analysing locally…");
        try {
          const data = await fileToBase64(file);
          bridge.dispatch({
            type: "ingestSource",
            id,
            name: file.name,
            mime: file.type || "audio/wav",
            data,
          });
        } catch {
          settle("failed", "Could not read that file.");
        }
      }
    },
    [bridge, live],
  );

  const handleRemoveSource = useCallback((id: string) => {
    setSources((current) => current.filter((entry) => entry.id !== id));
  }, []);

  // Host verdicts replace the optimistic status for the matching row.
  useEffect(() => {
    const frames = bridge.ingest;
    if (Object.keys(frames).length === 0) {
      return;
    }
    setSources((current) =>
      current.map((entry) => {
        const frame = frames[entry.id];
        return frame ? { ...entry, status: frame.status, detail: frame.detail } : entry;
      }),
    );
  }, [bridge.ingest]);

  const handleDelaySend = useCallback(
    (part: PartId, value: number) => {
      updateTrack(part, { delaySend: value });
      bridge.dispatch({ type: "setPartDelaySend", part, value });
    },
    [bridge, updateTrack],
  );

  const handleMasterStrip = useCallback(
    (patch: Partial<MasterStripSettings>) => {
      setMixer((current) => ({
        ...current,
        masterStrip: { ...current.masterStrip, ...patch },
      }));
      bridge.dispatch({ type: "setMasterStrip", patch });
    },
    [bridge],
  );

  const handlePortIn = useCallback(
    (id: string, ratio: number) => {
      bridge.dispatch({ type: "portIn", id, ratio });
      showToast(`Port-in blend ${Math.round(ratio * 100)}% from ${id}`);
    },
    [bridge, showToast],
  );

  const handlePatch = useCallback(
    (id: string) => {
      const entry = pack.patches.find((candidate) => candidate.id === id);
      if (!entry) {
        return;
      }
      setActivePatchId(id);
      bridge.dispatch({ type: "loadPatch", id });
      showToast(live ? `${entry.name} loaded` : `${entry.name} — preview only, no engine attached`);
    },
    [bridge, live, pack.patches, showToast],
  );

  const handleStepPatch = useCallback(
    (direction: number) => {
      const count = pack.patches.length;
      if (count === 0) {
        return;
      }
      const index = Math.max(
        0,
        pack.patches.findIndex((entry) => entry.id === activePatchId),
      );
      const next = pack.patches[(index + direction + count) % count];
      handlePatch(next.id);
    },
    [activePatchId, handlePatch, pack.patches],
  );

  // Keyboard: N next, Space pause, 1-8 select a bar.
  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => {
      const target = event.target as HTMLElement | null;
      if (target && /^(INPUT|SELECT|TEXTAREA)$/.test(target.tagName)) {
        return;
      }
      if (event.key === "n" || event.key === "N") {
        event.preventDefault();
        handleNext();
      } else if (event.code === "Space") {
        event.preventDefault();
        handlePause();
      } else if (/^[1-8]$/.test(event.key)) {
        event.preventDefault();
        setSelectedBar(Number(event.key));
      }
    };
    window.addEventListener("keydown", onKeyDown);
    return () => window.removeEventListener("keydown", onKeyDown);
  }, [handleNext, handlePause]);

  return (
    <div className="ss-app" data-pack-theme={activePackId}>
      <TopBar
        patch={patchInfo}
        isPaused={isPaused}
        connected={live}
        absoluteBar={absoluteBar}
        seed={snapshot.seed}
        packId={activePackId}
        onNext={handleNext}
        onPause={handlePause}
        onPrevPatch={() => handleStepPatch(-1)}
        onNextPatch={() => handleStepPatch(1)}
        onProto={showToast}
      />

      <main className="ss-main">
        <Browser
          sessionIds={snapshot.sessionIds}
          pack={pack}
          activePatchId={activePatchId}
          onSelectPatch={handlePatch}
          onProto={() => showToast("Pack import lands with the marketplace client")}
          sources={sources}
          live={live}
          onIngestFiles={handleIngestFiles}
          onRemoveSource={handleRemoveSource}
        />

        <Instrument
          patch={patchInfo}
          chords={chords}
          bars={bars}
          playingBar={playingBar}
          selectedBar={selectedBar}
          pinnedBars={pinnedBars}
          macros={macros}
          feel={feel}
          engine={mixer.engine}
          frameRef={bridge.visualRef}
          live={live}
          pressed={pressed}
          kept={kept}
          onMacro={handleMacro}
          onFeel={handleFeel}
          onEngine={handleEngine}
          onSelectBar={setSelectedBar}
          onPinBar={handlePin}
          onRegenerateBar={handleRegenerateBar}
          onFeedback={handleFeedback}
          onKeep={handleKeep}
        />

        <aside className="ss-aside">
          <div className="ss-tabs" role="tablist" aria-label="Mixer and session">
            <button
              type="button"
              role="tab"
              aria-selected={view === "mix"}
              className={`ss-tab${view === "mix" ? " is-active" : ""}`}
              onClick={() => setView("mix")}
            >
              Mix
            </button>
            <button
              type="button"
              role="tab"
              aria-selected={view === "session"}
              className={`ss-tab${view === "session" ? " is-active" : ""}`}
              onClick={() => setView("session")}
            >
              Session
            </button>
          </div>

          <div className="ss-aside-body ss-scroll">
            {view === "mix" ? (
              <Mixer
                mixer={mixer}
                visualRef={bridge.visualRef}
                onGain={handleGain}
                onPan={handlePan}
                onMute={handleMute}
                onSolo={handleSolo}
                onSound={handleSound}
                onMaster={handleMaster}
                onDelaySend={handleDelaySend}
                onStrip={handleMasterStrip}
                onAudition={handleAudition}
                onUploadOneShot={handleUploadOneShot}
              />
            ) : (
              <Inspector
                snapshot={snapshot}
                onPortIn={handlePortIn}
                onImportReference={() => bridge.dispatch({ type: "importReference" })}
                onRequestSnapshot={() => bridge.dispatch({ type: "requestSnapshot" })}
                onProto={showToast}
              />
            )}
          </div>
        </aside>
      </main>

      <StatusBar linked={bridge.linked} connected={bridge.connected} isPaused={isPaused} />

      <Toast message={toast} />
    </div>
  );
}
