import { useEffect, useMemo, useRef, useState } from 'react';
import { engineActions } from '../hooks/useEngine';
import { Show } from '../components/layout/Visibility';
import { MasteringRack } from '../components/mixer/MasteringRack';
import { ChannelBankBar } from '../components/mixer/ChannelBankBar';
import { describeChannelRouting, resolveMixerChannelId } from '../lib/routing';
import { mixerBanks, stripAccent } from '../lib/stripAccent';
import { useEngineState } from '../state/store';
import {
  PARAM_BY_ID,
  denormalise,
  formatParam,
  mixerParamId,
  type MixerChannelState,
  type MixerStripId,
  type MixerStripParamKey,
} from '../types/protocol';

function useParam(id: string) {
  const spec = PARAM_BY_ID[id];
  const norm = useEngineState((s) => s.params[id] ?? 0);
  const real = spec ? denormalise(spec, norm) : 0;
  return { spec, norm, real, display: spec ? formatParam(spec, real) : '—' };
}

function KnobArc({ norm, color, size = 40 }: { norm: number; color: string; size?: number }) {
  const r = (size - 6) / 2;
  const c = 2 * Math.PI * r;
  const arc = c * 0.75;
  const filled = arc * Math.max(0, Math.min(1, norm));
  const cx = size / 2;
  const cy = size / 2;
  return (
    <svg width={size} height={size} className="absolute inset-0 pointer-events-none" viewBox={`0 0 ${size} ${size}`}>
      <circle cx={cx} cy={cy} r={r} fill="none" stroke="rgba(255,255,255,0.08)" strokeWidth="2.5" strokeDasharray={`${arc} ${c}`} strokeDashoffset={-c * 0.125} strokeLinecap="round" transform={`rotate(90 ${cx} ${cy})`} />
      <circle cx={cx} cy={cy} r={r} fill="none" stroke={color} strokeWidth="2.5" strokeDasharray={`${filled} ${c}`} strokeDashoffset={-c * 0.125} strokeLinecap="round" transform={`rotate(90 ${cx} ${cy})`} style={{ filter: `drop-shadow(0 0 3px ${color}88)` }} />
    </svg>
  );
}

function EqVisualizer({ stripId }: { stripId: MixerStripId }) {
  const hpf = useParam(mixerParamId(stripId, 'hpf')).real;
  const loG = useParam(mixerParamId(stripId, 'loGain')).real;
  const lmG = useParam(mixerParamId(stripId, 'lmGain')).real;
  const lmF = useParam(mixerParamId(stripId, 'lmFreq')).real;
  const hmG = useParam(mixerParamId(stripId, 'hmGain')).real;
  const hmF = useParam(mixerParamId(stripId, 'hmFreq')).real;
  const hiG = useParam(mixerParamId(stripId, 'hiGain')).real;
  const w = 220; const h = 44; const mid = h / 2;
  const freqToX = (f: number) => { const min = Math.log10(20), max = Math.log10(20000); return ((Math.log10(Math.max(20, f)) - min) / (max - min)) * w; };
  const dbToY = (db: number) => mid - (db / 18) * (h * 0.42);
  const bell = (f: number, g: number, cf: number, q: number) => g * Math.exp(-Math.pow(Math.log2(f / cf) * q, 2));
  const shelf = (f: number, g: number, cf: number, high: boolean) => g / (1 + Math.exp((high ? -1 : 1) * (Math.log2(f / cf) * 2.2)));
  const hpfResp = (f: number) => -24 / (1 + Math.exp((Math.log2(f / Math.max(20, hpf)) * 2.8)));
  const pts: string[] = [];
  for (let i = 0; i <= 64; i++) {
    const f = 20 * Math.pow(1000, i / 64);
    const db = hpfResp(f) + shelf(f, loG, 80, false) + bell(f, lmG, lmF, 1.3) + bell(f, hmG, hmF, 1.3) + shelf(f, hiG, 10000, true);
    pts.push(`${(i / 64) * w},${Math.max(2, Math.min(h - 2, dbToY(db)))}`);
  }
  const zero = `${0},${mid} ${w},${mid}`;
  return (
    <div className="neve-eq-viz">
      <svg viewBox={`0 0 ${w} ${h}`} className="w-full h-[44px] block">
        <defs>
          <linearGradient id={`eq-fill-${stripId}`} x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="rgba(232,176,74,0.28)" />
            <stop offset="50%" stopColor="rgba(232,176,74,0.02)" />
            <stop offset="100%" stopColor="rgba(90,162,232,0.18)" />
          </linearGradient>
        </defs>
        <rect x="0" y="0" width={w} height={h} rx="3" fill="rgba(0,0,0,0.28)" />
        {[ -12,-6,0,6,12 ].map((db) => <line key={db} x1="0" x2={w} y1={dbToY(db)} y2={dbToY(db)} stroke={db===0 ? 'rgba(255,255,255,0.18)' : 'rgba(255,255,255,0.06)'} strokeWidth={db===0 ? 1 : 0.5} />)}
        {[100,1000,10000].map((f) => <line key={f} x1={freqToX(f)} x2={freqToX(f)} y1="0" y2={h} stroke="rgba(255,255,255,0.05)" strokeWidth="0.5" />)}
        <polygon points={`${pts.join(' ')} ${w},${mid} 0,${mid}`} fill={`url(#eq-fill-${stripId})`} />
        <polyline points={pts.join(' ')} fill="none" stroke="var(--mpc-console-amber-hi)" strokeWidth="1.8" strokeLinejoin="round" strokeLinecap="round" style={{ filter: 'drop-shadow(0 0 3px rgba(240,196,90,0.45))' }} />
      </svg>
      <div className="neve-eq-viz-labels"><span>20</span><span>100</span><span>1K</span><span>10K</span></div>
    </div>
  );
}

function CompMeter({ stripId }: { stripId: MixerStripId }) {
  const thr = useParam(mixerParamId(stripId, 'compThr')).norm;
  const ratio = useParam(mixerParamId(stripId, 'compRatio')).norm;
  const gr = Math.max(0, Math.min(1, (1 - thr) * (0.25 + ratio * 0.75)));
  return (
    <div className="neve-comp-meter">
      <div className="neve-comp-meter-label"><span>GR</span><span>{Math.round(gr * 18)} dB</span></div>
      <div className="neve-comp-meter-bar"><div className="neve-comp-meter-fill" style={{ width: `${gr * 100}%` }} /></div>
    </div>
  );
}

function MeterLadder({ peakL, peakR, height = 220 }: { peakL: number; peakR: number; height?: number }) {
  const segs = 32;
  const col = (peak: number, key: string) => (
    <div key={key} className="neve-meter-col" style={{ height }} aria-hidden>
      {Array.from({ length: segs }, (_, i) => {
        const t = i / segs;
        const on = peak >= t;
        const hot = t > 0.93;
        const warm = t > 0.76;
        const color = hot ? 'var(--mpc-danger)' : warm ? 'var(--mpc-console-amber)' : 'var(--mpc-console-green-hi)';
        return <span key={i} className="neve-meter-seg" style={{ backgroundColor: on ? color : 'rgba(255,255,255,0.04)', boxShadow: on ? `0 0 5px ${color}66` : undefined }} />;
      })}
    </div>
  );
  const peak = Math.max(peakL, peakR);
  return (
    <div className="neve-meter-block">
      <div className={`neve-meter-readout ${peak > 0.98 ? 'is-clip' : ''}`}>{peak > 0.98 ? 'CLIP' : `${Math.round((peak * 60) - 60)} dB`}</div>
      <div className="neve-meter"><div className="neve-meter-scale" aria-hidden>{['+6','0','-6','-12','-24','-40'].map((l) => <span key={l}>{l}</span>)}</div>{col(peakL,'l')}{col(peakR,'r')}<div className="neve-meter-scale" aria-hidden>{['+6','0','-6','-12','-24','-40'].map((l) => <span key={l}>{l}</span>)}</div></div>
      <div className="neve-meter-lr"><span>L</span><span>R</span></div>
    </div>
  );
}

function StripKnob({ stripId, paramKey, label, color, size = 'md' }: { stripId: MixerStripId; paramKey: MixerStripParamKey; label: string; color: string; size?: 'sm' | 'md' | 'lg' }) {
  const id = mixerParamId(stripId, paramKey);
  const { spec, norm, display } = useParam(id);
  if (!spec) return null;
  const angle = -135 + norm * 270;
  const defNorm = spec.log ? Math.log(Math.max(spec.def, 1e-6) / Math.max(spec.min, 1e-6)) / Math.log(spec.max / Math.max(spec.min, 1e-6)) : (spec.def - spec.min) / (spec.max - spec.min || 1);
  const px = size === 'sm' ? 34 : size === 'lg' ? 48 : 40;
  return (
    <div className={`group neve-knob-wrap ${size === 'sm' ? 'neve-knob-wrap-sm' : size === 'lg' ? 'neve-knob-wrap-lg' : ''}`}>
      <button type="button" className={`neve-knob ${size === 'sm' ? 'neve-knob-sm' : size === 'lg' ? 'neve-knob-lg' : ''} focus-ring`} aria-label={`${spec.label} ${display}`} title={`${spec.label}: ${display}`}
        onPointerDown={(e) => { e.preventDefault(); const startY = e.clientY; const startNorm = norm; engineActions.beginGesture(id); const move = (ev: PointerEvent) => { const delta = (startY - ev.clientY) / (ev.shiftKey ? 700 : 170); engineActions.setParamNormalised(id, Math.max(0, Math.min(1, startNorm + delta))); }; const up = () => { engineActions.endGesture(id); window.removeEventListener('pointermove', move); window.removeEventListener('pointerup', up); }; window.addEventListener('pointermove', move); window.addEventListener('pointerup', up); }}
        onDoubleClick={() => engineActions.setParamNormalised(id, Math.max(0, Math.min(1, defNorm)))}
        onKeyDown={(e) => { if (e.key === 'ArrowUp' || e.key === 'ArrowRight') { e.preventDefault(); engineActions.setParamNormalised(id, Math.min(1, norm + 0.02)); } if (e.key === 'ArrowDown' || e.key === 'ArrowLeft') { e.preventDefault(); engineActions.setParamNormalised(id, Math.max(0, norm - 0.02)); } }}>
        <KnobArc norm={norm} color={color} size={px} />
        <span className="neve-knob-cap" style={{ transform: `rotate(${angle}deg)`, ['--knob-color' as any]: color }}><span className="neve-knob-notch" /></span>
      </button>
      <span className="neve-knob-label" style={{ color }}>{label}</span>
      <span className="neve-knob-value">{display}</span>
    </div>
  );
}

