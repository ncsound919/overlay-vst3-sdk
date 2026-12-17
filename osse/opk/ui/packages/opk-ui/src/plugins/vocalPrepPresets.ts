// Per-section presets and palettes for the Vocal Prep editor.
//
// Section presets are UI-side starting points: applying one writes the
// section's parameters through the normal bridge, so the host records real
// automation. The header preset browser remains the whole-plugin program
// browser (host programs + user preset files).

export interface SectionPreset {
  name: string;
  values: Record<string, number>;
}

export const SECTION_PRESETS: Record<string, SectionPreset[]> = {
  gain: [
    { name: 'Unity', values: { gain: 0, pad: 0, in_auto: 0, stage_target: -18, out_trim: 0 } },
    { name: 'Hot source', values: { gain: -12, pad: 0, in_auto: 0 } },
    { name: 'Quiet source', values: { gain: 12, pad: 0, in_auto: 0 } },
    { name: 'Auto stage', values: { in_auto: 1, stage_target: -18 } },
  ],
  filter: [
    { name: 'Clean HPF', values: { eq1_on: 1, eq1_type: 3, eq1_freq: 80, eq1_q: 0.707 } },
    { name: 'Telephone', values: { eq1_on: 1, eq1_type: 3, eq1_freq: 300, eq8_on: 1, eq8_type: 5, eq8_freq: 4000 } },
    { name: 'Air lift', values: { eq1_on: 1, eq1_type: 3, eq1_freq: 100, eq7_on: 1, eq7_type: 2, eq7_freq: 12000, eq7_gain: 3 } },
    { name: 'Dark ribbon', values: { eq1_on: 1, eq1_type: 3, eq1_freq: 60, eq2_on: 1, eq2_freq: 120, eq2_gain: 2, eq6_on: 1, eq6_type: 2, eq6_freq: 8000, eq6_gain: -4 } },
    { name: 'Presence', values: { eq1_on: 1, eq1_type: 3, eq1_freq: 90, eq3_on: 1, eq3_freq: 1800, eq3_gain: 3, eq3_q: 1.2 } },
  ],
  noise: [
    { name: 'Off', values: { nr: 0 } },
    { name: 'Light', values: { nr: 1, amount: 30, floor: 5, nr_auto: 0 } },
    { name: 'Strong', values: { nr: 1, amount: 75, floor: 8, nr_auto: 0 } },
    { name: 'Podcast', values: { nr: 1, amount: 60, floor: 10, nr_auto: 1 } },
  ],
  mic: [
    { name: 'Neutral', values: { mic_on: 0, mic_profile: 0, mic_pattern: 0, mic_dist: 15 } },
    { name: 'SM58 live', values: { mic_on: 1, mic_profile: 10, mic_pattern: 0, mic_dist: 5 } },
    { name: 'U87 studio', values: { mic_on: 1, mic_profile: 5, mic_pattern: 0, mic_dist: 20 } },
    { name: 'Ribbon warm', values: { mic_on: 1, mic_profile: 2, mic_pattern: -0.2, mic_dist: 10 } },
    { name: 'SM57 close', values: { mic_on: 1, mic_profile: 9, mic_pattern: 0, mic_dist: 5 } },
  ],
  preamp: [
    { name: 'Clean DI', values: { pre_model: 0, pre_char: 0, pre_gain: 0, pre_h2: 0, pre_h3: 0, pre_trafo: 0 } },
    { name: 'Warm class-A', values: { pre_model: 1, pre_char: 35, pre_gain: 4, pre_h2: 5 } },
    { name: 'Tube drive', values: { pre_model: 3, pre_char: 60, pre_gain: 8, pre_h2: 15 } },
    { name: '610 push', values: { pre_model: 8, pre_char: 55, pre_gain: 6, pre_tone_lo_g: 2, pre_tone_hi_g: 2 } },
    { name: '1073 air', values: { pre_model: 9, pre_char: 40, pre_gain: 6, pre_eq_hi_g: 3, pre_eq_mid_g: 2 } },
    { name: 'Tape glue', values: { pre_model: 5, pre_char: 30, pre_trafo: 20, pre_h3: 5 } },
  ],
  resonance: [
    { name: 'Off', values: { res_on: 0 } },
    { name: 'Gentle', values: { res_on: 1, res_mode: 0, res_depth: 6, res_sens: 8, res_sharp: 4, res_speed: 40, res_mix: 100 } },
    { name: 'Surgical', values: { res_on: 1, res_mode: 0, res_depth: 12, res_sens: 4, res_sharp: 10, res_speed: 70, res_mix: 100 } },
    { name: 'Harsh tame', values: { res_on: 1, res_mode: 0, res_depth: 10, res_sens: 3, res_sharp: 8, res_speed: 70, res_mix: 100 } },
  ],
  ride: [
    { name: 'Off', values: { ride: 0 } },
    { name: 'Hold -18', values: { ride: 1, ride_auto: 0, target: -18, ride_mode: 0, ride_amount: 100, ride_range: 12 } },
    { name: 'Lift quiet', values: { ride: 1, ride_auto: 0, target: -18, ride_mode: 2, ride_amount: 100, ride_range: 18 } },
    { name: 'Broadcast', values: { ride: 1, ride_auto: 0, target: -20, attack: 5, release: 400 } },
  ],
  comp: [
    { name: 'Off', values: { comp1_on: 0, comp2_on: 0 } },
    { name: 'Vocal glue', values: { comp1_on: 1, comp1_model: 6, comp1_threshold: -22, comp1_ratio: 2, comp1_attack: 10, comp1_release: 120, comp1_mix: 70, comp2_on: 0 } },
    { name: '1176 into 2A', values: { comp1_on: 1, comp1_model: 0, comp1_threshold: -24, comp1_ratio: 4, comp1_attack: 2, comp1_release: 80, comp2_on: 1, comp2_model: 1, comp2_threshold: -16, comp2_ratio: 2, comp2_attack: 10, comp2_release: 250 } },
    { name: 'Limit', values: { comp1_on: 1, comp1_model: 4, comp1_threshold: -18, comp1_ratio: 10, comp1_attack: 1, comp1_release: 60, comp2_on: 0 } },
    { name: 'Gentle opto', values: { comp1_on: 1, comp1_model: 1, comp1_threshold: -24, comp1_ratio: 3, comp1_attack: 20, comp1_release: 300, comp2_on: 0 } },
  ],
};

