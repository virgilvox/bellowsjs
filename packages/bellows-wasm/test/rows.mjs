/*
 * The unit rows, shared by test/parity.mjs (the double module against the TypeScript) and
 * test/float-identity.mjs (the float build against its own baseline), so both play the same
 * scores.
 *
 * Each engine row is one channel playing three overlapping notes with params off their defaults,
 * one param changed while all three sound, and the notes released. Each effect row runs a
 * TypeScript VA chord into the effect, params off their defaults and one changed mid-render. A row
 * may give its own `notes`, a list of `changes` ([seconds, name, value]) in place of `change`,
 * `seconds`, and a channel `gain`.
 */

export const SECONDS = 0.8;
export const NOTES = [
  { t: 0.0, hz: 220, vel: 0.9, off: 0.4 },
  { t: 0.05, hz: 277.18, vel: 0.6, off: 0.45 },
  { t: 0.11, hz: 329.63, vel: 0.75, off: 0.5 },
];
export const CHANGE_AT = 0.2;
export const RATES = [44100, 48000, 96000];

/* one note held most of a row; three at the top of the range; a chord wider than 16 voices */
const ONE = (hz) => [{ t: 0.0, hz, vel: 0.8, off: 0.5 }];
const HIGH = [
  { t: 0.0, hz: 11000, vel: 0.9, off: 0.3 },
  { t: 0.05, hz: 14500, vel: 0.6, off: 0.35 },
  { t: 0.11, hz: 19000, vel: 0.75, off: 0.4 },
];
const CHORD17 = Array.from({ length: 17 }, (_, i) => ({ t: 0.01, hz: 130 * Math.pow(2, i / 12), vel: 0.8, off: 0.5 }));

/* Every additive partial's level, target and detune off its default, by formula: levels and
 * targets in (0, 1), detunes in [-20.5, 19.5] cents, none on a default. */
const ADDITIVE = { decay: 0.5, attack: 0.03, release: 0.1, gain: 1.5, morph: 0.4 };
for (let k = 1; k <= 32; k++) {
  ADDITIVE['partial' + k] = 0.05 + ((k * 0.37) % 0.9);
  ADDITIVE['target' + k] = 0.02 + ((k * 0.61) % 0.95);
  ADDITIVE['detune' + k] = ((k * 17) % 41) - 20.5;
}
/* Notes started on a NaN, infinite, zero or negative pitch or velocity, one after another, then an
 * ordinary note. Each engine clamps or ignores them as its TypeScript does. A case whose
 * TypeScript render is not finite is left out (an engine that scales by an unclamped velocity, or
 * advances its phase by an unclamped pitch): the figure of such a render is NaN however exactly
 * the two agree, so test/edge-notes.mjs gates every case bit for bit instead. */
export const EDGE_HZ = [NaN, Infinity, -Infinity, 0, -220];
export const EDGE_VEL = [NaN, Infinity, -Infinity, 0, -1];
const VEL_UNCLAMPED = new Set(['va', 'fm', 'additive', 'wavetable', 'kick', 'snare', 'hat', 'clap', 'tom', 'noise']);
const HZ_UNCLAMPED = { kick: [NaN, Infinity, -Infinity], tom: [NaN, Infinity, -Infinity], additive: [NaN, -Infinity], granular: [NaN] };
function edgeNotes(engine) {
  const cases = [
    ...EDGE_HZ.filter((hz) => !(HZ_UNCLAMPED[engine] ?? []).some((x) => Object.is(x, hz))).map((hz) => ({ hz, vel: 0.8 })),
    ...EDGE_VEL.filter((vel) => Number.isFinite(vel) || !VEL_UNCLAMPED.has(engine)).map((vel) => ({ hz: 220, vel })),
    { hz: 330, vel: 0.8 },
  ];
  return cases.map((c, i) => ({ t: 0.06 * i, ...c, off: 0.06 * i + 0.04 }));
}
const edge = (engine, params = {}) => ({ engine, params, notes: edgeNotes(engine) });