function PanKnob({ channel }: { channel: MixerChannelState }) {
  const norm = (channel.pan + 100) / 200;
  const angle = -135 + norm * 270;
  return (
    <div className="group neve-knob-wrap neve-knob-wrap-sm">
      <button type="button" className="neve-knob neve-knob-sm focus-ring" aria-label={`${channel.name} pan ${channel.pan}`}
        onPointerDown={(e) => { e.preventDefault(); const startY = e.clientY; const start = channel.pan; const move = (ev: PointerEvent) => { const next = Math.max(-100, Math.min(100, Math.round(start + (startY - ev.clientY) * 0.8))); engineActions.setMixerChannel(channel.id, { pan: next }); }; const up = () => { window.removeEventListener('pointermove', move); window.removeEventListener('pointerup', up); }; window.addEventListener('pointermove', move); window.addEventListener('pointerup', up); }}
        onDoubleClick={() => engineActions.setMixerChannel(channel.id, { pan: 0 })}>
        <KnobArc norm={norm} color="var(--mpc-console-paper)" size={34} />
        <span className="neve-knob-cap" style={{ transform: `rotate(${angle}deg)`, ['--knob-color' as any]: 'var(--mpc-console-paper)' }}><span className="neve-knob-notch" /></span>
      </button>
      <span className="neve-knob-label" style={{ color: 'var(--mpc-console-paper)' }}>PAN</span>
      <span className="neve-knob-value">{channel.pan === 0 ? 'C' : channel.pan > 0 ? `R${channel.pan}` : `L${Math.abs(channel.pan)}`}</span>
    </div>
  );
}

function ChannelFader({ stripId, tall = false }: { stripId: MixerStripId; tall?: boolean }) {
  const id = mixerParamId(stripId, 'gain');
  const { spec, norm, display } = useParam(id);
  if (!spec) return null;
  const marks = [12, 6, 0, -6, -12, -24, -40, -60];
  return (
    <div className="group neve-fader-block">
      <div className="neve-fader-readout">{display}</div>
      <div className="neve-fader-area">
        <div className="neve-fader-scale" aria-hidden>
          {marks.map((db) => { const n = (db - spec.min) / (spec.max - spec.min); return <span key={db} className={`neve-fader-scale-mark ${db === 0 ? 'is-zero' : ''}`} style={{ bottom: `${n * 100}%` }}>{db > 0 ? `+${db}` : db}</span>; })}
        </div>
        <div role="slider" tabIndex={0} aria-label={spec.label} aria-valuemin={0} aria-valuemax={100} aria-valuenow={Math.round(norm * 100)} aria-valuetext={display} className={`neve-fader-track ${tall ? 'neve-fader-track-tall' : ''} focus-ring`}
          onPointerDown={(e) => { e.preventDefault(); const rect = (e.currentTarget as HTMLDivElement).getBoundingClientRect(); engineActions.beginGesture(id); const setFromY = (clientY: number) => engineActions.setParamNormalised(id, Math.max(0, Math.min(1, 1 - (clientY - rect.top) / rect.height))); setFromY(e.clientY); const move = (ev: PointerEvent) => setFromY(ev.clientY); const up = () => { engineActions.endGesture(id); window.removeEventListener('pointermove', move); window.removeEventListener('pointerup', up); }; window.addEventListener('pointermove', move); window.addEventListener('pointerup', up); }}
          onDoubleClick={() => engineActions.setParamNormalised(id, (0 - spec.min) / (spec.max - spec.min))}
          onKeyDown={(e) => { if (e.key === 'ArrowUp' || e.key === 'ArrowRight') { e.preventDefault(); engineActions.setParamNormalised(id, Math.min(1, norm + 0.02)); } if (e.key === 'ArrowDown' || e.key === 'ArrowLeft') { e.preventDefault(); engineActions.setParamNormalised(id, Math.max(0, norm - 0.02)); } }}>
          <div className="neve-fader-slot" />
          {Array.from({ length: 25 }, (_, i) => <div key={i} className={`neve-fader-tick ${i % 6 === 0 ? 'major' : ''}`} style={{ bottom: `${(i / 24) * 100}%` }} />)}
          <div className="neve-fader-zero" style={{ bottom: `${((0 - spec.min) / (spec.max - spec.min)) * 100}%` }} />
          <div className="neve-fader-cap" style={{ bottom: `calc(${norm * 100}% - 12px)` }}><div className="neve-fader-cap-grip" /><div className="neve-fader-cap-line" /></div>
        </div>
      </div>
      <span className="neve-silkscreen text-[8px] text-[var(--mpc-console-paper)]">FADER</span>
    </div>
  );
}

const OVERLAY_QUICK_FX = [
  { label: 'Overlay Channel Strip', match: /overlay channel strip/i, role: 'effect' as const },
  { label: 'Overlay Master', match: /overlay master/i, role: 'effect' as const },
  { label: 'Custom Studio Tape', match: /custom studio tape|overlay.*tape/i, role: 'effect' as const },
  { label: 'DynEq', match: /dyneq|param eq/i, role: 'effect' as const },
];

const INSERT_TYPES = [
  { value: '', label: 'Empty' },
  { value: 'comp', label: 'Comp' },
  { value: 'sat', label: 'Sat' },
  { value: 'crush', label: 'Crush' },
] as const;

