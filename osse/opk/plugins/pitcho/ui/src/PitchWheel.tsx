import { useRef, type ReactNode } from "react";
import * as Juce from "./opkBridge";
import { useRelayState } from "./juceHooks";
import { useBackendEvent } from "./hooks/useBackendEvent";
import { useMidiMenu } from "./MidiLearn";
import { formatParamParts } from "./params";

const MIN_ST = -24;
const MAX_ST = 24;
const RANGE = MAX_ST - MIN_ST;
const MAX_ANGLE = 135;
const CX = 200;
const CY = 200;

const clamp = (v: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, v));
const nf = (n: number) => n.toFixed(2);

function angleFor(semitones: number): number {
  const clamped = clamp(semitones, MIN_ST, MAX_ST);
  return (clamped / MAX_ST) * MAX_ANGLE;
}

function polar(angleDeg: number, radius: number): [number, number] {
  const rad = ((angleDeg - 90) * Math.PI) / 180;
  return [CX + radius * Math.cos(rad), CY + radius * Math.sin(rad)];
}

function arcPath(fromDeg: number, toDeg: number, radius: number): string {
  const [x0, y0] = polar(fromDeg, radius);
  const [x1, y1] = polar(toDeg, radius);
  const largeArc = Math.abs(toDeg - fromDeg) > 180 ? 1 : 0;
  const sweep = toDeg >= fromDeg ? 1 : 0;
  return `M ${nf(x0)} ${nf(y0)} A ${radius} ${radius} 0 ${largeArc} ${sweep} ${nf(x1)} ${nf(y1)}`;
}

