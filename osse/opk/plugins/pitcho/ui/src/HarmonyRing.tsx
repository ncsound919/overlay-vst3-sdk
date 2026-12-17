import * as Juce from "./opkBridge";
import { useRelayState } from "./juceHooks";
import { useComboValue } from "./juceHooks";
import { useBackendEvent } from "./hooks/useBackendEvent";
import { SCALES, SCALE_NAMES, NOTE_NAMES, noteName, degreeSemitones } from "./scales";

const CX = 200;
const CY = 200;
const RING_STEP = 30; // degrees per semitone

const nf = (n: number) => n.toFixed(2);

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

interface VoiceState {
  on: boolean;
  degree: number;
  detune: number;
  pan: number;
  level: number;
}

// Eight voices, five parameters each. Hooks must run in a fixed order, so the
// loop is unrolled explicitly instead of calling useRelayState in a for-loop.
function useVoice(index: number): VoiceState {
  const on = useRelayState(Juce.getToggleState(`v${index}on`));
  const degree = useRelayState(Juce.getSliderState(`v${index}degree`));
  const detune = useRelayState(Juce.getSliderState(`v${index}detune`));
  const pan = useRelayState(Juce.getSliderState(`v${index}pan`));
  const level = useRelayState(Juce.getSliderState(`v${index}level`));
  return {
    on: on.getValue() as boolean,
    degree: degree.getScaledValue(),
    detune: detune.getScaledValue(),
    pan: pan.getScaledValue(),
    level: level.getScaledValue(),
  };
}

function useVoices(): VoiceState[] {
  return [
    useVoice(0),
    useVoice(1),
    useVoice(2),
    useVoice(3),
    useVoice(4),
    useVoice(5),
    useVoice(6),
    useVoice(7),
  ];
}

function voiceAngle(v: VoiceState, scale: number[]): number {
  return (degreeSemitones(scale, v.degree) + v.detune / 100) * RING_STEP + v.pan * 2.5;
}