/* Per engine: creation params off their defaults, one live change. */
export const ENGINES = {
  va: { params: { shape: 1, cutoff: 2400, resonance: 0.5, envAmount: 2, detune: 12, sub: 0.3 }, change: ['cutoff', 800] },
  fm: { params: { algorithm: 3, feedback: 0.3, ratio2: 2, level2: 0.8, brightness: 0.8 }, change: ['level2', 0.4] },
  additive: { params: { morph: 0.3, inharm: 0.004, detune2: 5, rolloff: 0.7 }, change: ['morph', 0.7] },
  wavetable: { params: { position: 0.25, scanDepth: 0.5, scanRate: 3, filter: 1, cutoff: 1500, resonance: 0.5 }, change: ['position', 0.6] },
  kick: { params: { decay: 0.6, drive: 4 }, change: ['decay', 0.2] },
  snare: { params: { tone: 0.7, snap: 0.3 }, change: ['decay', 0.4] },
  hat: { params: { decay: 0.2, tone: 1.5 }, change: ['tone', 0.8] },
  /* boundedHighFreq: the oscillators' harmonic sum at and above dt 0.22, so notes near the top */
  'va/bounded': { engine: 'va', params: { boundedHighFreq: 1, shape: 1 }, notes: HIGH },
  'va/bounded-square': { engine: 'va', params: { boundedHighFreq: 1, shape: 2, pulseWidth: 0.3 }, notes: HIGH },
  'snare/bounded': { engine: 'snare', params: { boundedHighFreq: 1 }, notes: HIGH },
  'hat/bounded': { engine: 'hat', params: { boundedHighFreq: 1 }, notes: [{ t: 0, hz: 3000, vel: 0.9 }, { t: 0.1, hz: 6000, vel: 0.9 }] },
  pluck: { params: { damp: 0.5, pickPos: 0.4, decay: 3 }, change: ['damp', 0.2] },
  string: {
    params: { bow: 0.8, bowPressure: 0.6, body: 0.5, vibDepth: 10, polDetune: 2 },
    change: ['bowPressure', 0.8],
  },
  'string/plucked': { engine: 'string', params: { damp: 0.5, dispersion: 0.2 }, change: ['damp', 0.3] },
  /* true legato: setParam('freq') glides every sounding voice, a name outside the spec (CALLS in tools/gen-units.mjs) */
  'string/legato': { engine: 'string', params: { bow: 0.8, glide: 0.1 }, change: ['freq', 330] },
  /* the bottom of the string: its loop is as long as the JS's at the rate it runs, so a read past
   * a 20 Hz period clamps where the JS's does */
  'string/20hz': { engine: 'string', params: {}, notes: ONE(20) },
  'string/12hz': { engine: 'string', params: { bow: 0.7 }, notes: ONE(12) },
  'string/vibrato20': { engine: 'string', params: { vibDepth: 50, vibOnset: 0 }, notes: ONE(20.6) },
  'string/glide20': { engine: 'string', params: { glide: 0.2 }, notes: [{ t: 0, hz: 40, vel: 0.8, off: 0.6 }], change: ['freq', 20] },
  'tube/legato': { engine: 'tube', params: { breath: 0.7, glide: 0.1 }, change: ['freq', 392] },
  tube: { params: { breath: 0.7, noise: 0.2 }, change: ['breath', 0.9] },
  modal: {
    params: { material: 2, brightness: 0.7 },
    change: ['decay', 1],
  },
  /* the 17th note steals a voice whose strike has not played: its unused draws are taken */
  'modal/steal': { engine: 'modal', params: { strikeHardness: 0 }, notes: CHORD17 },
  'modal/steal-hard': { engine: 'modal', params: { material: 2, strikeHardness: 0.7 }, notes: CHORD17 },
  westcoast: { params: { foldAmount: 0.6, foldStages: 3 }, change: ['foldAmount', 0.2] },
  'westcoast/bounded': { engine: 'westcoast', params: { foldAmount: 0.5, boundedHighFreq: 1 }, notes: HIGH },
  formant: { params: { vowel: 2, breath: 0.2 }, change: ['vowel', 3.5] },
  'formant/bounded': { engine: 'formant', params: { vowel: 1.5, vibratoDepth: 0, boundedHighFreq: 1 }, notes: HIGH },
  harmonic: { params: { brightness: 0.7, evenOdd: 0.3, noiseMix: 0.2 }, change: ['brightness', 0.3] },
  clap: { params: { decay: 0.4, spread: 0.02, tone: 1800 }, change: ['tone', 900] },
  tom: {
    params: { decay: 0.5, sweep: 0.15, noise: 0.4 },
    change: ['decay', 0.2],
  },
  noise: {
    params: { color: 1, filterMode: 1, cutoff: 1500, resonance: 0.4, envAmount: 2, keyTrack: 0.5, decay: 0.3, sustain: 0.5, fDecay: 0.2, pan: 0.3 },
    change: ['cutoff', 3000],
  },
  granular: { params: { grainSize: 60, density: 23, spray: 0.2, pitchJitter: 2, spread: 0.8, reverse: 0.25 }, change: ['position', 0.6] },

  /* The params the rows above leave at their defaults and the modes they never play (the ledger
   * audit of 2026-12-10), each set off its default at creation or changed live. */
  'va/filterType1': { engine: 'va', params: { filterType: 1, cutoff: 1500, resonance: 0.6 }, change: ['filterType', 0] },
  'va/env': {
    engine: 'va',
    params: { attack: 0.05, decay: 0.2, sustain: 0.4, release: 0.3, fAttack: 0.02, fDecay: 0.3, fSustain: 0.2, fRelease: 0.4, envAmount: 2 },
    change: ['release', 0.05],
  },
  'va/shape3': { engine: 'va', params: { shape: 3, drift: 0.6, pan: -0.5, velLevel: 1, velFilter: 3 }, change: ['drift', 0.1] },
  'fm/ops2': { engine: 'fm', params: { ops: 2, algorithm: 2, ratio1: 2, level1: 0.6 }, change: ['algorithm', 5] },
  'fm/ops3': {
    engine: 'fm',
    params: { ops: 3, algorithm: 5, mAttack: 0.05, mDecay: 0.1, mSustain: 0.2, mRelease: 0.4, ratio3: 3.5, level3: 0.7 },
    change: ['ops', 5],
  },
  'fm/ops6': { engine: 'fm', params: { ops: 6, algorithm: 8, ratio5: 0.5, level5: 0.8, ratio6: 11, level6: 0.9, fixed4: 440 }, change: ['algorithm', 7] },
  'fm/alg4': { engine: 'fm', params: { algorithm: 4, fixed1: 100, fixed2: 220, fixed3: 330 }, change: ['algorithm', 6] },
  'fm/env': {
    engine: 'fm',
    params: { ops: 6, attack: 0.05, decay: 0.1, sustain: 0.3, release: 0.1, ratio4: 7, level4: 0.9, fixed5: 550, fixed6: 50 },
    change: ['ratio1', 3],
  },
  'additive/partials': { engine: 'additive', params: ADDITIVE, change: ['partial5', 0.9] },
  'wavetable/env': {
    engine: 'wavetable',
    params: { envToPosition: 0.8, attack: 0.05, decay: 0.2, sustain: 0.3, release: 0.1, pan: 0.6 },
    change: ['envToPosition', -0.6],
  },
  'kick/click': { engine: 'kick', params: { clickTune: 12, pitchDecay: 0.2 }, change: ['clickTune', 3] },
  'pluck/excite1': { engine: 'pluck', params: { exciteType: 1, level: 0.5 }, change: ['exciteType', 0] },
  'string/bow': {
    engine: 'string',
    params: { bow: 0.9, sustain: 0.9, bowSpeed: 0.8, bodySize: 0.7, bowNoise: 0.4, attackBite: 0.6, vibRate: 8, bowPos: 0.18, dynamics: 0.7, level: 0.5 },
    change: ['bowPos', 0.07],
  },
  'string/scratch': { engine: 'string', params: { bow: 0.8, glide: 0.1, legatoScratch: 0.8 }, change: ['freq', 330] },
  'tube/scratch': { engine: 'tube', params: { breath: 0.7, level: 0.4, glide: 0.1, legatoScratch: 0.9 }, change: ['freq', 392] },
  'modal/material1': { engine: 'modal', params: { material: 1, level: 0.3 }, change: ['material', 3] },
  'modal/material3': { engine: 'modal', params: { material: 3, brightness: 0.4 } },
  'modal/material4': { engine: 'modal', params: { material: 4 }, change: ['material', 0] },
  'westcoast/stages1': { engine: 'westcoast', params: { foldStages: 1, foldEnv: 0.9, lpgColor: 0.2, lpgDecay: 2, level: 0.5 }, change: ['foldStages', 6] },
  'westcoast/stages5': { engine: 'westcoast', params: { foldStages: 5, foldEnv: 0.1 }, change: ['foldStages', 4] },
  'westcoast/stages6': { engine: 'westcoast', params: { foldStages: 6, foldAmount: 0.8 } },
  'formant/shape1': { engine: 'formant', params: { shape: 1, vibratoRate: 9, level: 1.5, vowel: 4 }, change: ['shape', 0] },
  'harmonic/more': {
    engine: 'harmonic',
    params: { formantShift: 2.5, noiseColor: 8, portamento: 0.2, attack: 0.1, release: 0.5, level: 0.5, noiseMix: 0.4 },
    change: ['formantShift', 0.5],
  },
  'noise/color2': {
    engine: 'noise',
    params: { color: 2, filterMode: 2, cutoff: 900, attack: 0.02, release: 0.2, fAttack: 0.03, fSustain: 0.5, fRelease: 0.2 },
    change: ['color', 3],
  },
  'noise/color3': { engine: 'noise', params: { color: 3, filterMode: 2, fSustain: 0.8 }, change: ['cutoff', 400] },
  'noise/color4': { engine: 'noise', params: { color: 4, filterMode: 0 }, change: ['filterMode', 2] },
  'granular/pitch': { engine: 'granular', params: { pitch: 2, grainSize: 40, density: 30, reverse: 1 }, change: ['pitch', 0.5] },
  /* edge notes on every engine (see edgeNotes) */
  'va/edge': edge('va'),
  'fm/edge': edge('fm'),
  'additive/edge': edge('additive'),
  'wavetable/edge': edge('wavetable'),
  'kick/edge': edge('kick'),
  'snare/edge': edge('snare'),
  'hat/edge': edge('hat'),
  'pluck/edge': edge('pluck'),
  'string/edge': edge('string'),
  'tube/edge': edge('tube'),
  'modal/edge': edge('modal'),
  'westcoast/edge': edge('westcoast'),
  'formant/edge': edge('formant'),
  'harmonic/edge': edge('harmonic'),
  'clap/edge': edge('clap'),
  'tom/edge': edge('tom'),
  'noise/edge': edge('noise'),
  'granular/edge': edge('granular'),
};

