# EQ hardware modes

`eq_hw_mode` changes the EQ band laws without changing the 8-band layout:

0. Modern (default)
1. Pultec EQP-1A
2. Neve 1073
3. SSL 4000 E
4. API 550A

The implementation is in `src/dsp/EqHardware.h` (profiles and mapping) and
`src/dsp/EightBandEq.h` (per-band application). The mode is applied after the
host parameters are clamped, so UI values can sit between detents while the
audio uses the nearest hardware setting.

## Scope

This is a **behavioural** model of the published control ranges:

- switched frequency detents (Pultec, Neve, API),
- gain ranges and gain steps,
- shelf/cut Q values and proportional-Q laws,
- the fixed 1073 mid Q and fixed 12 kHz high shelf.

It is **not** a circuit-level emulation. The following are deliberately out of
scope and would need measured units or a nonlinear solver:

- Pultec tube makeup amplifier and transformer,
- Neve input/output transformers, inductor self-resonance and parasitics,
- SSL VCAs, output stage and console crosstalk,
- API 2520 op-amp clipping and output transformer.

The modern Dynamics, Auto Gain and per-band dynamic EQ still run in every
mode.

## Mode details

### Modern

No transformation. The eight bands keep continuous frequency, gain and Q.

### Pultec EQP-1A

Passive program EQ with a tube makeup stage.

| Section | Points | Range | Model |
|---|---|---|---|
| Low shelf boost/cut | 20, 30, 60, 100 Hz | boost 13.5 dB, cut 17.5 dB | broad shelf (Q 0.55) |
| High peak boost | 3, 4, 5, 8, 10, 12, 16 kHz | 18 dB at sharp, ~9 dB at broad | bell, Q follows the bandwidth knob (0.4–3) |
| High shelf attenuate | 5, 10, 20 kHz | 16 dB | shelf |

Two measured EQP-1A behaviours are modelled explicitly:

- The low-cut network turns over about **half an octave above** the boost
  network even though both share one selector. In the model a negative
  Low Shelf moves its frequency by ×√2.
- Bandwidth trades shape for gain. The sharpest setting reaches ~9 dB more
  maximum high boost than the broadest, so positive Bell gain is scaled by
  the bandwidth position.

Because the low boost and low cut are separate controls on the real unit,
two bands at the same low frequency reproduce the classic Pultec dip/peak
trick.

### Neve 1073

Class-A inductor EQ.

| Section | Points | Range | Model |
|---|---|---|---|
| Low shelf | 35, 60, 110, 220 Hz | ±16 dB | Q 0.707 |
| Mid bell | 360, 700, 1600, 3200, 4800, 7200 Hz | ±18 dB | fixed Q 1.25 |
| High shelf | 12 kHz (fixed) | ±16 dB | Q 0.707 |
| HPF | 50, 80, 160, 300 Hz | 3rd order on hardware | 12/24 dB/oct cut, Q 0.707 |

A measured 1073-revival circuit reports a mid-band Q of ~1.25–1.28 at
700 Hz. UA also notes that the effective Q rises with centre frequency
(the band behaves closer to constant bandwidth than constant Q); this build
keeps one fixed Q and does not model that drift.

### SSL 4000 E

Console 4-band with continuously variable pots. One mode covers the family:
the Black/242 gain range and the G-series proportional Q are used.

| Band | Range | Model |
|---|---|---|
| LF | 30–450 Hz | shelf or bell, Q 0.707 |
| LMF | 200–2500 Hz | proportional Q |
| HMF | 600–7000 Hz | proportional Q |
| HF | 1.5–16 kHz | shelf or bell, Q 0.707 |
| HPF/LPF | 16–350 Hz / 3–22 kHz | cut bands |

