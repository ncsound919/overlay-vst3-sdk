import { useState, type ReactNode } from "react";
import { useComboValue } from "./juceHooks";
import { useBackendEvent } from "./hooks/useBackendEvent";
import { Knob } from "./components/Knob";
import { Switch } from "./components/Switch";
import { Segmented } from "./components/Segmented";
import { ParamSelect } from "./components/ParamSelect";
import { ShapeCycle } from "./components/ShapeCycle";
import { MidiLearnProvider } from "./MidiLearn";
import { Meters } from "./Meters";
import { PitchWheel } from "./PitchWheel";
import { HarmonyRing } from "./HarmonyRing";
import { PresetBar } from "./PresetBar";
import { Suggestions } from "./Suggestions";
import { PitchReadout, HarmonyReadout } from "./components/Readout";
import { NOTE_NAMES, SCALES } from "./scales";
import * as Juce from "./opkBridge";
import { useRelayState } from "./juceHooks";

function HGroup({ label, children }: { label: string; children: ReactNode }) {
  return (
    <div className="hgroup">
      <span className="hlabel">{label}</span>
      <div className="hrow">{children}</div>
    </div>
  );
}

function Sec({
  idx,
  title,
  note,
  span,
  head,
  children,
}: {
  idx: string;
  title: string;
  note?: string;
  span: number;
  head?: ReactNode;
  children: ReactNode;
}) {
  return (
    <section className="sec" style={{ gridColumn: `span ${span}` }}>
      <div className="sec-top">
        <span className="idx">{idx}</span>
        <span className="eyebrow">{title}</span>
        {note && <span className="note">{note}</span>}
        {head && <span className="sec-head">{head}</span>}
      </div>
      <div className="sec-body">{children}</div>
    </section>
  );
}

function ShifterView() {
  return (
    <div className="view">
      <div className="hero">
        <div className="hero-main">
          <div className="wheel-bay">
            <span className="bay-tag tl">Pitch <b>· ±24 st</b></span>
            <span className="bay-tag tr">Drag · Shift fine</span>
            <PitchWheel />
            <PitchReadout />
          </div>
        </div>

        <aside className="rail">
          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Levels</span>
              <span className="rb-note">dBFS</span>
            </div>
            <Meters layout="rows" />
          </div>

          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Performance</span>
              <span className="rb-note">st</span>
            </div>
            <div className="knob-vrow">
              <Knob id="transpose" size="sm" label="Transpose" />
              <Knob id="bendRange" size="sm" label="Bend" />
            </div>
          </div>

          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Sync</span>
              <span className="led on" />
            </div>
            <ParamSelect id="syncRole" />
          </div>

          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Quality</span>
              <span className="rb-note">48 kHz</span>
            </div>
            <ParamSelect id="quality" />
            <Switch id="primeCap" label="Prime cap" />
          </div>

          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Snap</span>
              <span className="led on" />
            </div>
            <Switch id="semitoneSnap" />
          </div>
        </aside>
      </div>

      <div className="strip">
        <Sec idx="01" title="Formant" note="±12 st" span={4}>
          <Knob id="formant" size="md" layout="mini" />
          <span className="divider" />
          <Switch id="preserve" label="Preserve" />
        </Sec>

        <Sec idx="02" title="Gesture" note="spring model" span={4}>
          <Knob id="spring" size="sm" layout="mini" label="Spring" />
          <Knob id="mass" size="sm" layout="mini" label="Mass" />
          <Knob id="damping" size="sm" layout="mini" label="Damp" />
          <Knob id="glideMs" size="sm" layout="mini" label="Glide" />
        </Sec>

        <Sec idx="03" title="LFO" span={4}>
          <ShapeCycle id="lfoShape" />
          <Knob id="lfoRate" size="sm" layout="mini" label="Rate" />
          <Knob id="lfoDepth" size="sm" layout="mini" label="Depth" />
          <Knob id="lfoSyncBeats" size="sm" layout="mini" label="Sync" />
        </Sec>
      </div>
    </div>
  );
}

function VoiceCell({ index, selected, onSelect }: { index: number; selected: boolean; onSelect: (i: number) => void }) {
  const on = useRelayState(Juce.getToggleState(`v${index}on`)).getValue() as boolean;
  const degree = useRelayState(Juce.getSliderState(`v${index}degree`)).getScaledValue();
  const level = useRelayState(Juce.getSliderState(`v${index}level`)).getScaledValue();

  return (
    <button
      type="button"
      className={`vcell${selected ? " sel" : ""}${on ? " on" : ""}`}
      onClick={() => onSelect(index)}
      title={`Voice ${index + 1}`}
      aria-label={`Voice ${index + 1}${on ? ", on" : ", off"}, interval ${Math.round(degree)}`}
      aria-pressed={selected}
    >
      <span className={`dot${on ? " on" : ""}`} />
      <span className="vnum">V{index + 1}</span>
      <span className="vdeg">
        {degree > 0 ? "+" : ""}
        {Math.round(degree)}
      </span>
      <span className="vmini">
        <i style={{ height: `${level * 100}%` }} />
      </span>
    </button>
  );
}