function FxSlots({ channel, max }: { channel: MixerChannelState; max: 2 | 4 }) {
  const [open, setOpen] = useState(false);
  const pluginHost = useEngineState((s) => s.pluginHost);
  const isMaster = channel.id === 'master';
  const channelIndex = channel.id.startsWith('ch-') ? Number(channel.id.slice(3)) - 1 : -1;
  const globalHosted = pluginHost.hosted.filter((h) => h.role === 'effect' && (h.mixerChannel ?? -1) < 0);
  const channelHosted = channelIndex >= 0
    ? pluginHost.hosted.filter((h) => h.role === 'effect' && h.mixerChannel === channelIndex)
    : [];
  const hostedEffects = isMaster ? globalHosted : [];
  const slots = channel.inserts.slice(0, max);
  const effectPlugins = pluginHost.plugins.filter((p) => !p.isInstrument);
  const activeCount = isMaster
    ? hostedEffects.filter((h) => !h.bypassed).length
    : slots.filter((slot) => slot.enabled && slot.type).length + channelHosted.filter((h) => !h.bypassed).length;
  const setInsertType = (idx: number, type: string) => {
    const name = INSERT_TYPES.find((t) => t.value === type)?.label ?? 'Empty';
    const next = channel.inserts.map((slot, i) => (i === idx ? { ...slot, type, name, enabled: type !== '' } : slot));
    engineActions.setMixerChannel(channel.id, { inserts: next });
  };
  const toggleInsert = (idx: number) => {
    const next = channel.inserts.map((slot, i) => (i === idx ? { ...slot, enabled: !slot.enabled } : slot));
    engineActions.setMixerChannel(channel.id, { inserts: next });
  };
  const loadHostedInsert = (idx: number, pluginId: string) => {
    const id = `mix-${channel.id}-ins-${idx + 1}-${pluginId.replace(/[^a-zA-Z0-9]/g, '').slice(0, 12)}-${Date.now()}`;
    engineActions.loadVst3(id, pluginId, 'effect', channelIndex, idx);
  };
  const setSlotValue = (idx: number, value: string) => {
    if (value.startsWith('vst3:')) loadHostedInsert(idx, value.slice(5));
    else setInsertType(idx, value);
  };
  return (
    <div className="neve-fx-slots">
      <div className="flex items-center gap-1">
      <button type="button" className="neve-section-toggle flex-1" onClick={(e) => { e.stopPropagation(); setOpen((v) => !v); }}>
        <span className="neve-section-label !mb-0 !pb-0 !border-0">INSERTS / FX <span className="neve-fx-count">{activeCount}/{max}</span></span>
        <span className="neve-section-toggle-caret">{open ? '▾' : '▸'}</span>
      </button>
      <button type="button" className="text-[8px] px-1 rounded border border-[var(--mpc-console-metal)] text-[var(--mpc-console-paper-2)] hover:border-[var(--mpc-console-amber)]" onClick={(e) => { e.stopPropagation(); engineActions.selectWorkspace('fx'); }} title="Open FX rack for detailed editing">FX →</button>
      </div>
      {open && (
        <div className="flex flex-col gap-1 mt-1">
          {hostedEffects.slice(0, max).map((h, idx) => (
            <button key={h.instanceId} type="button" className={`neve-fx-slot ${!h.bypassed ? 'neve-fx-slot-active' : ''}`}
              onClick={(e) => { e.stopPropagation(); engineActions.setVst3Bypass(h.instanceId, !h.bypassed); }}
              onDoubleClick={(e) => { e.stopPropagation(); engineActions.setVst3Editor(h.instanceId, true); }}
              onContextMenu={(e) => { e.preventDefault(); e.stopPropagation(); engineActions.unloadVst3(h.instanceId); }}
              title={`${h.name} — click bypass, double-click editor, right-click unload`}>
              <span className="neve-fx-slot-num">{idx + 1}</span>
              <span className="neve-fx-slot-name">{h.name}</span>
              <span className={`neve-fx-slot-led ${!h.bypassed ? 'on' : ''}`} />
            </button>
          ))}
          {isMaster && hostedEffects.length === 0 && slots.map((slot, idx) => {
            const active = slot.enabled && slot.name !== 'Empty';
            return (
              <div key={slot.id} className={`neve-fx-slot ${active ? 'neve-fx-slot-active' : ''}`} title={isMaster ? 'Load VST3 effects from FX workspace or scan plugins' : 'Per-channel hosted inserts pending engine wiring; use FX workspace for global chain'}>
                <span className="neve-fx-slot-num">{idx + 1}</span>
                <span className="neve-fx-slot-name">{slot.name === 'Empty' ? (isMaster ? 'Empty — load VST3' : 'Empty') : slot.name}</span>
                <span className={`neve-fx-slot-led ${active ? 'on' : ''}`} />
              </div>
            );
          })}
          {!isMaster && slots.map((slot, idx) => {
            const hosted = channelHosted.find((h) => h.insertSlot === idx);
            if (hosted) {
              return (
                <button key={hosted.instanceId} type="button"
                  className={`neve-fx-slot ${!hosted.bypassed ? 'neve-fx-slot-active' : ''}`}
                  onClick={(e) => { e.stopPropagation(); engineActions.setVst3Bypass(hosted.instanceId, !hosted.bypassed); }}
                  onDoubleClick={(e) => { e.stopPropagation(); engineActions.setVst3Editor(hosted.instanceId, true); }}
                  onContextMenu={(e) => { e.preventDefault(); e.stopPropagation(); engineActions.unloadVst3(hosted.instanceId); }}
                  title={`${hosted.name} — click bypass, double-click editor, right-click unload`}>
                  <span className="neve-fx-slot-num">{idx + 1}</span>
                  <span className="neve-fx-slot-name">{hosted.name}</span>
                  <span className={`neve-fx-slot-led ${!hosted.bypassed ? 'on' : ''}`} />
                </button>
              );
            }
            const active = slot.enabled && !!slot.type;
            return (
              <div key={slot.id || `ins-${idx}`} className={`neve-fx-slot ${active ? 'neve-fx-slot-active' : ''}`} title="Built-in or hosted VST3 channel insert">
                <span className="neve-fx-slot-num">{idx + 1}</span>
                <select
                  className="neve-fx-slot-name bg-transparent border border-[var(--mpc-console-metal)] rounded text-[8px] text-[var(--mpc-console-paper-2)] px-0.5"
                  value={slot.type ?? ''}
                  onClick={(e) => e.stopPropagation()}
                  onChange={(e) => { e.stopPropagation(); setSlotValue(idx, e.target.value); }}>
                  {INSERT_TYPES.map((t) => <option key={t.value || 'empty'} value={t.value} className="bg-[var(--mpc-console-ink)]">{t.label}</option>)}
                  {effectPlugins.length > 0 && (
                    <optgroup label="VST3 Effects">
                      {effectPlugins.map((p) => <option key={p.id} value={`vst3:${p.id}`} className="bg-[var(--mpc-console-ink)]">{p.name}</option>)}
                    </optgroup>
                  )}
                </select>
                <button type="button" className="p-0 border-0 bg-transparent" onClick={(e) => { e.stopPropagation(); toggleInsert(idx); }} title="Enable/bypass insert">
                  <span className={`neve-fx-slot-led ${active ? 'on' : ''}`} />
                </button>
              </div>
            );
          })}
          {isMaster && (
          <div className="flex flex-wrap gap-1 mt-1">
            {OVERLAY_QUICK_FX.map((fx) => {
              const plugin = pluginHost.plugins.find((p) => fx.match.test(p.name));
              const loaded = plugin ? hostedEffects.find((h) => h.pluginId === plugin.id) : undefined;
              return (
                <QuickFxButton
                  key={fx.label}
                  short={fx.label.replace('Overlay ', '').replace('Custom Studio ', '')}
                  active={!!loaded && !loaded.bypassed}
                  disabled={!plugin}
                  title={plugin ? (loaded ? `Click bypass ${fx.label} · double-click editor` : `Load ${fx.label}`) : `${fx.label} not found — scan VST3 folders`}
                  onToggle={() => {
                    if (!plugin) return;
                    if (loaded) { engineActions.setVst3Bypass(loaded.instanceId, !loaded.bypassed); return; }
                    engineActions.loadVst3(`mix-fx-${plugin.id.replace(/[^a-zA-Z0-9]/g, '').slice(0, 16)}-${Date.now()}`, plugin.id, 'effect');
                  }}
                  onOpenEditor={() => { if (loaded) engineActions.setVst3Editor(loaded.instanceId, true); }}
                />
              );
            })}
          </div>
          )}
        </div>
      )}
    </div>
  );
}

/**
 * Master quick-FX chip: click toggles/loads, double-click opens the editor
 * (same gesture as every other hosted insert in the console).
 */
function QuickFxButton({
  short,
  active,
  disabled,
  title,
  onToggle,
  onOpenEditor,
}: {
  short: string;
  active: boolean;
  disabled: boolean;
  title: string;
  onToggle: () => void;
  onOpenEditor: () => void;
}) {
  return (
    <button
      type="button"
      className={`text-[8px] px-1 rounded border ${active ? 'border-[var(--mpc-ok)] text-[var(--mpc-ok)]' : disabled ? 'border-[#333] text-[#666]' : 'border-[var(--mpc-console-metal)] text-[var(--mpc-console-paper-2)] hover:border-[var(--mpc-console-amber)]'}`}
      disabled={disabled}
      onClick={(e) => { e.stopPropagation(); onToggle(); }}
      onDoubleClick={(e) => { e.stopPropagation(); onOpenEditor(); }}
      title={title}
    >
      {short}
    </button>
  );
}

function RouteButtons({ channel }: { channel: MixerChannelState }) {
  const routes = [
    { id: 'A', active: channel.sendA > 0.01, on: () => engineActions.setMixerChannel(channel.id, { sendA: channel.sendA > 0 ? 0 : 0.35 }) },
    { id: 'B', active: channel.sendB > 0.01, on: () => engineActions.setMixerChannel(channel.id, { sendB: channel.sendB > 0 ? 0 : 0.35 }) },
    { id: 'M', active: !channel.mute, on: () => engineActions.setMixerChannel(channel.id, { mute: !channel.mute }) },
  ] as const;
  return (
    <div className="neve-route-row">
      {routes.map((r) => (
        <button key={r.id} type="button" className={`neve-route-btn ${r.active ? 'neve-route-btn-on' : ''}`} onClick={(e) => { e.stopPropagation(); r.on(); }} title={`Route ${r.id}`}>{r.id}</button>
      ))}
    </div>
  );
}

