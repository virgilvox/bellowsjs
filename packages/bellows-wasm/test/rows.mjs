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

/* Per engine: creation params off their defaults, one live change. */
export const ENGINES = {
  va: { params: { shape: 1, cutoff: 2400, resonance: 0.5, envAmount: 2, detune: 12, sub: 0.3 }, change: ['cutoff', 800] },
  fm: { params: { algorithm: 3, feedback: 0.3, ratio2: 2, level2: 0.8, brightness: 0.8 }, change: ['level2', 0.4] },
  additive: { params: { morph: 0.3, inharm: 0.004, detune2: 5, rolloff: 0.7 }, change: ['morph', 0.7] },
  wavetable: { params: { position: 0.25, scanDepth: 0.5, scanRate: 3, filter: 1, cutoff: 1500, resonance: 0.5 }, change: ['position', 0.6] },
  kick: { params: { decay: 0.6, drive: 4 }, change: ['decay', 0.2] },
  snare: { params: { tone: 0.7, snap: 0.3 }, change: ['decay', 0.4] },
  hat: { params: { decay: 0.2, tone: 1.5 }, change: ['tone', 0.8] },
  pluck: { params: { damp: 0.5, pickPos: 0.4, decay: 3 }, change: ['damp', 0.2] },
  string: {
    params: { bow: 0.8, bowPressure: 0.6, body: 0.5, vibDepth: 10, polDetune: 2 },
    change: ['bowPressure', 0.8],
  },
  'string/plucked': { engine: 'string', params: { damp: 0.5, dispersion: 0.2 }, change: ['damp', 0.3] },
  /* true legato: setParam('freq') glides every sounding voice, a name outside the spec (CALLS in tools/gen-units.mjs) */
  'string/legato': { engine: 'string', params: { bow: 0.8, glide: 0.1 }, change: ['freq', 330] },
  'tube/legato': { engine: 'tube', params: { breath: 0.7, glide: 0.1 }, change: ['freq', 392] },
  tube: { params: { breath: 0.7, noise: 0.2 }, change: ['breath', 0.9] },
  modal: {
    params: { material: 2, brightness: 0.7 },
    change: ['decay', 1],
  },
  westcoast: { params: { foldAmount: 0.6, foldStages: 3 }, change: ['foldAmount', 0.2] },
  formant: { params: { vowel: 2, breath: 0.2 }, change: ['vowel', 3.5] },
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
};

/* Per effect, the same, on a VA chord from the TypeScript. */
export const EFFECTS = {
  delay: {
    params: { timeL: 0.12, timeR: 0.19, feedback: 0.5, crossFeedback: 0.2, mix: 0.5 },
    change: ['timeL', 0.08],
  },
  plate: { params: { decay: 0.7, predelay: 0.02, mix: 0.5 }, change: ['damping', 0.6] },
  compressor: { params: { threshold: -30, ratio: 6, attack: 0.005, release: 0.1, makeup: 3, lookahead: 0.005 }, change: ['threshold', -20] },
  limiter: { params: { ceiling: -6, release: 0.1 }, change: ['truePeak', 1] },
  gate: { params: { threshold: -30 }, change: ['hold', 0.1] },
  chorus: { params: { rate: 1.2, depth: 0.7, mix: 0.5, feedback: 0.2 }, change: ['rate', 0.4] },
  flanger: { params: { rate: 0.5, feedback: 0.6, invert: 1 }, change: ['manual', 0.5] },
  tremolo: { params: { rate: 6, depth: 0.9, shape: 1 }, change: ['shape', 3] },
  autopan: { params: { rate: 2, shape: 2 }, change: ['depth', 0.5] },
  ringmod: { params: { freq: 300, mix: 0.7 }, change: ['freq', 600] },
  eq: { params: { b1gain: 6, b3gain: -5, b4q: 2 }, change: ['b2gain', 4] },
  saturator: { params: { drive: 5, curve: 1, tone: 0.3, output: -3 }, change: ['curve', 2] },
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
  'tapeDelay/time': {
    engine: 'tapeDelay',
    params: { time: 0.15, feedback: 0.6, wow: 0.3, flutter: 0.2, mix: 0.5, maxSeconds: 0.2 },
    change: ['time', 0.09],
  },
  multitap: {
    params: { time1: 0.03, time2: 0.07, time3: 0.13, time4: 0.3, level1: 0.9, level3: 0.7, level4: 0.6, diffusion: 0.8, mix: 0.6, maxSeconds: 0.2 },
    change: ['diffusion', 0.3],
  },
  'multitap/time': {
    engine: 'multitap',
    params: { time1: 0.03, time2: 0.07, time3: 0.13, time4: 0.3, diffusion: 0.5, mix: 0.6, maxSeconds: 0.4 },
    change: ['time2', 0.11],
  },
  fdn: { params: { size: 0.9, decay: 3, damp: 4000, chorus: 0.6, predelay: 0.02, mix: 0.5, maxSize: 0.7 }, change: ['size', 0.5] },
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