/** Accent colour per mic family, applied to the mic section. */
export const MIC_PALETTES: Record<string, string> = {
  condenser: '#a98a58',
  dynamic: '#7e97a8',
  ribbon: '#a97a58',
  pencil: '#8b9c88',
  shotgun: '#858aab',
};

/** Accent colour per preamp circuit index (front-panel colours). */
export const PREAMP_PALETTES: Record<number, string> = {
  0: '#c9ced3', // Clean: Avalon M5 silver
  1: '#8a2f3a', // Warm: burgundy
  2: '#8c949c', // Iron: dark brushed steel
  3: '#9aa0a6', // Tube: grey
  4: '#5a5d61', // Tube2: black
  5: '#8a5a2e', // Tape: wood cabinet
  6: '#4a7a52', // Transformer: deep green
  7: '#7e9989',
  8: '#9a9a96', // 610: grey faceplate
  9: '#4a6fa5', // 1073: Neve vintage blue
};

/** Secondary hardware colour per preamp circuit (knob caps, jewel lamps). */
export const PREAMP_ACCENT_2: Record<number, string> = {
  0: '#d02a2a', // Avalon red LED
  1: '#e8d8b8', // Warm cream
  2: '#c07848', // Iron copper trim
  3: '#e88a3a', // Tube filament
  4: '#d88a4a', // Tube2 filament
  5: '#c9a35a', // Tape brass
  6: '#8aa878', // Transformer green highlight
  8: '#a06ab8', // 610 purple jewel
  9: '#c8392f', // Neve red knob
};

export function micFamily(profile: string): keyof typeof MIC_PALETTES {
  if (/Coles|Royer|NTR/.test(profile)) return 'ribbon';
  if (/SM57|SM58|MD441|RE20|Reporter/.test(profile)) return 'dynamic';
  if (/CMC5U|C451|ECM670/.test(profile)) return 'pencil';
  if (/CMIT5U|NTG8/.test(profile)) return 'shotgun';
  return 'condenser';
}