Bell Q maps the full gain range onto the Black/242 range:
`0.5 + 3.5 * (|gain| / 18)`, trimmed by the Q knob and clamped to 0.5–4.
Brown/02 uses ±15 dB and Q 0.5–2.5; Black/242 uses ±18 dB and Q 0.5–4, and
the mode uses the wider Black range. Frequencies are continuous (the
hardware uses pots), but each band is clamped to its console range above
(Bell/Notch to the two mid bands, 200 Hz–7 kHz).

Note that the 18 dB/octave HPF is not modelled: the cut bands use the
engine's 12 or 24 dB/octave slopes.

### API 550A

Discrete 3-band EQ with the 2520 op amp.

| Band | Points |
|---|---|
| LF | 30, 40, 50, 100, 200, 300, 400 Hz |
| MF | 200, 400, 600, 800, 1500, 3000, 5000 Hz |
| HF | 2500, 5000, 7000, 10000, 12500, 15000, 20000 Hz |

Gain is limited to ±12 dB and quantised to the real detents: 0, 2, 4, 6, 9,
12 dB. Q is proportional with a power law fitted to API's own description
(a 2 dB move at 200 Hz spans roughly 20 Hz–2 kHz, and the curve narrows from
about three octaves at 2 dB to one octave at 12 dB):

```
t = clamp((|gain| - 2) / 10, 0, 1)
Q = 0.1 + 1.1 * t^1.5        # 0.1 at 2 dB, ~0.38 at 6 dB, 1.2 at 12 dB
```

The Q knob trims the result, and cut curves are 20% narrower than boost
curves (reciprocal behaviour). The official API page lists seven frequency
centres per band (21 points); some emulations expose five per band.

## Front-panel colors

The EQ screen skin follows the real control surfaces:

| Mode | Panel | Knobs / caps |
|---|---|---|
| Pultec EQP-1A | blue-grey hammered metal, cream silkscreen | black Bakelite, cream pointer |
| Neve 1073 | vintage blue | black plastic with shades of blue on top; red input-gain knob |
| SSL 4000 E | black console metal | lighter grey in Black/242 mode; HF red, HMF green, LMF blue, LF black |
| API 550A | black faceplate | blue pot and pointers, red filter lamp |

The SSL four-band cap scheme is repeated across the eight generic bands
(LF, LMF, HMF, HF, LF, ...). Everything else in the screen - panel gradient,
section titles, graph, chips, knob face/pointer/ticks - is driven from the
same per-mode tokens in `styles.css`, so switching modes re-skins the whole
control section rather than only the accents.

The mode selector shows only the letter tokens **M/P/N/S/A** (Modern,
Pultec, Neve, SSL, API), each in its hardware color; the full name is in the
tooltip and accessible label.

Selecting the 1073, 610 or Clean preamp applies a full control-area
colorway, not just a token:

- **1073**: Neve vintage blue faceplate, blue-capped knobs, red accents.
- **610**: grey faceplate, black knobs, purple jewel-lamp accent.
- **Clean**: Avalon M5 brushed aluminum (deliberately darker than chrome),
  dark-on-metal controls, red LED accent.
- **Iron**: dark brushed steel with copper trim.
- **Tape**: woodgrain cabinet, ivory controls and brass trim.
- **Warm**: burgundy panel with cream Bakelite knobs.
- **Transformer**: deep green with a brass pointer.
- **Tube / Tube2**: one grey chassis, one black chassis, both with a warm
  filament accent.

The colorway covers the faceplate, section panels, tabs, knob faces/pointers
and text. It is scoped to the faceplate, so the spectrum display keeps the
default rack palette. Other preamp models keep the default finish.

## Surface materials

The editor carries a small "craft" layer that adds physical detail without
any raster assets, so the embedded UI bundle stays self-contained and renders
the same offline:

- **Film grain** - `feTurbulence` fractal noise drives the alpha channel of a
  black rect, so the layer only darkens the surface. It is stacked on the
  chassis, the chain cards, the stage screens, the preamp faceplate and the
  model tokens.
- **Brushed metal** - 1px vertical hatching over a vertical gradient, with a
  wide diagonal specular sweep on the chassis.