function ChannelStrip({ channel, selected, onSelect, index }: { channel: MixerChannelState; selected: boolean; onSelect: () => void; index: number }) {
  const stripId = channel.id as MixerStripId;
  const [showStrip, setShowStrip] = useState(false);
  const [showAux, setShowAux] = useState(false);
  const sequencer = useEngineState((s) => s.sequencer);
  const mixer = useEngineState((s) => s.mixer);
  const routeLabel = describeChannelRouting(channel, sequencer, mixer);
  const selectedPattern = sequencer.patterns.find((p) => p.id === sequencer.selectedPatternId) ?? null;
  // Same colour language as Perform: pad channels wear their pad's bank
  // colour, program channels wear the routed pattern's colour.
  const accent = stripAccent(channel, sequencer, mixer);
  const accentTitle = accent.kind === 'pad'
    ? `Pad ${accent.tag} · bank ${accent.tag[0]} colour (matches Perform)`
    : accent.kind === 'program'
      ? 'Program colour (matches Playlist and Piano Roll)'
      : `${channel.name} · ${channel.source}`;
  return (
    <div className={`neve-strip ${selected ? 'neve-strip-selected' : ''}`} onClick={onSelect} title={accentTitle}>
      <span aria-hidden className="neve-strip-accent" style={{ backgroundColor: accent.color }} />
      <div className="neve-strip-screw-row"><span className="neve-screw" /><span className="neve-screw" /></div>
      <div className="neve-strip-simple-name">
        <span className="neve-channel-num" style={{ color: accent.color, borderColor: accent.soft }}>{String(index + 1).padStart(2, '0')}</span>
        <span className="neve-strip-name-main" style={{ color: accent.color }}>{channel.name}</span>
        <span className="neve-strip-accent-tag" style={{ color: accent.color, borderColor: accent.soft }}>{accent.tag}</span>
      </div>
      <div className="px-1 -mt-0.5 mb-0.5 flex items-center gap-1">
        <span className="text-[8px] text-[var(--mpc-console-muted)] truncate flex-1" title={`Routed: ${routeLabel}`}>{routeLabel}</span>
        {selectedPattern && resolveMixerChannelId(selectedPattern.channelId, mixer) !== channel.id && (
          <button type="button" className="text-[8px] px-1 rounded border border-[var(--mpc-console-metal)] text-[var(--mpc-console-paper-2)] hover:border-[var(--mpc-console-amber)]" onClick={(e) => { e.stopPropagation(); engineActions.upsertPattern({ ...selectedPattern, channelId: channel.id }); }} title={`Route "${selectedPattern.name}" here`}>Route</button>
        )}
      </div>

      <div className="neve-eq-section">
        <button type="button" className="neve-section-toggle" onClick={(e) => { e.stopPropagation(); setShowStrip((v) => !v); }}>
          <span className="neve-section-label !mb-0 !pb-0 !border-0">CHANNEL STRIP</span>
          <span className="neve-section-toggle-caret">{showStrip ? '▾' : '▸'}</span>
        </button>
        <div className="mt-1 cursor-pointer" onClick={(e) => { e.stopPropagation(); setShowStrip((v) => !v); }} title={showStrip ? 'Hide channel strip controls' : 'Show channel strip controls'}>
          <EqVisualizer stripId={stripId} />
        </div>
        <div className="mt-1">
          <CompMeter stripId={stripId} />
        </div>
        {showStrip && (
          <>
            <div className="grid grid-cols-2 gap-x-2 gap-y-1 justify-items-center mt-1">
              <StripKnob stripId={stripId} paramKey="hpf" label="HPF" color="var(--mpc-console-paper-hi)" size="sm" />
              <StripKnob stripId={stripId} paramKey="drive" label="DRIVE" color="var(--mpc-danger)" size="sm" />
              <StripKnob stripId={stripId} paramKey="hiGain" label="HI G" color="var(--mpc-danger)" />
              <StripKnob stripId={stripId} paramKey="hiFreq" label="HI F" color="var(--mpc-danger)" size="sm" />
              <StripKnob stripId={stripId} paramKey="hmGain" label="HM G" color="var(--mpc-info)" />
              <StripKnob stripId={stripId} paramKey="hmFreq" label="HM F" color="var(--mpc-info)" size="sm" />
              <StripKnob stripId={stripId} paramKey="lmGain" label="LM G" color="var(--mpc-ok)" />
              <StripKnob stripId={stripId} paramKey="lmFreq" label="LM F" color="var(--mpc-ok)" size="sm" />
              <StripKnob stripId={stripId} paramKey="loGain" label="LO G" color="var(--mpc-console-amber)" />
              <StripKnob stripId={stripId} paramKey="loFreq" label="LO F" color="var(--mpc-console-amber)" size="sm" />
            </div>
            <div className="flex justify-center gap-3 mt-1">
              <StripKnob stripId={stripId} paramKey="compThr" label="THRESH" color="var(--mpc-console-paper-hi)" size="sm" />
              <StripKnob stripId={stripId} paramKey="compRatio" label="RATIO" color="var(--mpc-console-paper-hi)" size="sm" />
            </div>
          </>
        )}
      </div>

      <FxSlots channel={channel} max={4} />

      <div className="neve-sends-section">
        <button type="button" className="neve-section-toggle" onClick={(e) => { e.stopPropagation(); setShowAux((v) => !v); }}>
          <span className="neve-section-label !mb-0 !pb-0 !border-0">AUX / PAN / ROUTE</span>
          <span className="neve-section-toggle-caret">{showAux ? '▾' : '▸'}</span>
        </button>
        {showAux && (
          <div className="mt-1">
            <div className="flex justify-between items-start gap-0.5 mb-1 px-0.5">
              <SendKnob label="AUX A" value={channel.sendA} onChange={(v) => engineActions.setMixerChannel(channel.id, { sendA: v })} color="var(--mpc-console-paper)" />
              <SendKnob label="AUX B" value={channel.sendB} onChange={(v) => engineActions.setMixerChannel(channel.id, { sendB: v })} color="var(--mpc-console-blue-hi)" />
              <PanKnob channel={channel} />
            </div>
            <RouteButtons channel={channel} />
          </div>
        )}
      </div>

      <div className="neve-btn-bank">
        <button type="button" className={`neve-btn ${channel.mute ? 'neve-btn-mute' : ''}`} onClick={(e) => { e.stopPropagation(); engineActions.setMixerChannel(channel.id, { mute: !channel.mute }); }}><span className={`neve-btn-led ${channel.mute ? 'on-red' : ''}`} />MUTE</button>
        <button type="button" className={`neve-btn ${channel.solo ? 'neve-btn-solo' : ''}`} onClick={(e) => { e.stopPropagation(); engineActions.setMixerChannel(channel.id, { solo: !channel.solo }); }}><span className={`neve-btn-led ${channel.solo ? 'on-amber' : ''}`} />SOLO</button>
        <button type="button" className={`neve-btn ${channel.eqBypass ? 'neve-btn-bypass' : ''}`} onClick={(e) => { e.stopPropagation(); engineActions.setMixerChannel(channel.id, { eqBypass: !channel.eqBypass }); }}><span className={`neve-btn-led ${channel.eqBypass ? 'on-blue' : ''}`} />EQ</button>
        <button type="button" className={`neve-btn ${channel.insertBypass ? 'neve-btn-bypass' : ''}`} onClick={(e) => { e.stopPropagation(); engineActions.setMixerChannel(channel.id, { insertBypass: !channel.insertBypass }); }}><span className={`neve-btn-led ${channel.insertBypass ? 'on-blue' : ''}`} />INS</button>
        <button type="button" className="neve-btn" onClick={(e) => { e.stopPropagation(); engineActions.selectMixerChannel(channel.id); engineActions.selectWorkspace('fx'); }} title="Open FX rack for this channel"><span className="neve-btn-led" />FX</button>
      </div>

      <div className="neve-fader-meters pt-0.5">
        <MeterLadder peakL={channel.peakL} peakR={channel.peakR} height={112} />
        <ChannelFader stripId={stripId} />
      </div>
      {selected && (
        <Show section="mixer.analyzer">
          <ChannelSpan channel={channel} />
        </Show>
      )}
      <div className="neve-strip-screw-row"><span className="neve-screw" /><span className="neve-screw" /></div>
    </div>
  );
}

function SendKnob({ label, value, onChange, color }: { label: string; value: number; onChange: (v: number) => void; color: string }) {
  const norm = Math.max(0, Math.min(1, value));
  const angle = -135 + norm * 270;
  return (
    <div className="group neve-knob-wrap neve-knob-wrap-sm">
      <button type="button" className="neve-knob neve-knob-sm focus-ring" aria-label={`Send ${label} ${Math.round(norm * 100)}%`}
        onPointerDown={(e) => { e.preventDefault(); const startY = e.clientY; const start = norm; const move = (ev: PointerEvent) => onChange(Math.max(0, Math.min(1, start + (startY - ev.clientY) / 120))); const up = () => { window.removeEventListener('pointermove', move); window.removeEventListener('pointerup', up); }; window.addEventListener('pointermove', move); window.addEventListener('pointerup', up); }}
        onDoubleClick={() => onChange(0)}>
        <KnobArc norm={norm} color={color} size={34} />
        <span className="neve-knob-cap" style={{ transform: `rotate(${angle}deg)`, ['--knob-color' as any]: color }}><span className="neve-knob-notch" /></span>
      </button>
      <span className="neve-knob-label" style={{ color }}>{label}</span>
      <span className="neve-knob-value">{Math.round(norm * 100)}%</span>
    </div>
  );
}