function HarmonizerView() {
  const [selected, setSelected] = useState(0);
  const root = useComboValue("scaleRoot");
  const scaleType = useComboValue("scaleType");
  const scale = SCALES[scaleType] ?? SCALES[1];
  const scaleNotes = Array.from({ length: 12 }, (_, i) => i).filter((i) => scale.includes((i - root + 12) % 12));

  return (
    <div className="view">
      <div className="hero">
        <div className="hero-main">
          <div className="wheel-bay">
            <span className="bay-tag tl">Harmony <b>· 8 voices</b></span>
            <span className="bay-tag tr">Click a voice in the strip</span>
            <HarmonyRing />
            <HarmonyReadout />
          </div>
        </div>

        <aside className="rail">
          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Source</span>
              <span className="led on" />
            </div>
            <Segmented id="harmMode" labels={["MIDI", "Diat."]} />
            <div className="swrow">
              <Switch id="hold" label="Hold" variant="pill" />
              <Switch id="mpe" label="MPE" variant="pill" />
            </div>
            <ParamSelect id="midiChannel" inline />
          </div>

          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Scale</span>
              <span className="rb-note">{scale.length} notes</span>
            </div>
            <div className="select-pair">
              <ParamSelect id="scaleRoot" />
              <ParamSelect id="scaleType" />
            </div>
            <div className="scale-chips">
              {scaleNotes.map((n) => (
                <span key={n} className={`note-chip${n === root ? " root" : " on"}`}>
                  {NOTE_NAMES[n]}
                </span>
              ))}
            </div>
          </div>

          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Feel</span>
              <span className="rb-note">ref C3</span>
            </div>
            <div className="knob-grid">
              <Knob id="glide" size="sm" layout="mini" label="Glide" />
              <Knob id="spread" size="sm" layout="mini" label="Spread" />
              <Knob id="attack" size="sm" layout="mini" label="Attack" />
              <Knob id="release" size="sm" layout="mini" label="Release" />
            </div>
          </div>

          <div className="rail-block">
            <div className="rb-head">
              <span className="eyebrow">Levels</span>
              <span className="rb-note">dBFS</span>
            </div>
            <Meters layout="rows" />
          </div>
        </aside>
      </div>

      <div className="strip">
        <Sec idx="01" title="Voices" note="8 · edit below" span={5}>
          <div className="vcells">
            {Array.from({ length: 8 }, (_, i) => (
              <VoiceCell key={i} index={i} selected={selected === i} onSelect={setSelected} />
            ))}
          </div>
        </Sec>

        <Sec idx="02" title={`Voice ${selected + 1}`} note="selected" span={3} head={<Switch id={`v${selected}on`} label="" />}>
          <div className="voice-detail">
            <Knob id={`v${selected}degree`} size="sm" layout="mini" label="Interval" />
            <Knob id={`v${selected}detune`} size="sm" layout="mini" label="Detune" />
            <Knob id={`v${selected}pan`} size="sm" layout="mini" label="Pan" />
            <Knob id={`v${selected}level`} size="sm" layout="mini" label="Level" />
          </div>
        </Sec>

        <Sec idx="03" title="Suggest" note="from input" span={4}>
          <Suggestions />
        </Sec>
      </div>
    </div>
  );
}

export default function App() {
  const mode = useComboValue("mode"); // 0 = shifter, 1 = harmonizer
  const channelCount = useBackendEvent<number>("channelCount", 2);

  return (
    <MidiLearnProvider>
      <div className="app">
        <header className="topbar">
          <span className="brand">
            <span className="word">
              Pitch<span className="brand-o">O</span>
            </span>
            <span className="sub">Pitch Engine</span>
          </span>

          <PresetBar />

          <HGroup label="Mode">
            <Segmented id="mode" labels={["Shift", "Harm"]} />
          </HGroup>

          <HGroup label="Engine">
            <Segmented id="engine" labels={["Phase", "Grain"]} />
            <Switch id="granularAlign" label="AL" />
          </HGroup>

          {channelCount > 1 && (
            <HGroup label="Stereo">
              <Segmented id="stereoMode" labels={["Link", "Indep"]} />
              <Knob id="rightOffset" size="sm" layout="inline" label="R" />
            </HGroup>
          )}

          <HGroup label="Master">
            <Knob id="mix" size="sm" layout="inline" label="Mix" />
            <Knob id="outputGain" size="sm" layout="inline" label="Out" />
          </HGroup>
        </header>

        {mode === 0 ? <ShifterView /> : <HarmonizerView />}
      </div>
    </MidiLearnProvider>
  );
}