- **Light falloff** - a soft key light at the top, a vignette toward the
  corners, and an inset top highlight plus bottom shadow on every plate.
- **Machined details** - four screw heads and a specular sweep on the preamp
  faceplate corners, and inset bevels on the section bays.
- **Wood** - a second, horizontally stretched turbulence adds real fibres to
  the Tape cabinet.

All of it is CSS: `--craft-grain`, `--craft-wood` and `--craft-screw` in
`styles.css`. Nothing runs per frame, so the meters and graphs keep the
audio-thread budget untouched.

## Sources

- Pultec EQP-1A manual (Vintage Windings mirror):
  <https://vintagewindings.com/gen%20pop/8299543VW8335/ProAudio1/Pultec%20EQP-1A%20Equalizer%20Manual%203.pdf>
- Pulse Techniques EQP-1A product comparison:
  <https://pulsetechniques.com/pages/compare>
- Neve 1073/1084 user manual:
  <https://technicalaudio.com/pdf/Neve/Neve_1073_1084_User_Manual_Issue5.pdf>
- AMS Neve 1073 product/history pages:
  <https://ams-neve.com/consoles/history-of-1073>
- SSL Revival 4000 user guide and E-Series EQ module page:
  <https://solidstatelogic.com/assets/uploads/downloads/Revival%204000%20User%20Guide%20V1.1.pdf>,
  <https://solidstatelogic.com/products/e-series-eq-module>
- Waves SSL E-Channel manual (band ranges):
  <https://assets.wavescdn.com/pdf/plugins/ssl-e-channel.pdf>
- API 550A product page and manual:
  <https://apiaudio.com/product/550a-discrete-3-band-eq/>,
  <https://apiaudio.com/docs/brochures/br550a.pdf>
- "Versions of API 550 Equalizer" (proportional-Q history):
  <https://archive.org/download/api_API_550_Equalizer_Versions/API_550_Equalizer_Versions.pdf>
- Access Analog, "The Pultec EQP-1A" (bandwidth, cut-turnover and passive
  network): <https://accessanalog.com/pultec-eqp1a-passive-eq-explained-2>
- Sound On Sound, Pulse Techniques EQP-1A review with Audio Precision plots
  (half-octave cut offset, 9 dB bandwidth-dependent gain):
  <https://www.soundonsound.com/reviews/pulse-techniques-eqp-1a>
- UA Neve 1073 manual (mid Q rises with centre frequency) and UA API 500
  Series EQ manual: <https://help.uaudio.com/hc/en-us/articles/4419497223188>,
  <https://help.uaudio.com/hc/en-us/articles/32524771071636>
- Gearstrings, WA-273 MKII technical deep dive (measured Q at 120 Hz,
  700 Hz and 3.2 kHz): <https://gearstrings.com/gear-reviews/digging-deeper-dec-15-ex-1>
- SSL Native and Waves SSL E manuals (band ranges, Q ranges):
  <https://solidstatelogic.com/assets/uploads/downloads/plug-ins/SSL%20Native%20v6.5%20-%20User%20Guide.pdf>
- Pultec WDF thesis, A. Barrera (2023), including the measured EQP-1A curves:
  <https://zenodo.org/records/8382764>
- Front-panel colors: Sound On Sound Pultec review ("blue-grey front
  panel"), Vintage King Neve 1073 page (vintage blue, black knobs with blue
  tops), UA SSL 4000 E manual (HF red / HMF green / LMF blue / LF brown or
  black, lighter grey knobs in Black mode), SSL console manual, Vintage
  Technology Archive and Perfect Circuit API 550A pages (blue pot and
  pointers, red filter light).

No original hardware measurements were taken for this implementation. Where
a law is not published (the exact API Q-versus-gain curve, the SSL gain-to-Q
tracking, the 1073 Q drift with frequency) the value is a documented
approximation fitted to the sources above and should be labelled as such in
reviews.