// Hero harmony ring: chromatic note wheel, one arm per harmony voice, level
// arcs, and a centre readout of the live chord.
export function HarmonyRing() {
  const root = useComboValue("scaleRoot");
  const scaleType = useComboValue("scaleType");
  const input = useBackendEvent<number>("detectedNote", -1);
  const voices = useVoices();

  const scale = SCALES[scaleType] ?? SCALES[1];
  const scaleName = SCALE_NAMES[scaleType] ?? "Major";
  const inScale = new Set(scale.map((s) => (s + root) % 12));

  const active = voices.filter((v) => v.on && v.level > 0);
  const chord = active
    .slice(0, 4)
    .map((v) => NOTE_NAMES[((root + Math.round(degreeSemitones(scale, v.degree) + v.detune / 100)) % 12 + 12) % 12]);

  const ticks = [];
  for (let i = 0; i < 72; i++) {
    const deg = i * 5;
    const major = i % 6 === 0;
    const [x1, y1] = polar(deg, major ? 174 : 180);
    const [x2, y2] = polar(deg, 190);
    ticks.push(
      <line key={i} x1={x1} y1={y1} x2={x2} y2={y2} stroke={major ? "#7a7a86" : "#3b3b44"} strokeWidth={major ? 1.4 : 0.8} strokeLinecap="round" />,
    );
  }

  const nodes = NOTE_NAMES.map((nm, i) => {
    const deg = i * RING_STEP;
    const inS = inScale.has(i);
    const isRoot = i === root;
    const [x, y] = polar(deg, 147);
    const fill = isRoot ? "rgba(255,138,0,.16)" : inS ? "#201b15" : "#0d0d10";
    const stroke = isRoot ? "rgba(255,138,0,.55)" : inS ? "rgba(255,201,138,.3)" : "rgba(255,255,255,.06)";
    const col = isRoot ? "#ffd7a3" : inS ? "#e9d8bf" : "#5f5b54";
    return (
      <g key={nm}>
        <circle cx={x} cy={y} r={18} fill={fill} stroke={stroke} strokeWidth={1} />
        <text x={x} y={y} textAnchor="middle" dominantBaseline="central" fontFamily="JetBrains Mono, monospace" fontSize={12.5} fill={col}>
          {nm}
        </text>
        {isRoot && (
          <path
            d={`M ${nf(polar(deg, 174)[0])} ${nf(polar(deg, 174)[1] - 9)} L ${nf(polar(deg, 174)[0] - 5)} ${nf(polar(deg, 174)[1] - 17)} L ${nf(polar(deg, 174)[0] + 5)} ${nf(polar(deg, 174)[1] - 17)} Z`}
            fill="#ff8a00"
            opacity={0.9}
          />
        )}
      </g>
    );
  });

  const arms = voices.map((v, idx) => {
    const ang = voiceAngle(v, scale);
    const live = v.on && v.level > 0;
    const [dx, dy] = polar(ang, 124);
    const [lx, ly] = polar(ang, 96);
    const r = 3.8 + v.level * 3.2;
    return (
      <g key={idx}>
        <line x1={lx} y1={ly} x2={dx} y2={dy} stroke={live ? "rgba(255,138,0,.4)" : "rgba(255,255,255,.08)"} strokeWidth={1.4} strokeDasharray="2 3" />
        {live && (
          <path
            d={arcPath(ang - 9, ang + 9, 164)}
            fill="none"
            stroke="url(#hr-grad)"
            strokeWidth={2 + v.level * 3}
            strokeLinecap="round"
            opacity={0.3 + v.level * 0.6}
            style={{ filter: "drop-shadow(0 0 4px rgba(255,138,0,.35))" }}
          />
        )}
        <circle cx={dx} cy={dy} r={r} fill={live ? "#ff8a00" : "#1b1b20"} stroke={live ? "#ffc98a" : "#4a4a53"} strokeWidth={1} />
        <text x={dx} y={dy} textAnchor="middle" dominantBaseline="central" fontFamily="JetBrains Mono, monospace" fontWeight={700} fontSize={8.5} fill={live ? "#0a0a0c" : "#63605a"}>
          {idx + 1}
        </text>
      </g>
    );
  });

  const poly = active
    .map((v) => {
      const [x, y] = polar(voiceAngle(v, scale), 124);
      return `${nf(x)},${nf(y)}`;
    })
    .join(" ");

  return (
    <svg viewBox="0 0 400 400" className="wheel harmony-ring" role="img" aria-label="Harmony ring">
      <defs>
        <linearGradient id="hr-grad" x1="0" y1="0" x2="1" y2="1">
          <stop offset="0" stopColor="#ffd0a0" />
          <stop offset="1" stopColor="#ff8a00" />
        </linearGradient>
        <linearGradient id="hr-bezel" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stopColor="#474753" />
          <stop offset=".16" stopColor="#26262e" />
          <stop offset=".55" stopColor="#1a1a20" />
          <stop offset="1" stopColor="#0c0c10" />
        </linearGradient>
        <radialGradient id="hr-face" cx=".5" cy=".3" r=".88">
          <stop offset="0" stopColor="#2b2b34" />
          <stop offset=".5" stopColor="#1b1b21" />
          <stop offset="1" stopColor="#0b0b0e" />
        </radialGradient>
      </defs>
      <circle cx={CX} cy={CY} r={199} fill="url(#hr-bezel)" stroke="#050507" strokeWidth={1.5} />
      <circle cx={CX} cy={CY} r={197} fill="none" stroke="rgba(255,255,255,.10)" strokeWidth={0.8} />
      <circle cx={CX} cy={CY} r={194} fill="none" stroke="rgba(255,255,255,.055)" strokeWidth={0.8} />
      <circle cx={CX} cy={CY} r={191.5} fill="none" stroke="rgba(0,0,0,.6)" strokeWidth={1.6} />
      {ticks}
      <circle cx={CX} cy={CY} r={158} fill="none" stroke="rgba(255,255,255,.045)" strokeWidth={1} />
      <circle cx={CX} cy={CY} r={102} fill="url(#hr-face)" stroke="#000" strokeWidth={1.2} />
      {poly.length > 0 && <polygon points={poly} fill="rgba(255,138,0,.035)" stroke="rgba(255,138,0,.14)" strokeWidth={1} />}
      {arms}
      {nodes}
      <text x={CX} y={CY - 17} textAnchor="middle" fontFamily="Bahnschrift, Segoe UI, sans-serif" fontWeight={700} fontSize={11.5} letterSpacing={2.8} fill="#a29c91">
        {NOTE_NAMES[root]} {scaleName.toUpperCase()}
      </text>
      <text x={CX} y={CY + 11} textAnchor="middle" fontFamily="JetBrains Mono, monospace" fontSize={18} fontWeight={500} fill="#fbf9f5">
        {chord.length > 0 ? chord.join(" · ") : "SILENT"}
      </text>
      <text x={CX} y={CY + 32} textAnchor="middle" fontFamily="Bahnschrift, Segoe UI, sans-serif" fontWeight={700} fontSize={9.5} letterSpacing={1.6} fill="#7a756c">
        {input >= 0 ? `INPUT ${noteName(input).toUpperCase()}` : "AWAITING INPUT"} · {active.length} OF 8 VOICES
      </text>
    </svg>
  );
}