/* Per effect, the same, on a VA chord from the TypeScript. */
export const EFFECTS = {
  delay: {
    params: { timeL: 0.12, timeR: 0.19, feedback: 0.5, crossFeedback: 0.2, mix: 0.5 },
    change: ['timeL', 0.08],
  },
  /* values outside the specs, clamped as the JS clamps them (a NaN or a negative on the low end) */
  'delay/range': { engine: 'delay', params: { timeL: 0.0001, timeR: 5, feedback: 1.3, crossFeedback: -0.5, damping: 50, mix: 1.4 } },
  'delay/range2': { engine: 'delay', params: { timeL: 0.05, feedback: -0.5, crossFeedback: 1.5, damping: 30000, mix: -0.3 } },
  /* maxSeconds: absent is 4 s, a value is clamped to [0.01, 60] and the ring sized up from it */
  'delay/max0': { engine: 'delay', params: { timeL: 0.1, timeR: 0.15, feedback: 0.5, maxSeconds: 0 } },
  'delay/max-negative': { engine: 'delay', params: { timeL: 0.1, timeR: 0.15, feedback: 0.5, maxSeconds: -1 } },
  'delay/max-fraction': { engine: 'delay', params: { timeL: 0.2, timeR: 0.05, feedback: 0.5, maxSeconds: 0.123 }, change: ['timeR', 0.5] },
  'delay/max-big': { engine: 'delay', params: { timeL: 0.1, feedback: 0.5, maxSeconds: 70 }, seconds: 0.5 },
  plate: { params: { decay: 0.7, predelay: 0.02, mix: 0.5 }, change: ['damping', 0.6] },
  compressor: { params: { threshold: -30, ratio: 6, attack: 0.005, release: 0.1, makeup: 3, lookahead: 0.005 }, change: ['threshold', -20] },
  limiter: { params: { ceiling: -6, release: 0.1 }, change: ['truePeak', 1] },
  gate: { params: { threshold: -30 }, change: ['hold', 0.1] },
  chorus: { params: { rate: 1.2, depth: 0.7, mix: 0.5, feedback: 0.2 }, change: ['rate', 0.4] },
  flanger: { params: { rate: 0.5, feedback: 0.6, invert: 1 }, change: ['manual', 0.5] },
  tremolo: { params: { rate: 6, depth: 0.9, shape: 1 }, change: ['shape', 3] },
  /* the same phase written again: the JS realigns both Lfos on every phase write */
  'tremolo/resync': { engine: 'tremolo', params: { rate: 5, depth: 1, phase: 0.3 }, change: ['phase', 0.3] },
  'tremolo/phase': { engine: 'tremolo', params: { rate: 5, depth: 1, phase: 1 }, change: ['phase', 1.5] },
  autopan: { params: { rate: 2, shape: 2 }, change: ['depth', 0.5] },
  ringmod: { params: { freq: 300, mix: 0.7 }, change: ['freq', 600] },
  eq: { params: { b1gain: 6, b3gain: -5, b4q: 2 }, change: ['b2gain', 4] },
  'eq/range': { engine: 'eq', params: { b0freq: 5, b0gain: 30, b0q: 0.01, b1freq: 40000, b1gain: -30, b2gain: 6, b2q: 20 } },
  /* a gain to 0 and back keeps the band's state; enabled off and on clears it */
  'eq/gain0': { engine: 'eq', params: { b2gain: 6, b2q: 4 }, changes: [[0.2, 'b2gain', 0], [0.3, 'b2gain', 6]] },
  'eq/enabled': { engine: 'eq', params: { b2gain: 6, b2q: 4 }, changes: [[0.2, 'b2enabled', 0], [0.3, 'b2enabled', 1]] },
  saturator: { params: { drive: 5, curve: 1, tone: 0.3, output: -3 }, change: ['curve', 2] },
  /* the Chebyshev curve is the JS's 2048 point table, linearly interpolated */
  'saturator/cheby': { engine: 'saturator', params: { curve: 3, drive: 3 } },
  'saturator/cheby-drive': { engine: 'saturator', params: { curve: 3, drive: 0.5, tone: 0.3, mix: 0.7 }, change: ['drive', 12] },
  transient: { params: { attack: 0.6, sustain: -0.4 }, change: ['sustain', 0.5] },
  phaser: { params: { rate: 0.8, freqlo: 200, freqhi: 4000, feedback: 0.5, stages: 8, spread: 0.4, mix: 0.6 }, change: ['stages', 5] },
  /* the same spread written again: the TypeScript realigns both Lfos on every spread write */
  'phaser/resync': { engine: 'phaser', params: { rate: 0.8, spread: 0.4, mix: 0.6 }, change: ['spread', 0.4] },
  freqshift: { params: { shift: 150, mix: 0.7 }, change: ['shift', -250] },
  /* The capacity options (maxSeconds, maxSize) sit below a param they clamp, so the aux path is
   * in the row. The /time rows change a delay time live, which glides in the Smoother. */
  tapeDelay: {
    params: { time: 0.15, feedback: 0.8, wow: 0.6, flutter: 0.5, saturation: 0.7, tone: 3000, hiss: 1, mix: 0.5, maxSeconds: 0.12 },
    change: ['tone', 6000],
  },
  'tapeDelay/max0': { engine: 'tapeDelay', params: { time: 0.15, feedback: 0.5, maxSeconds: 0 } },
  'tapeDelay/time': {
    engine: 'tapeDelay',
    params: { time: 0.15, feedback: 0.6, wow: 0.3, flutter: 0.2, mix: 0.5, maxSeconds: 0.2 },
    change: ['time', 0.09],
  },
  multitap: {
    params: { time1: 0.03, time2: 0.07, time3: 0.13, time4: 0.3, level1: 0.9, level3: 0.7, level4: 0.6, diffusion: 0.8, mix: 0.6, maxSeconds: 0.2 },
    change: ['diffusion', 0.3],
  },
  'multitap/max0': { engine: 'multitap', params: { time1: 0.05, time2: 0.1, maxSeconds: 0 } },
  'multitap/time': {
    engine: 'multitap',
    params: { time1: 0.03, time2: 0.07, time3: 0.13, time4: 0.3, diffusion: 0.5, mix: 0.6, maxSeconds: 0.4 },
    change: ['time2', 0.11],
  },
  fdn: { params: { size: 0.9, decay: 3, damp: 4000, chorus: 0.6, predelay: 0.02, mix: 0.5, maxSize: 0.7 }, change: ['size', 0.5] },
  'fdn/max0': { engine: 'fdn', params: { size: 1, maxSize: 0 } },
  pitchshift: { params: { semitones: 5, mix: 0.8 }, change: ['semitones', -7] },
  freeze: { params: { mix: 0.8 }, change: ['freeze', 1] },
  blur: { params: { amount: 0.3, seed: 7 }, change: ['amount', 0.8] },
  robot: { params: { mix: 0.7 }, change: ['mix', 0.4] },
  whisper: { params: { mix: 0.8, seed: 5 }, change: ['seed', 9] },
  denoise: { params: { amount: 2, mix: 0.9 }, change: ['amount', 3] },
  /* the cutoff change glides in the log domain, coefficients every 16 samples */
  filter: { params: { cutoff: 600, resonance: 0.5 }, change: ['cutoff', 3000] },
  'filter/bp24': { engine: 'filter', params: { type: 2, slope: 1, cutoff: 900, resonance: 0.6 }, change: ['resonance', 0.2] },
  'filter/ladder': { engine: 'filter', params: { type: 9, cutoff: 800, resonance: 0.7, drive: 1.5 }, change: ['cutoff', 2000] },
  'filter/drive': {
    engine: 'filter',
    params: { type: 9, cutoff: 800, resonance: 0.6, drive: 2 },
    change: ['drive', 2.5],
  },
  /* a type change resets the filters */
  'filter/shelf': { engine: 'filter', params: { type: 7, cutoff: 400, gain: 9 }, change: ['type', 8] },
  /* bandpass to ladder: the bandpass scale must not follow */
  'filter/switch': { engine: 'filter', params: { type: 2, resonance: 0.9, cutoff: 700 }, change: ['type', 9] },
  'filter/bell': { engine: 'filter', params: { type: 6, cutoff: 1500, gain: -12, resonance: 0.4, mix: 0.5 }, change: ['mix', 0.8] },

  /* The params and modes the rows above never set (the ledger audit of 2026-12-10). */
  'filter/hp': { engine: 'filter', params: { type: 1, cutoff: 800, resonance: 0.7 }, change: ['type', 3] },
  'filter/hp24': { engine: 'filter', params: { type: 1, slope: 1, cutoff: 300, resonance: 0.3 }, change: ['cutoff', 1200] },
  'filter/notch24': { engine: 'filter', params: { type: 3, slope: 1, cutoff: 900, resonance: 0.5 }, change: ['type', 4] },
  'filter/peak': { engine: 'filter', params: { type: 4, cutoff: 1200, resonance: 0.8 }, change: ['type', 5] },
  'filter/allpass24': { engine: 'filter', params: { type: 5, slope: 1, cutoff: 600 }, change: ['slope', 0] },
  /* The ladder driven hard near the top of its range, where its tanh stages and their feedback
   * can carry a last bit of difference a long way (test/parity.mjs, LIBM). */
  'filter/ladder-hot': { engine: 'filter', params: { type: 9, cutoff: 10000, resonance: 0.7, drive: 10 }, change: ['cutoff', 20000] },
  'filter/ladder-top': { engine: 'filter', params: { type: 9, cutoff: 20000, resonance: 0.5, drive: 3 }, change: ['drive', 5] },
  'filter/ladder-r0': { engine: 'filter', params: { type: 9, cutoff: 15000, resonance: 0, drive: 10 } },
  'filter/ladder-ring': { engine: 'filter', params: { type: 9, cutoff: 3000, resonance: 0.8, drive: 6 }, change: ['cutoff', 5000] },
  'plate/bandwidth': { engine: 'plate', params: { bandwidth: 0.3, modDepth: 2, decay: 0.8, mix: 0.6 }, change: ['modDepth', 0] },
  'compressor/knee': { engine: 'compressor', params: { threshold: -30, ratio: 8, knee: 18, mix: 0.4 }, change: ['knee', 0] },
  'gate/times': { engine: 'gate', params: { threshold: -20, attack: 0.02, release: 0.4, range: -20, hold: 0.05 }, change: ['range', -80] },
  'chorus/mix': { engine: 'chorus', params: { mix: 0.9, depth: 0.3 }, change: ['mix', 0.2] },
  'flanger/depth': { engine: 'flanger', params: { depth: 0.2, mix: 0.9 }, change: ['depth', 1] },
  /* shape 4 is the Lfo's sample and hold */
  'tremolo/shape2': { engine: 'tremolo', params: { shape: 2, rate: 4, depth: 0.8 }, change: ['shape', 4] },
  'tremolo/sh': { engine: 'tremolo', params: { shape: 4, rate: 7, depth: 1 } },
  'autopan/shape1': { engine: 'autopan', params: { shape: 1, rate: 3 }, change: ['shape', 3] },
  'autopan/sh': { engine: 'autopan', params: { shape: 4, rate: 3, depth: 0.7 }, change: ['shape', 0] },
  'eq/bands': {
    engine: 'eq',
    params: {
      b0enabled: 0, b0gain: 6, b1q: 4, b1gain: 5, b1enabled: 0, b2freq: 300, b2gain: 4, b3freq: 5000, b3q: 6, b3gain: -6,
      b4freq: 9000, b4gain: 8, b5freq: 15000, b5gain: -9, b5q: 3,
    },
    change: ['b0enabled', 1],
  },
  'eq/disable': {
    engine: 'eq',
    params: { b3gain: 5, b4gain: 6, b5gain: 4 },
    changes: [[0.2, 'b5enabled', 0], [0.3, 'b3enabled', 0], [0.35, 'b4enabled', 0]],
  },
  'phaser/stages4': { engine: 'phaser', params: { stages: 4, feedback: -0.5 }, change: ['stages', 7] },
  'multitap/level2': { engine: 'multitap', params: { level2: 0.2, time2: 0.05, maxSeconds: 0.3 }, change: ['level2', 1] },
  'blur/mix': { engine: 'blur', params: { mix: 0.4, amount: 0.5 }, change: ['mix', 0.9] },
};