// Hero pitch wheel, ported from the signed-off mock: engraved bezel, half-
// semitone ticks, lit target arc (amber) and smoothed actual pitch (cyan).
export function PitchWheel() {
  const actualPitch = useBackendEvent<number>("actualPitch", 0);
  const state = useRelayState(Juce.getSliderState("pitch"));
  const snapState = useRelayState(Juce.getToggleState("semitoneSnap"));
  const openMidiMenu = useMidiMenu();
  const drag = useRef<{ y: number; norm: number } | null>(null);

  const pitch = state.getScaledValue();
  const norm = clamp(state.getNormalisedValue(), 0, 1);
  const snap = snapState.getValue();
  const parts = formatParamParts(pitch, "st", MIN_ST, MAX_ST);

  const apply = (n: number) => {
    let v = clamp(n, 0, 1);
    if (snap) {
      const st = MIN_ST + v * RANGE;
      v = (Math.round(st) - MIN_ST) / RANGE;
    }
    state.setNormalisedValue(v);
  };

  const endDrag = () => {
    if (!drag.current) return;
    drag.current = null;
    state.sliderDragEnded();
  };

  const reset = () => {
    state.sliderDragStarted();
    apply((0 - MIN_ST) / RANGE);
    state.sliderDragEnded();
  };

  const t = angleFor(pitch);
  const a = angleFor(actualPitch);
  const actualVisible = actualPitch > MIN_ST - 0.5 && actualPitch < MAX_ST + 0.5;

  // ---- outer ticks (every half semitone) ----
  const ticks: ReactNode[] = [];
  const labels: ReactNode[] = [];
  for (let s = MIN_ST; s <= MAX_ST; s += 0.5) {
    const deg = angleFor(s);
    const isInt = Math.abs(s - Math.round(s)) < 0.001;
    const major = isInt && Math.round(s) % 12 === 0;
    const medium = isInt && Math.round(s) % 6 === 0;
    const zero = Math.abs(s) < 0.001;
    let r1 = isInt ? 177 : 183;
    let w = isInt ? 1.1 : 0.75;
    let col = isInt ? "#585863" : "#3a3a43";
    if (medium) { r1 = 172; w = 1.35; col = "#7a7a86"; }
    if (major) { r1 = 166; w = 1.9; col = "#a7a7b2"; }
    if (zero) { r1 = 162; w = 2.4; col = "#efeadd"; }
    const lit = pitch >= 0 ? s > 0 && s <= pitch : s < 0 && s >= pitch;
    if (lit && !zero) { col = "#e8870a"; w = Math.max(w, 1.25); }
    const [x1, y1] = polar(deg, r1);
    const [x2, y2] = polar(deg, 192);
    ticks.push(
      <line key={`t${s}`} x1={x1} y1={y1} x2={x2} y2={y2} stroke={col} strokeWidth={w} strokeLinecap="round" />,
    );
  }
  [-24, -12, 0, 12, 24].forEach((s) => {
    const [x, y] = polar(angleFor(s), 157);
    const zero = s === 0;
    labels.push(
      <text
        key={`l${s}`}
        x={x}
        y={y}
        textAnchor="middle"
        dominantBaseline="middle"
        fontFamily="JetBrains Mono, monospace"
        fontSize={12.5}
        letterSpacing={1}
        fill={zero ? "#f4efe3" : "#cfcac0"}
      >
        {s > 0 ? `+${s}` : s}
      </text>,
    );
  });

  // ---- bezel screws ----
  const screws = [45, 135, 225, 315].map((deg) => {
    const [x, y] = polar(deg, 186.5);
    const rad = (((deg + 45) - 90) * Math.PI) / 180;
    const dx = Math.cos(rad) * 3.2;
    const dy = Math.sin(rad) * 3.2;
    return (
      <g key={`s${deg}`}>
        <circle cx={x} cy={y} r={5.6} fill="url(#pw-screw)" stroke="#050507" strokeWidth={1} />
        <circle cx={x} cy={y} r={3.8} fill="none" stroke="rgba(255,255,255,.12)" strokeWidth={0.7} />
        <line x1={x - dx} y1={y - dy} x2={x + dx} y2={y + dy} stroke="#08080b" strokeWidth={1.2} />
        <line x1={x - dx} y1={y - dy - 1} x2={x + dx} y2={y + dy - 1} stroke="rgba(255,255,255,.16)" strokeWidth={0.55} />
      </g>
    );
  });

  // ---- knurl + fine ticks on the cap ----
  const knurl = [];
  for (let i = 0; i < 96; i++) {
    const deg = i * 3.75;
    const [x1, y1] = polar(deg, 87.5);
    const [x2, y2] = polar(deg, 94.5);
    const strong = i % 2 === 0;
    knurl.push(
      <line key={`k${i}`} x1={x1} y1={y1} x2={x2} y2={y2} stroke={strong ? "rgba(255,255,255,.11)" : "rgba(0,0,0,.55)"} strokeWidth={0.9} />,
    );
  }
  const fine = [];
  for (let i = 0; i < 96; i++) {
    const deg = i * 3.75;
    const major = i % 8 === 0;
    const [x1, y1] = polar(deg, major ? 110 : 117);
    const [x2, y2] = polar(deg, 123);
    fine.push(
      <line key={`f${i}`} x1={x1} y1={y1} x2={x2} y2={y2} stroke={`rgba(255,255,255,${major ? 0.17 : 0.07})`} strokeWidth={major ? 1.1 : 0.7} strokeLinecap="round" />,
    );
  }

  const [nx1, ny1] = polar(t, 7);
  const [nx2, ny2] = polar(t, 124);
  const [hitx, hity] = polar(t, 124);
  const [hx1, hy1] = polar(t, 148);
  const [hx2, hy2] = polar(t, 163);
  const [atex, atey] = polar(t, 142);
  const [ax, ay] = polar(a, 130);
  const [omx, omy] = polar(t, 193);

  return (
    <svg
      viewBox="0 0 400 400"
      className="wheel"
      tabIndex={0}
      role="slider"
      aria-label="Pitch"
      aria-orientation="vertical"
      aria-valuemin={MIN_ST}
      aria-valuemax={MAX_ST}
      aria-valuenow={Number(pitch.toFixed(2))}
      aria-valuetext={`${parts.value} ${parts.unit}`.trim()}
      onPointerDown={(e) => {
        e.currentTarget.setPointerCapture(e.pointerId);
        if (e.altKey) {
          reset();
          return;
        }
        drag.current = { y: e.clientY, norm };
        state.sliderDragStarted();
      }}
      onPointerMove={(e) => {
        const d = drag.current;
        if (!d) return;
        const sensitivity = e.shiftKey ? 0.12 : 1;
        apply(d.norm + ((d.y - e.clientY) / 300) * sensitivity);
      }}
      onPointerUp={endDrag}
      onPointerCancel={endDrag}
      onLostPointerCapture={endDrag}
      onDoubleClick={reset}
      onContextMenu={(e) => {
        e.preventDefault();
        openMidiMenu("pitch", e.clientX, e.clientY);
      }}
      onKeyDown={(e) => {
        if (e.key === "ArrowUp" || e.key === "ArrowRight") {
          e.preventDefault();
          state.sliderDragStarted();
          apply(norm + (e.shiftKey ? 0.1 : 1) / RANGE);
          state.sliderDragEnded();
        } else if (e.key === "ArrowDown" || e.key === "ArrowLeft") {
          e.preventDefault();
          state.sliderDragStarted();
          apply(norm - (e.shiftKey ? 0.1 : 1) / RANGE);
          state.sliderDragEnded();
        } else if (e.key === "Home" || e.key === "Backspace") {
          e.preventDefault();
          reset();
        }
      }}
      onWheel={(e) => {
        state.sliderDragStarted();
        apply(norm - e.deltaY / 4000);
        state.sliderDragEnded();
      }}
    >
      <defs>
        <linearGradient id="pw-bezel" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stopColor="#474753" />
          <stop offset=".16" stopColor="#26262e" />
          <stop offset=".55" stopColor="#1a1a20" />
          <stop offset="1" stopColor="#0c0c10" />
        </linearGradient>
        <radialGradient id="pw-cap" cx=".46" cy=".22" r="1.02">
          <stop offset="0" stopColor="#6a6a78" />
          <stop offset=".26" stopColor="#40404c" />
          <stop offset=".62" stopColor="#25252d" />
          <stop offset=".86" stopColor="#17171d" />
          <stop offset="1" stopColor="#0f0f13" />
        </radialGradient>
        <radialGradient id="pw-face" cx=".5" cy=".3" r=".88">
          <stop offset="0" stopColor="#2b2b34" />
          <stop offset=".5" stopColor="#1b1b21" />
          <stop offset="1" stopColor="#0b0b0e" />
        </radialGradient>
        <radialGradient id="pw-hub" cx=".42" cy=".3" r=".9">
          <stop offset="0" stopColor="#4c4c58" />
          <stop offset=".55" stopColor="#26262e" />
          <stop offset="1" stopColor="#101015" />
        </radialGradient>
        <radialGradient id="pw-spec" cx=".5" cy=".5" r=".5">
          <stop offset="0" stopColor="#ffffff" stopOpacity=".16" />
          <stop offset=".6" stopColor="#ffffff" stopOpacity=".05" />
          <stop offset="1" stopColor="#ffffff" stopOpacity="0" />
        </radialGradient>
        <radialGradient id="pw-screw" cx=".38" cy=".3" r=".8">
          <stop offset="0" stopColor="#55555f" />
          <stop offset=".6" stopColor="#26262d" />
          <stop offset="1" stopColor="#0b0b0e" />
        </radialGradient>
        <linearGradient id="pw-amber" x1="0" y1="0" x2="1" y2="1">
          <stop offset="0" stopColor="#ff9d24" />
          <stop offset="1" stopColor="#ff7a00" />
        </linearGradient>
      </defs>

      <circle cx={CX} cy={CY} r={199} fill="url(#pw-bezel)" stroke="#050507" strokeWidth={1.5} />
      <circle cx={CX} cy={CY} r={197} fill="none" stroke="rgba(255,255,255,.11)" strokeWidth={0.8} />
      <circle cx={CX} cy={CY} r={194} fill="none" stroke="rgba(255,255,255,.06)" strokeWidth={0.8} />
      <circle cx={CX} cy={CY} r={191.5} fill="none" stroke="rgba(0,0,0,.65)" strokeWidth={1.6} />
      {screws}

      <path d={arcPath(-135, 135, 142)} fill="none" stroke="#050507" strokeWidth={11} strokeLinecap="round" />
      <path d={arcPath(-135, 135, 142)} fill="none" stroke="#2f2f38" strokeWidth={7} strokeLinecap="round" />
      <path d={arcPath(-135, 135, 142)} fill="none" stroke="#0e0e12" strokeWidth={3} strokeLinecap="round" opacity={0.8} />

      {ticks}
      {labels}

      <path d={arcPath(0, t, 142)} fill="none" stroke="url(#pw-amber)" strokeWidth={6.5} strokeLinecap="round" style={{ filter: "drop-shadow(0 0 7px rgba(255,138,0,.55))" }} />
      <line x1={hx1} y1={hy1} x2={hx2} y2={hy2} stroke="rgba(255,138,0,.35)" strokeWidth={1} />
      <circle cx={atex} cy={atey} r={4.4} fill="#ffb45c" style={{ filter: "drop-shadow(0 0 8px rgba(255,138,0,.85))" }} />

      <path d={arcPath(-135, 135, 130)} fill="none" stroke="rgba(255,255,255,.055)" strokeWidth={1} />
      {actualVisible && (
        <>
          <path d={arcPath(0, a, 130)} fill="none" stroke="#5ce4ec" strokeWidth={2.6} strokeLinecap="round" opacity={0.9} style={{ filter: "drop-shadow(0 0 3px rgba(53,208,216,.5))" }} />
          <circle cx={ax} cy={ay} r={3.6} fill="#c8f9fb" style={{ filter: "drop-shadow(0 0 5px rgba(53,208,216,.9))" }} />
        </>
      )}

      <circle cx={CX} cy={CY} r={127} fill="url(#pw-face)" stroke="#000" strokeWidth={1.2} />
      {fine}
      <circle cx={CX} cy={CY} r={120} fill="none" stroke="rgba(255,255,255,.03)" strokeWidth={0.7} />
      <circle cx={CX} cy={CY} r={113} fill="none" stroke="rgba(255,255,255,.022)" strokeWidth={0.7} />
      <circle cx={CX} cy={CY} r={106} fill="none" stroke="rgba(255,255,255,.022)" strokeWidth={0.7} />

      <circle cx={CX} cy={CY} r={96} fill="url(#pw-cap)" stroke="rgba(255,255,255,.17)" strokeWidth={1.1} />
      <path d={arcPath(-168, -12, 97.5)} fill="none" stroke="rgba(255,255,255,.17)" strokeWidth={1.4} strokeLinecap="round" />
      <circle cx={CX} cy={CY} r={94.6} fill="none" stroke="rgba(0,0,0,.6)" strokeWidth={1.1} />
      {knurl}
      <circle cx={CX} cy={CY} r={86.8} fill="none" stroke="rgba(0,0,0,.5)" strokeWidth={1} />
      <circle cx={CX} cy={CY} r={66} fill="none" stroke="rgba(255,255,255,.05)" strokeWidth={0.8} />
      <circle cx={CX} cy={CY} r={45} fill="none" stroke="rgba(255,255,255,.045)" strokeWidth={0.8} />
      <ellipse cx={CX} cy={CY - 36} rx={62} ry={34} fill="url(#pw-spec)" />
      <text x={CX} y={CY + 64} textAnchor="middle" fontFamily="Bahnschrift, Segoe UI, sans-serif" fontWeight={600} fontSize={12} letterSpacing={3.6} fill="#b3ac9e">SEMITONES · ±24</text>

      <line x1={nx1} y1={ny1} x2={nx2} y2={ny2} stroke="#000" strokeWidth={10} strokeLinecap="round" opacity={0.38} />
      <line x1={nx1} y1={ny1} x2={nx2} y2={ny2} stroke="#f7f4ed" strokeWidth={5.4} strokeLinecap="round" style={{ filter: "drop-shadow(0 1px 2px rgba(0,0,0,.6))" }} />
      <circle cx={hitx} cy={hity} r={5.4} fill="#ffc98a" style={{ filter: "drop-shadow(0 0 9px rgba(255,138,0,.8))" }} />
      <circle cx={CX} cy={CY} r={30} fill="url(#pw-hub)" stroke="rgba(255,255,255,.14)" strokeWidth={1} />
      <circle cx={CX} cy={CY} r={26} fill="none" stroke="rgba(0,0,0,.55)" strokeWidth={1.2} />
      <circle cx={CX} cy={CY} r={5} fill="#08080a" stroke="rgba(255,255,255,.24)" strokeWidth={1} />
      <circle cx={CX} cy={CY} r={1.6} fill="#3a3a44" />
      <circle cx={omx} cy={omy} r={3.2} fill="#ff8a00" style={{ filter: "drop-shadow(0 0 6px rgba(255,138,0,.8))" }} />
    </svg>
  );
}