function ChannelSpan({ channel }: { channel: MixerChannelState }) {
  const mixer = useEngineState((s) => s.mixer);
  const all = useMemo(() => [...mixer.channels, ...mixer.buses, mixer.master], [mixer.channels, mixer.buses, mixer.master]);
  const fallbackProfile = useMemo(() => {
    const seed = channel.id.split('').reduce((a, c) => a + c.charCodeAt(0), 0);
    return Array.from({ length: 24 }, (_, i) => {
      const f = i / 23;
      const tilt = /kick|bass/i.test(channel.name) ? Math.exp(-f * 3.2) : /hat|air|fx|ret/i.test(channel.name) ? Math.exp(-(1 - f) * 2.4) : Math.exp(-Math.abs(f - 0.38) * 2.2);
      const wobble = 0.75 + 0.25 * Math.sin(f * 12 + seed * 0.3);
      return Math.max(0.05, tilt * wobble);
    });
  }, [channel.id, channel.name]);
  const energy = Math.max(channel.peakL, channel.peakR, channel.rmsL, channel.rmsR);
  const bands = channel.spectrum?.length === 24 ? channel.spectrum : fallbackProfile.map((p) => Math.min(1, p * (0.15 + energy * 1.35)));
  const corr = typeof channel.correlation === 'number' ? Math.max(-1, Math.min(1, channel.correlation)) : 1 - Math.abs(channel.peakL - channel.peakR) / Math.max(0.001, channel.peakL + channel.peakR + 0.02);
  const overlap = bands.map((v, i) => {
    let clash = 0;
    for (const other of all) {
      if (other.id === channel.id || other.mute) continue;
      const oEnergy = Math.max(other.peakL, other.peakR, other.rmsL, other.rmsR);
      const oSeed = other.id.split('').reduce((a, c) => a + c.charCodeAt(0), 0);
      const oBands = other.spectrum?.length === 24 ? other.spectrum : Array.from({ length: 24 }, (_, j) => {
        const f = j / 23;
        const oTilt = /kick|bass/i.test(other.name) ? Math.exp(-f * 3.2) : /hat|air|fx|ret/i.test(other.name) ? Math.exp(-(1 - f) * 2.4) : Math.exp(-Math.abs(f - 0.38) * 2.2);
        const oWobble = 0.75 + 0.25 * Math.sin(f * 12 + oSeed * 0.3);
        return Math.min(1, Math.max(0.05, oTilt * oWobble) * (0.15 + oEnergy * 1.35));
      });
      clash += Math.min(v, oBands[i] ?? 0);
    }
    return Math.min(1, clash / 2.2);
  });
  const peakDb = Math.round((Math.max(0.0001, Math.max(channel.peakL, channel.peakR)) * 60) - 60);
  const rmsDb = Math.round((Math.max(0.0001, (channel.rmsL + channel.rmsR) / 2) * 60) - 60);
  const clashPct = Math.round((overlap.reduce((a, b) => a + b, 0) / overlap.length) * 100);
  return (
    <div className="neve-span" title="SPAN-lite: fast levels, spectrum, correlation, overlap. Wired to Mixology.">
      <div className="neve-span-head">
        <span>SPAN / MIXOLOGY</span>
        <span className={clashPct > 45 ? 'text-[var(--mpc-console-red-hi)]' : 'text-[var(--mpc-console-green-hi)]'}>{clashPct}% OV</span>
      </div>
      <div className="neve-span-screen relative">
        {energy < 0.001 && (
          <div className="pointer-events-none absolute inset-0 z-10 grid place-items-center font-mono-tech text-[9px] uppercase tracking-[0.16em] text-[var(--t-dim)]">
            no signal
          </div>
        )}
        <svg viewBox="0 0 120 44" preserveAspectRatio="none" className="w-full h-full block">
          <defs>
            <linearGradient id={`span-fill-${channel.id}`} x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="var(--mpc-console-blue-hi)" stopOpacity="0.9" />
              <stop offset="100%" stopColor="var(--mpc-info)" stopOpacity="0.15" />
            </linearGradient>
            <linearGradient id={`span-clash-${channel.id}`} x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="var(--mpc-console-red-hi)" stopOpacity="0.95" />
              <stop offset="100%" stopColor="var(--mpc-console-red-hi)" stopOpacity="0.05" />
            </linearGradient>
          </defs>
          {[0,1,2,3].map((i) => <line key={i} x1="0" x2="120" y1={8 + i * 9} y2={8 + i * 9} stroke="rgba(255,255,255,0.06)" strokeWidth="0.5" />)}
          {[0,1,2,3,4,5].map((i) => <line key={i} x1={i * 24} x2={i * 24} y1="0" y2="44" stroke="rgba(255,255,255,0.05)" strokeWidth="0.5" />)}
          {bands.map((v, i) => {
            const w = 120 / bands.length;
            const h = v * 36;
            return <rect key={`b-${i}`} x={i * w + 0.3} y={40 - h} width={Math.max(1.5, w - 0.8)} height={h} fill={`url(#span-fill-${channel.id})`} opacity="0.8" />;
          })}
          {overlap.map((v, i) => {
            const w = 120 / bands.length;
            const h = v * 34;
            return h > 1.2 ? <rect key={`o-${i}`} x={i * w + 0.3} y={40 - h} width={Math.max(1.5, w - 0.8)} height={h} fill={`url(#span-clash-${channel.id})`} opacity="0.55" /> : null;
          })}
          <polyline fill="none" stroke="var(--mpc-lcd-ink)" strokeWidth="0.8" points={bands.map((v, i) => `${(i / (bands.length - 1)) * 120},${40 - v * 36}`).join(' ')} />
          <line x1={60 + corr * 20 * ((channel.peakR - channel.peakL) / Math.max(0.001, channel.peakL + channel.peakR + 0.02))} y1="2" x2={60} y2="6" stroke="var(--mpc-console-amber)" strokeWidth="1" />
        </svg>
      </div>
      <div className="neve-span-readout">
        <span>PK {peakDb}dB</span>
        <span>RMS {rmsDb}dB</span>
        <span>C {Math.round(corr * 100)}%</span>
      </div>
    </div>
  );
}

function OutstageKnob({ id, label, color }: { id: string; label: string; color: string }) {
  const p = useParam(id);
  if (!p.spec) return null;
  const angle = -135 + p.norm * 270;
  return (
    <div className="neve-knob-cell !gap-0.5"
      onPointerDown={(e) => { e.preventDefault(); const startY = e.clientY; const start = p.norm; const move = (ev: PointerEvent) => { const n = Math.max(0, Math.min(1, start + (startY - ev.clientY) / 150)); engineActions.setParamNormalised(id, n); }; const up = () => { window.removeEventListener('pointermove', move); window.removeEventListener('pointerup', up); }; window.addEventListener('pointermove', move); window.addEventListener('pointerup', up); }}
      onDoubleClick={() => engineActions.setParamReal(id, p.spec!.def)}
      title={`${p.spec.label}: ${p.display}`}>
      <div className="neve-knob !w-8 !h-8"><KnobArc norm={p.norm} color={color} size={32} /><div className="neve-knob-tick" style={{ transform: `rotate(${angle}deg)` }} /></div>
      <span className="neve-knob-label text-[9px]">{label}</span>
      <span className="neve-knob-val text-[9px]">{p.display}</span>
    </div>
  );
}

function OutputStagePanel() {
  const mode = useParam('master.character');
  const deemph = useParam('outstage.deemphasis');
  const os = useParam('outstage.osFactor');
  const filterMode = useParam('filter.mode');

  return (
    <div className="neve-master-controls">
      <div className="neve-section-label">OUTPUT STAGE</div>
      <div className="flex gap-1 mb-1.5">
        {(['CLEAN', 'MPC3000', 'DRIVEN'] as const).map((label, i) => (
          <button key={label} type="button"
            className={`neve-btn text-[9px] !px-1.5 !py-0.5 flex-1 ${Math.round(mode.real) === i ? 'neve-btn-bypass' : ''}`}
            onClick={(e) => { e.stopPropagation(); engineActions.setParamReal('master.character', i); }}>
            <span className={`neve-btn-led ${Math.round(mode.real) === i ? 'on-amber' : ''}`} />{label}
          </button>
        ))}
      </div>
      <div className="grid grid-cols-4 gap-1">
        <OutstageKnob id="outstage.drive" label="DRIVE" color="var(--mpc-danger)" />
        <OutstageKnob id="outstage.reconFc" label="RECON" color="var(--mpc-console-amber)" />
        <OutstageKnob id="outstage.noise" label="NOISE" color="var(--mpc-muted)" />
        <OutstageKnob id="outstage.crosstalk" label="XTALK" color="var(--mpc-muted)" />
      </div>
      <div className="flex gap-1 mt-1.5">
        <button type="button" className={`neve-btn text-[9px] !px-1.5 !py-0.5 flex-1 ${deemph.real > 0.5 ? 'neve-btn-bypass' : ''}`}
          onClick={(e) => { e.stopPropagation(); engineActions.setParamReal('outstage.deemphasis', deemph.real > 0.5 ? 0 : 1); }}>
          <span className={`neve-btn-led ${deemph.real > 0.5 ? 'on-blue' : ''}`} />DE-EMP
        </button>
        <button type="button" className="neve-btn text-[9px] !px-1.5 !py-0.5 flex-1"
          onClick={(e) => { e.stopPropagation(); const cur = Math.round(os.real); const next = cur === 0 ? 4 : cur === 4 ? 8 : 0; engineActions.setParamReal('outstage.osFactor', next); }}
          title={`OS factor: ${Math.round(os.real) === 0 ? 'Auto' : Math.round(os.real) + 'x'}`}>
          OS {Math.round(os.real) === 0 ? 'AUTO' : `${Math.round(os.real)}X`}
        </button>
        <button type="button"
          className={`neve-btn text-[9px] !px-1.5 !py-0.5 flex-1 ${filterMode.real > 0.5 ? 'neve-btn-bypass' : ''}`}
          onClick={(e) => { e.stopPropagation(); engineActions.setParamReal('filter.mode', filterMode.real > 0.5 ? 0 : 1); }}
          title="Authentic fixed-point SVF or enhanced 2x oversampled TPT">
          <span className={`neve-btn-led ${filterMode.real > 0.5 ? 'on-blue' : ''}`} />
          FILTER {filterMode.real > 0.5 ? 'ENH' : 'AUTH'}
        </button>
      </div>
    </div>
  );
}

const INSIGHT_MODES = ['levels', 'spectrum', 'stereo', 'loudness', 'mixology'] as const;
type InsightMode = (typeof INSIGHT_MODES)[number];