/* The note events of a row: its own notes, or the three above (the first alone with single). */
export function noteEvents(row, { single = false } = {}) {
  const list = row.notes ?? (single ? NOTES.slice(0, 1) : NOTES);
  const ev = [];
  list.forEach((n, i) => {
    const id = n.id ?? i + 1;
    ev.push({ time: n.t, kind: 0, target: 1, a: id, b: n.hz, c: n.vel ?? 0.8 });
    if (n.off !== undefined) ev.push({ time: n.off, kind: 1, target: 1, a: id, b: 0, c: 0 });
  });
  return { type: 'events', events: ev.sort((x, y) => x.time - y.time) };
}

export function engineScore(engineId, row, params = row.params, opts = {}) {
  return [
    { type: 'masterGain', gain: 1 },
    { type: 'createChannel', id: 1, engineId, params, seed: row.seed ?? 'wasm-parity' },
    { type: 'channelGain', id: 1, gain: row.gain ?? 1 },
    noteEvents(row, opts),
  ];
}

export function fxScore(effectId, row, params = row.params, opts = {}) {
  return [
    { type: 'masterGain', gain: 1 },
    { type: 'createChannel', id: 1, engineId: 'va', params: { shape: 1, cutoff: 3000 }, seed: 'wasm-parity' },
    { type: 'channelGain', id: 1, gain: row.gain ?? 1 },
    { type: 'channelFx', id: 1, chain: [{ effectId, params }] },
    noteEvents(row, opts),
  ];
}

/* The row's live changes as an onBlock: each message applied at the first block at or after its time. */
export function changer(kind, row) {
  const list = (row.changes ?? (row.change ? [[CHANGE_AT, ...row.change]] : [])).map(([t, name, value]) => ({
    t,
    msg:
      kind === 'engine'
        ? { type: 'channelParam', id: 1, name, value }
        : { type: 'fxParam', channelId: 1, fxIndex: 0, name, value },
    done: false,
  }));
  if (!list.length) return undefined;
  return (engine, t) => {
    for (const c of list) {
      if (!c.done && t + 1e-9 >= c.t) {
        engine.apply(c.msg);
        c.done = true;
      }
    }
  };
}

/* A row's score for a unit id ('va', or 'wasm-va' for the module's). */
export function rowScore(kind, id, row, params = row.params, opts = {}) {
  return kind === 'engine' ? engineScore(id, row, params, opts) : fxScore(id, row, params, opts);
}
