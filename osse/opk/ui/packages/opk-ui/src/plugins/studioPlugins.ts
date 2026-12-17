// Plugins that use the shared Studio editor. Vocal Prep keeps its bespoke
// hardware editor; everything here is driven by the plugin's surface data.

export const STUDIO_PLUGIN_IDS: ReadonlySet<string> = new Set([
  'mixology',
  'overlay-channel-strip',
  'overlay-master',
  'overlay-reverb',
  'overlay-delay',
  'overlay-modulator',
  'overlay-lo-fi',
  'overlay-80',
]);