function MasterVisualizer({ channel }: { channel: MixerChannelState }) {
  const mixer = useEngineState((s) => s.mixer);
  const [mode, setMode] = useState<InsightMode>('levels');
  const [zoom, setZoom] = useState(false);
  const peak = Math.max(channel.peakL, channel.peakR);
  const rms = (channel.rmsL + channel.rmsR) / 2;
  const corr = typeof channel.correlation === 'number' ? Math.max(0, Math.min(1, (channel.correlation + 1) / 2)) : 1 - Math.abs(channel.peakL - channel.peakR) / Math.max(0.001, channel.peakL + channel.peakR);
  const bal = (channel.peakR - channel.peakL) / Math.max(0.001, channel.peakL + channel.peakR);
  const bands = channel.spectrum?.length ? Array.from({ length: 16 }, (_, i) => {
    const src = channel.spectrum!;
    const pos = (i / 15) * (src.length - 1);
    const lo = Math.floor(pos); const hi = Math.min(src.length - 1, lo + 1); const t = pos - lo;
    return Math.max(0.02, Math.min(1, src[lo] * (1 - t) + src[hi] * t));
  }) : Array.from({ length: 16 }, (_, i) => {
    const f = i / 15;
    const shape = 0.55 + 0.35 * Math.sin(f * Math.PI) + 0.1 * Math.sin(f * 6.2);
    return Math.max(0.02, Math.min(1, (peak * 0.7 + rms * 0.5) * shape * (1 - Math.abs(f - 0.35) * 0.25)));
  });
  const h = zoom ? 180 : 110;
  const db = (v: number) => Math.round((Math.max(0.0001, v) * 60) - 60);
  return (
    <div className={`neve-insight ${zoom ? 'neve-insight-zoom' : ''}`}>
      <div className="neve-insight-head">
        <span className="neve-section-label !mb-0 !pb-0 !border-0">INSIGHT / VISUALIZER</span>
        <div className="flex items-center gap-1">
          <button type="button" className={`neve-insight-mode ${zoom ? 'on' : ''}`} onClick={(e) => { e.stopPropagation(); setZoom((v) => !v); }}>{zoom ? 'CLOSE' : 'ZOOM'}</button>
        </div>
      </div>
      <div className="neve-insight-modes">
        <button type="button" className="neve-insight-mode on" onClick={(e) => { e.stopPropagation(); setMode(INSIGHT_MODES[(INSIGHT_MODES.indexOf(mode) + 1) % INSIGHT_MODES.length]); }} title="Cycle visualizer mode">{mode.toUpperCase()}</button>
      </div>
      <div className="neve-insight-screen" style={{ height: h }}>
        {mode === 'levels' && (
          <div className="flex h-full gap-3 p-2">
            {[
              { label: 'L PK', v: channel.peakL, c: 'var(--mpc-console-green-hi)' },
              { label: 'R PK', v: channel.peakR, c: 'var(--mpc-console-green-hi)' },
              { label: 'L RMS', v: channel.rmsL, c: 'var(--mpc-info)' },
              { label: 'R RMS', v: channel.rmsR, c: 'var(--mpc-info)' },
            ].map((mtr) => (
              <div key={mtr.label} className="flex-1 flex flex-col items-center gap-1">
                <div className="text-[7px] font-mono-tech text-[var(--mpc-console-paper-lo)]">{db(mtr.v)}dB</div>
                <div className="relative w-full flex-1 bg-black/35 rounded-sm border border-white/5 overflow-hidden">
                  <div className="absolute bottom-0 left-0 right-0 rounded-sm" style={{ height: `${Math.max(2, mtr.v * 100)}%`, background: `linear-gradient(180deg, var(--mpc-danger) 0%, var(--mpc-console-amber) 18%, ${mtr.c} 35%, ${mtr.c} 100%)`, boxShadow: `0 0 8px ${mtr.c}55` }} />
                </div>
                <div className="text-[6px] font-mono-tech text-[var(--mpc-console-muted)]">{mtr.label}</div>
              </div>
            ))}
            <div className="w-px bg-white/10" />
            <div className="flex-[1.2] flex flex-col justify-center gap-1 font-mono-tech text-[8px] text-[var(--mpc-console-paper-2)]">
              <div>PEAK <span className="text-[var(--mpc-console-paper-3)]">{db(peak)} dBFS</span></div>
              <div>RMS <span className="text-[var(--mpc-info)]">{db(rms)} dBFS</span></div>
              <div>CORR <span className="text-[var(--mpc-console-green-hi)]">{corr.toFixed(2)}</span></div>
              <div>BAL <span className="text-[var(--mpc-console-amber)]">{bal > 0.02 ? `R ${Math.round(bal*100)}` : bal < -0.02 ? `L ${Math.round(Math.abs(bal)*100)}` : 'C'}</span></div>
            </div>
          </div>
        )}
        {mode === 'spectrum' && (
          <div className="h-full p-2 flex flex-col">
            <div className="flex-1 flex items-end gap-[2px]">
              {bands.map((v, i) => (
                <div key={i} className="flex-1 rounded-t-[1px]" style={{ height: `${Math.max(4, v * 100)}%`, background: i > 13 ? 'var(--mpc-danger)' : i > 10 ? 'var(--mpc-console-amber)' : 'var(--mpc-console-green-hi)', boxShadow: '0 0 6px rgba(115,198,111,0.2)' }} />
              ))}
            </div>
            <div className="flex justify-between text-[6px] font-mono-tech text-[var(--mpc-console-muted)] mt-1"><span>20</span><span>200</span><span>1K</span><span>5K</span><span>20K</span></div>
          </div>
        )}
        {mode === 'stereo' && (
          <div className="h-full p-2 flex flex-col gap-2 justify-center">
            <div className="text-[7px] font-mono-tech text-[var(--mpc-console-muted)] flex justify-between"><span>L</span><span>CORRELATION / BALANCE</span><span>R</span></div>
            <div className="relative h-5 bg-black/35 rounded border border-white/5">
              <div className="absolute top-0 bottom-0 w-px left-1/2 bg-white/20" />
              <div className="absolute top-1 bottom-1 w-2 rounded-sm bg-[var(--mpc-console-amber)] shadow-[0_0_8px_rgba(232,176,74,0.5)]" style={{ left: `calc(${50 + bal * 40}% - 4px)` }} />
            </div>
            <div className="grid grid-cols-2 gap-2 font-mono-tech text-[8px]">
              <div className="bg-black/20 rounded p-1.5 border border-white/5"><div className="text-[var(--mpc-console-muted)] text-[6px]">CORR</div><div className="text-[var(--mpc-console-green-hi)]">{corr.toFixed(3)}</div></div>
              <div className="bg-black/20 rounded p-1.5 border border-white/5"><div className="text-[var(--mpc-console-muted)] text-[6px]">WIDTH</div><div className="text-[var(--mpc-info)]">{Math.round((1 - corr * 0.5) * 100)}%</div></div>
            </div>
          </div>
        )}
        {mode === 'loudness' && (
          <div className="h-full p-2 flex flex-col gap-2 justify-center font-mono-tech">
            {[
              { label: 'MOMENTARY', v: Math.max(rms, peak * 0.85), c: 'var(--mpc-console-green-hi)' },
              { label: 'SHORT TERM', v: rms * 0.95 + peak * 0.1, c: 'var(--mpc-info)' },
              { label: 'INTEGRATED', v: rms * 0.9, c: 'var(--mpc-console-amber)' },
            ].map((r) => (
              <div key={r.label}>
                <div className="flex justify-between text-[6px] text-[var(--mpc-console-muted)] mb-0.5"><span>{r.label}</span><span style={{ color: r.c }}>{db(r.v)} LUFS</span></div>
                <div className="h-2 bg-black/35 rounded-sm border border-white/5 overflow-hidden"><div className="h-full rounded-sm" style={{ width: `${Math.max(2, r.v * 100)}%`, background: r.c }} /></div>
              </div>
            ))}
          </div>
        )}
        {mode === 'mixology' && (() => {
          const chans = [...mixer.channels, ...mixer.buses];
          const rows = chans.map((c) => {
            const energy = Math.max(c.peakL, c.peakR, c.rmsL, c.rmsR);
            const seed = c.id.split('').reduce((a, ch) => a + ch.charCodeAt(0), 0);
            const prof = c.spectrum?.length ? Array.from({ length: 16 }, (_, i) => {
              const pos = (i / 15) * (c.spectrum!.length - 1); const lo = Math.floor(pos); const hi = Math.min(c.spectrum!.length - 1, lo + 1); const t = pos - lo;
              return c.spectrum![lo] * (1 - t) + c.spectrum![hi] * t;
            }) : Array.from({ length: 16 }, (_, i) => {
              const f = i / 15;
              const tilt = /kick|bass/i.test(c.name) ? Math.exp(-f * 3.2) : /hat|air|fx|ret/i.test(c.name) ? Math.exp(-(1 - f) * 2.4) : Math.exp(-Math.abs(f - 0.38) * 2.2);
              return Math.max(0.05, tilt * (0.75 + 0.25 * Math.sin(f * 12 + seed * 0.3))) * (0.15 + energy * 1.35);
            });
            let clash = 0;
            for (const o of chans) {
              if (o.id === c.id || o.mute) continue;
              const oe = Math.max(o.peakL, o.peakR, o.rmsL, o.rmsR);
              const oSeed = o.id.split('').reduce((a, ch) => a + ch.charCodeAt(0), 0);
              const oProf = o.spectrum?.length ? Array.from({ length: 16 }, (_, i) => {
                const pos = (i / 15) * (o.spectrum!.length - 1); const lo = Math.floor(pos); const hi = Math.min(o.spectrum!.length - 1, lo + 1); const t = pos - lo;
                return o.spectrum![lo] * (1 - t) + o.spectrum![hi] * t;
              }) : Array.from({ length: 16 }, (_, i) => {
                const f = i / 15;
                const tilt = /kick|bass/i.test(o.name) ? Math.exp(-f * 3.2) : /hat|air|fx|ret/i.test(o.name) ? Math.exp(-(1 - f) * 2.4) : Math.exp(-Math.abs(f - 0.38) * 2.2);
                return Math.max(0.05, tilt * (0.75 + 0.25 * Math.sin(f * 12 + oSeed * 0.3))) * (0.15 + oe * 1.35);
              });
              clash += prof.reduce((acc, v, i) => acc + Math.min(v, oProf[i]), 0) / 16;
            }
            return { id: c.id, name: c.name, color: c.color, energy, clash: Math.min(1, clash / 2.5), peakDb: Math.round((Math.max(0.0001, Math.max(c.peakL, c.peakR)) * 60) - 60) };
          }).sort((a, b) => b.clash - a.clash || b.energy - a.energy).slice(0, zoom ? 10 : 5);
          return (
            <div className="h-full p-2 flex flex-col gap-1 font-mono-tech overflow-hidden">
              <div className="flex justify-between text-[6px] text-[var(--mpc-console-muted)] mb-0.5"><span>MIXOLOGY COLLISION MAP</span><span>FAST LEVEL / OVERLAP</span></div>
              {rows.map((r) => (
                <div key={r.id} className="grid grid-cols-[52px_1fr_34px] items-center gap-1.5">
                  <span className="text-[7px] truncate" style={{ color: r.color }}>{r.name}</span>
                  <div className="h-2 bg-black/35 rounded-sm border border-white/5 overflow-hidden relative">
                    <div className="absolute inset-y-0 left-0 bg-[var(--mpc-info)]/70" style={{ width: `${Math.max(2, r.energy * 100)}%` }} />
                    <div className="absolute inset-y-0 left-0 bg-[var(--mpc-console-red-hi)]/55" style={{ width: `${Math.max(0, r.clash * 100)}%` }} />
                  </div>
                  <span className={`text-[7px] text-right ${r.clash > 0.45 ? 'text-[var(--mpc-console-red-hi)]' : 'text-[var(--mpc-console-green-hi)]'}`}>{r.peakDb}dB</span>
                </div>
              ))}
              <div className="mt-auto text-[6px] text-[var(--mpc-console-muted)]">Blue=level, Red=sonic overlap. Wired from channel SPANs.</div>
            </div>
          );
        })()}
      </div>
    </div>
  );
}

