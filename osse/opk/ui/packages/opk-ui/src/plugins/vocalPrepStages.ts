// Signal-flow stages for the Vocal Prep editor.
//
// Every parameter belongs to exactly one stage, so the chain cards double as
// the page selector and the knob rail can never hide a control. Smart leads the
// strip: it is the "analyze and set me up" card. The audio chain then follows
// the natural vocal order - front end (mic, preamp), cleanup (filter, noise),
// staging (gain), resonance and riding.
import type { ParamDescriptor } from '../generated/opk-params.vocal-prep.generated';

export type HeroKind =
  | 'meters'
  | 'response'
  | 'spectrum'
  | 'sphere'
  | 'hardware'
  | 'resonance'
  | 'trace'
  | 'compress';

export interface StageDef {
  id: string;
  label: string;
  title: string;
  hint: string;
  hero: HeroKind;
  /** Controls shown in the generic primary column; the rest live in the rail. */
  primary: string[];
  /** Every parameter of the stage, in signal order. */
  params: string[];
  /** The stage screen owns every control; no rail is rendered. */
  standalone?: boolean;
}

export const VOCAL_PREP_STAGES: readonly StageDef[] = [
  {
    id: 'gain',
    label: 'Gain',
    title: 'Gain staging',
    hint: 'Trim at the head of the chain.',
    hero: 'meters',
    primary: ['gain'],
    params: ['gain', 'pad', 'in_auto', 'stage_target', 'out_trim'],
    standalone: true,
  },
  {
    id: 'mic',
    label: 'Mic',
    title: 'Mic model',
    hint: 'Measured voicing, polar pattern and proximity.',
    hero: 'sphere',
    primary: [],
    params: [
      'mic_on',
      'mic_profile',
      'mic_pattern',
      'mic_dist',
      'mic_deess_freq',
      'mic_deess_amt',
      'mic_deess_q',
    ],
    standalone: true,
  },
  {
    id: 'preamp',
    label: 'Pre',
    title: 'Mic preamp',
    hint: 'Circuit models, 610 tone stack and 1073 EQ.',
    hero: 'hardware',
    primary: [],
    params: [
      'pre_model',
      'pre_gain',
      'pre_char',
      'pre_h2',
      'pre_h3',
      'pre_trafo',
      'pre_hyst',
      'pre_low_freq',
      'pre_low_gain',
      'pre_out',
      'pre_auto',
      'pre_pad',
      'pre_phase',
      'pre_tone_lo_f',
      'pre_tone_lo_g',
      'pre_tone_hi_f',
      'pre_tone_hi_g',
      'pre_eq_lo_g',
      'pre_eq_mid_f',
      'pre_eq_mid_g',
      'pre_eq_hi_g',
    ],
    standalone: true,
  },
  {
    id: 'filter',
    label: 'EQ',
    title: 'Eight-band EQ',
    hint: 'Eight bands: bell, shelf, cut and notch.',
    hero: 'response',
    primary: [],
    params: [
      'eq1_on', 'eq1_type', 'eq1_freq', 'eq1_gain', 'eq1_q',
      'eq2_on', 'eq2_type', 'eq2_freq', 'eq2_gain', 'eq2_q',
      'eq3_on', 'eq3_type', 'eq3_freq', 'eq3_gain', 'eq3_q',
      'eq4_on', 'eq4_type', 'eq4_freq', 'eq4_gain', 'eq4_q',
      'eq5_on', 'eq5_type', 'eq5_freq', 'eq5_gain', 'eq5_q',
      'eq6_on', 'eq6_type', 'eq6_freq', 'eq6_gain', 'eq6_q',
      'eq7_on', 'eq7_type', 'eq7_freq', 'eq7_gain', 'eq7_q',
      'eq8_on', 'eq8_type', 'eq8_freq', 'eq8_gain', 'eq8_q',
      'eq1_dyn_on', 'eq1_dyn_thresh', 'eq1_dyn_ratio', 'eq1_dyn_range',
      'eq2_dyn_on', 'eq2_dyn_thresh', 'eq2_dyn_ratio', 'eq2_dyn_range',
      'eq3_dyn_on', 'eq3_dyn_thresh', 'eq3_dyn_ratio', 'eq3_dyn_range',
      'eq4_dyn_on', 'eq4_dyn_thresh', 'eq4_dyn_ratio', 'eq4_dyn_range',
      'eq5_dyn_on', 'eq5_dyn_thresh', 'eq5_dyn_ratio', 'eq5_dyn_range',
      'eq6_dyn_on', 'eq6_dyn_thresh', 'eq6_dyn_ratio', 'eq6_dyn_range',
      'eq7_dyn_on', 'eq7_dyn_thresh', 'eq7_dyn_ratio', 'eq7_dyn_range',
      'eq8_dyn_on', 'eq8_dyn_thresh', 'eq8_dyn_ratio', 'eq8_dyn_range',
    ],
    standalone: true,
  },
  {
    id: 'noise',
    label: 'Noise',
    title: 'Noise reduction',
    hint: 'Spectral denoiser with an adaptive floor.',
    hero: 'spectrum',
    primary: ['amount'],
    params: ['nr', 'nr_auto', 'amount', 'floor'],
    standalone: true,
  },
  {
    id: 'resonance',
    label: 'Supress',
    title: 'Supress',
    hint: 'Track and tame narrow peaks, or hold analyzed bands.',
    hero: 'resonance',
    primary: ['res_depth'],
    params: [
      'res_on',
      'res_mode',
      'res_depth',
      'res_sens',
      'res_sharp',
      'res_speed',
      'res_mix',
      'res_lo',
      'res_hi',
    ],
    standalone: true,
  },
  {
    id: 'ride',
    label: 'V-Ride',
    title: 'V-Ride',
    hint: 'One linked gain holds the chain at the target.',
    hero: 'trace',
    primary: ['target'],
    params: [
      'ride',
      'ride_auto',
      'target',
      'attack',
      'release',
      'ride_mode',
      'ride_amount',
      'ride_range',
      'ride_detector',
    ],
    standalone: true,
  },
  {
    id: 'comp',
    label: 'Comp',
    title: 'Dual compressor',
    hint: 'Two serial SuperComp stages on the finished chain.',
    hero: 'compress',
    primary: [],
    params: [
      'comp1_on', 'comp1_model', 'comp1_threshold', 'comp1_ratio', 'comp1_attack',
      'comp1_release', 'comp1_knee', 'comp1_makeup', 'comp1_mix',
      'comp2_on', 'comp2_model', 'comp2_threshold', 'comp2_ratio', 'comp2_attack',
      'comp2_release', 'comp2_knee', 'comp2_makeup', 'comp2_mix',
    ],
    standalone: true,
  },
];

/** Metadata for one parameter from the generated schema. */
export function metaFor(
  id: string,
  descriptors: readonly ParamDescriptor[],
): ParamDescriptor | undefined {
  return descriptors.find((descriptor) => descriptor.id === id);
}
