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