function BusStrip({ channel, selected, onSelect }: { channel: MixerChannelState; selected: boolean; onSelect: () => void }) {
  const norm = Math.max(0, Math.min(1, (channel.gainDb - (-60)) / (12 - (-60))));
  const marks = [12, 6, 0, -6, -12, -24, -40, -60];
  return (
    <div className={`neve-strip ${selected ? 'neve-strip-selected' : ''}`} onClick={onSelect} style={{ minWidth: 104 }}>
      <div className="neve-strip-screw-row"><span className="neve-screw" /><span className="neve-screw" /></div>
      <div className="neve-strip-simple-name">
        <span className="neve-strip-name-main" style={{ color: channel.color }}>{channel.name}</span>
      </div>
      <div className="neve-section-label">AUX RETURN</div>
      <div className="px-1 mb-1 flex items-center justify-center">
        <PanKnob channel={channel} />
      </div>
      <div className="neve-fader-meters pt-0.5">
        <MeterLadder peakL={channel.peakL} peakR={channel.peakR} height={112} />
        <div className="group neve-fader-block">
          <div className="neve-fader-readout">{channel.gainDb.toFixed(1)} dB</div>
          <div className="neve-fader-area">
            <div className="neve-fader-scale" aria-hidden>
              {marks.map((db) => { const n = (db - (-60)) / (12 - (-60)); return <span key={db} className={`neve-fader-scale-mark ${db === 0 ? 'is-zero' : ''}`} style={{ bottom: `${n * 100}%` }}>{db > 0 ? `+${db}` : db}</span>; })}
            </div>
            <div role="slider" tabIndex={0} aria-label={`${channel.name} gain`} className="neve-fader-track focus-ring"
              onPointerDown={(e) => { e.preventDefault(); const rect = (e.currentTarget as HTMLDivElement).getBoundingClientRect(); const setFromY = (clientY: number) => { const n = Math.max(0, Math.min(1, 1 - (clientY - rect.top) / rect.height)); engineActions.setMixerChannel(channel.id, { gainDb: -60 + n * 72 }); }; setFromY(e.clientY); const move = (ev: PointerEvent) => setFromY(ev.clientY); const up = () => { window.removeEventListener('pointermove', move); window.removeEventListener('pointerup', up); }; window.addEventListener('pointermove', move); window.addEventListener('pointerup', up); }}
              onDoubleClick={() => engineActions.setMixerChannel(channel.id, { gainDb: 0 })}>
              <div className="neve-fader-slot" />
              {Array.from({ length: 25 }, (_, i) => <div key={i} className={`neve-fader-tick ${i % 6 === 0 ? 'major' : ''}`} style={{ bottom: `${(i / 24) * 100}%` }} />)}
              <div className="neve-fader-zero" style={{ bottom: `${((0 - (-60)) / 72) * 100}%` }} />
              <div className="neve-fader-cap" style={{ bottom: `calc(${norm * 100}% - 12px)` }}><div className="neve-fader-cap-grip" /><div className="neve-fader-cap-line" /></div>
            </div>
          </div>
          <span className="neve-silkscreen text-[8px] text-[var(--mpc-console-paper)]">FADER</span>
        </div>
      </div>
      <div className="neve-btn-bank mt-1">
        <button type="button" className={`neve-btn ${channel.mute ? 'neve-btn-mute' : ''}`} onClick={(e) => { e.stopPropagation(); engineActions.setMixerChannel(channel.id, { mute: !channel.mute }); }}><span className={`neve-btn-led ${channel.mute ? 'on-red' : ''}`} />MUTE</button>
      </div>
      {selected && (
        <Show section="mixer.analyzer">
          <ChannelSpan channel={channel} />
        </Show>
      )}
      <div className="neve-strip-screw-row"><span className="neve-screw" /><span className="neve-screw" /></div>
    </div>
  );
}

function MasterStrip({ channel, selected, onSelect }: { channel: MixerChannelState; selected: boolean; onSelect: () => void }) {
  const stripId = 'master' as MixerStripId;
  const pluginHost = useEngineState((s) => s.pluginHost);
  const [tape, setTape] = useState(true);
  const [dim, setDim] = useState(false);
  const [mono, setMono] = useState(false);
  const [showControlRoom, setShowControlRoom] = useState(false);
  // Opening the editor is deferred so the load can land first; a user who
  // leaves the mixer before then must not get an editor popped over the next
  // screen, so the pending open dies with the strip.
  const tapeEditorTimerRef = useRef(0);
  useEffect(() => () => window.clearTimeout(tapeEditorTimerRef.current), []);
  const openTapePlugin = () => {
    const next = !tape;
    setTape(next);
    if (!next) return;
    const plugin = pluginHost.plugins.find((p) => p.id === 'vst3:overlay:custom-tape') ?? pluginHost.plugins.find((p) => p.name.toLowerCase().includes('overlay custom tape'));
    if (!plugin) {
      if (!pluginHost.scanned && !pluginHost.scanning) engineActions.scanVst3();
      return;
    }
    const existing = pluginHost.hosted.find((h) => h.pluginId === plugin.id && h.role === 'effect');
    const instanceId = existing?.instanceId ?? 'vst3-tape-overlay';
    if (!existing) engineActions.loadVst3(instanceId, plugin.id, 'effect');
    window.clearTimeout(tapeEditorTimerRef.current);
    tapeEditorTimerRef.current = window.setTimeout(
      () => engineActions.setVst3Editor(instanceId, true),
      existing ? 0 : 450,
    );
  };
  return (
    <div className={`neve-strip neve-master-strip ${selected ? 'neve-strip-selected' : ''}`} onClick={onSelect}>
      <div className="neve-strip-screw-row"><span className="neve-screw" /><span className="neve-screw" /></div>
      <div className="neve-strip-simple-name neve-strip-simple-name-master">
        <span className="neve-strip-name-main !text-[13px] !tracking-[0.2em] !text-[var(--mpc-console-paper-3)]">MASTER BUS</span>
      </div>

      <div className="neve-master-grid">
        <Show section="mixer.analyzer">
        <MasterVisualizer channel={channel} />
        </Show>
        <button type="button" className="neve-section-toggle px-1" onClick={(e) => { e.stopPropagation(); setShowControlRoom((v) => !v); }}>
          <span className="neve-section-label !mb-0 !pb-0 !border-0">CONTROL ROOM</span>
          <span className="neve-section-toggle-caret">{showControlRoom ? '▾' : '▸'}</span>
        </button>
        {showControlRoom && (
          <>
            <div className="neve-master-controls">
              <div className="neve-section-label">CONTROL ROOM</div>
              <div className="grid grid-cols-3 gap-1.5">
                <button type="button" className={`neve-btn neve-btn-wide ${dim ? 'neve-btn-solo' : ''}`} onClick={(e) => { e.stopPropagation(); setDim(!dim); }}><span className={`neve-btn-led ${dim ? 'on-amber' : ''}`} />DIM</button>
                <button type="button" className={`neve-btn neve-btn-wide ${mono ? 'neve-btn-solo' : ''}`} onClick={(e) => { e.stopPropagation(); setMono(!mono); }}><span className={`neve-btn-led ${mono ? 'on-amber' : ''}`} />MONO</button>
                <button type="button" className={`neve-btn neve-btn-wide ${tape ? 'neve-btn-bypass' : ''}`} onClick={(e) => { e.stopPropagation(); openTapePlugin(); }} title="Open Overlay Custom Tape"><span className={`neve-btn-led ${tape ? 'on-blue' : ''}`} />TAPE</button>
              </div>
            </div>
          </>
        )}
      </div>

      <div className="neve-fader-meters pt-0.5">
        <MeterLadder peakL={channel.peakL} peakR={channel.peakR} height={180} />
        <ChannelFader stripId={stripId} tall />
      </div>
      <div className="neve-strip-screw-row"><span className="neve-screw" /><span className="neve-screw" /></div>
    </div>
  );
}

type MixerView = 'channels' | 'buses' | 'master';

const MIXER_VIEWS: { id: MixerView; label: string; hint: string }[] = [
  { id: 'channels', label: 'Channels', hint: 'Input channels, 8 per bank' },
  { id: 'buses', label: 'Buses', hint: 'Aux returns and what feeds them' },
  { id: 'master', label: 'Master', hint: 'Master output, mastering chain and Mixology' },
];

function MasterPage() {
  const master = useEngineState((s) => s.mixer.master);
  const selected = useEngineState((s) => s.mixer.selectedChannelId === s.mixer.master.id);
  return (
    <div className="flex min-h-full flex-wrap items-start gap-3 pb-1">
      <MasterStrip
        channel={master}
        selected={selected}
        onSelect={() => engineActions.selectMixerChannel(master.id)}
      />
      <div className="flex min-w-[220px] flex-1 basis-[280px] flex-col gap-2">
        <MasteringRack />
        {/* The page exists for these, so they are not behind a preference. */}
        <OutputStagePanel />
        <FxSlots channel={master} max={2} />
      </div>
    </div>
  );
}

/** One aux return with the channels feeding it (AUX A → bus-a, AUX B → bus-b). */
function BusReturn({ bus }: { bus: MixerChannelState }) {
  const mixer = useEngineState((s) => s.mixer);
  const sequencer = useEngineState((s) => s.sequencer);
  const sendField: 'sendA' | 'sendB' | null =
    bus.id === 'bus-a' ? 'sendA' : bus.id === 'bus-b' ? 'sendB' : null;
  const sources = sendField ? mixer.channels.filter((c) => c[sendField] > 0.001) : [];
  return (
    <section className="neve-bus-page" aria-label={`${bus.name} return`}>
      <div className="flex items-start gap-2">
        <BusStrip
          channel={bus}
          selected={mixer.selectedChannelId === bus.id}
          onSelect={() => engineActions.selectMixerChannel(bus.id)}
        />
        <div className="flex min-w-0 flex-1 flex-col gap-1">
          <div className="neve-section-label !mb-0 text-left">SENDS → {bus.name}</div>
          {sendField === null ? (
            <p className="font-mono-tech text-[9px] leading-snug text-[var(--mpc-console-muted)]">
              No send bus mapped to this return yet.
            </p>
          ) : sources.length === 0 ? (
            <p className="font-mono-tech text-[9px] leading-snug text-[var(--mpc-console-muted)]">
              Nothing feeding {bus.name} — raise {sendField === 'sendA' ? 'AUX A' : 'AUX B'} on a channel strip.
            </p>
          ) : (
            sources.map((ch) => (
              <div key={ch.id} className="flex items-center gap-2">
                <span
                  className="w-16 shrink-0 truncate font-mono-tech text-[9px]"
                  style={{ color: stripAccent(ch, sequencer, mixer).color }}
                  title={`${ch.name} · ${ch.source}`}
                >
                  {ch.name}
                </span>
                <SendKnob
                  label={sendField === 'sendA' ? 'AUX A' : 'AUX B'}
                  value={ch[sendField]}
                  onChange={(v) => engineActions.setMixerChannel(ch.id, { [sendField]: v } as Partial<MixerChannelState>)}
                  color={bus.color}
                />
              </div>
            ))
          )}
          <p className="mt-auto font-mono-tech text-[9px] text-[var(--mpc-console-muted)]">
            Return patched to MASTER · {sources.length} channel{sources.length === 1 ? '' : 's'} feeding
          </p>
        </div>
      </div>
    </section>
  );
}

function BusesPage() {
  const mixer = useEngineState((s) => s.mixer);
  return (
    <div className="flex min-h-full flex-col gap-2 pb-1">
      <div className="flex flex-wrap items-center gap-2 px-1 font-mono-tech text-[10px] text-[var(--mpc-console-muted)]">
        <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">buses</span>
        <span>{mixer.buses.length} aux returns · fed by the AUX A / AUX B knobs</span>
      </div>
      <div className="flex flex-wrap items-start gap-2">
        {mixer.buses.map((bus) => <BusReturn key={bus.id} bus={bus} />)}
        {mixer.buses.length === 0 && (
          <p className="font-mono-tech text-[10px] text-[var(--mpc-console-muted)]">No aux returns exposed by the engine.</p>
        )}
      </div>
    </div>
  );
}

function EmptyBank({ label, exposed }: { label: string; exposed: number }) {
  return (
    <div className="flex min-h-[220px] flex-col items-center justify-center gap-2 rounded-lg border border-dashed border-[rgba(255,255,255,0.1)] p-6 text-center font-mono-tech text-[10px] leading-relaxed text-[var(--mpc-console-muted)]">
      <div className="text-[11px] uppercase tracking-[0.18em] text-[var(--mpc-console-paper-2)]">bank {label} · no channels</div>
      <p className="max-w-md">
        The engine exposes {exposed} channel{exposed === 1 ? '' : 's'}, so the pager can only fill the first eight.
      </p>
    </div>
  );
}

export function MixerWorkspace() {
  const mixer = useEngineState((s) => s.mixer);
  const [view, setView] = useState<MixerView>('channels');
  const [pageIndex, setPageIndex] = useState(0);
  const selected = useMemo(
    () => [...mixer.channels, ...mixer.buses, mixer.master].find((c) => c.id === mixer.selectedChannelId),
    [mixer.channels, mixer.buses, mixer.master, mixer.selectedChannelId],
  );
  const banks = useMemo(() => mixerBanks(mixer.channels.length), [mixer.channels.length]);
  const bank = banks[Math.min(pageIndex, banks.length - 1)] ?? banks[0];
  const pageChannels = mixer.channels.slice(bank.start, bank.end);

  return (
    <div className="flex h-full min-h-0 flex-col">
      <div className="mb-1 flex flex-wrap items-center gap-x-3 gap-y-1 px-1 py-1 font-mono-tech text-[10px] text-[var(--mpc-console-muted)]">
        <span className="panel-heading !text-[11px]">Console</span>
        <div role="tablist" aria-label="Mixer pages" className="flex items-center gap-1">
          {MIXER_VIEWS.map((item) => (
            <button
              key={item.id}
              type="button"
              role="tab"
              aria-selected={view === item.id}
              title={item.hint}
              onClick={() => setView(item.id)}
              className={[
                'rounded px-2 py-0.5 uppercase tracking-[0.08em] transition-colors',
                view === item.id
                  ? 'bg-[var(--mpc-console-amber)] text-[var(--mpc-console-ink)]'
                  : 'text-[var(--mpc-console-paper-2)] hover:text-[var(--mpc-console-paper-hi)]',
              ].join(' ')}
            >
              {item.label}
            </button>
          ))}
        </div>
        <span className="h-3 w-px bg-[var(--mpc-border)]" />
        <span>DSP LAT {mixer.latencySamples ?? 0} smp / {(mixer.latencyMs ?? 0).toFixed(2)} ms</span>
        {selected && <><span className="h-3 w-px bg-[var(--mpc-border)]" /><span className="text-[var(--mpc-champagne)]">{selected.name}</span></>}
      </div>

      {view === 'channels' && (
        <ChannelBankBar
          banks={banks}
          current={bank.index}
          liveCount={mixer.channels.length}
          onSelect={setPageIndex}
        />
      )}

      <div className="neve-console min-h-0 flex-1 overflow-auto rounded-lg p-2">
        {view === 'channels' && (
          pageChannels.length > 0 ? (
            <div className="flex min-h-full items-start gap-2 pb-1">
              {pageChannels.map((ch, offset) => (
                <ChannelStrip
                  key={ch.id}
                  channel={ch}
                  index={bank.start + offset}
                  selected={mixer.selectedChannelId === ch.id}
                  onSelect={() => engineActions.selectMixerChannel(ch.id)}
                />
              ))}
            </div>
          ) : (
            <EmptyBank label={bank.label} exposed={mixer.channels.length} />
          )
        )}
        {view === 'buses' && <BusesPage />}
        {view === 'master' && <MasterPage />}
      </div>
    </div>
  );
}
