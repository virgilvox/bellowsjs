/*
 * The analysis suite and the Klatt resonators, the C++ (bellows/analysis/*.h and
 * bellows/dsp/resonator.h, built to WebAssembly) against the TypeScript (src/analysis/*.ts and
 * src/dsp/resonator.ts), on the same input.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/analysis.mjs [--report] [--gated-only]
 *
 * Inputs are sines, chords, sawtooths, the library's seeded noise, click tracks, silence, inputs
 * too short to analyse, and real material rendered with renderOffline (a pluck melody, a drum
 * pattern, a VA chord, the formant engine's vowels), at 44.1, 48 and 96 kHz. Every output value is
 * compared. The streaming analyzers and the resonators run again with reset() called partway
 * through, in rows named "... reset()". A row's figure is the worst absolute difference over the largest TypeScript magnitude
 * in each comparison; a missing or extra result (a null on one side, a different count) is
 * Infinity.
 *
 * The TypeScript side runs twice. Inside withMusl (test/musl.mjs) Math's transcendentals are the
 * module's own musl libm, so the TypeScript computes what a faithful transcription computes and
 * every row of the double build is gated on identity (every value Object.is equal, so a zero's
 * sign counts), transcendental paths included: a difference left over is a transcription bug. It then runs again on V8's own Math, and that figure is printed
 * beside it for information: what V8's last bits against musl's make of each output in a page.
 * LIBM names the calls behind the rows where the two differ.
 *
 * BELLOWS_WASM_REAL=float builds the microcontroller profile; the rows then take FLOAT gates,
 * which say how close float stays rather than that it is exact. Lists a threshold decides (onset
 * times, formants) are paired entry by entry there, with the unpaired share in a row of its own,
 * and three inputs are left out where float is ill-conditioned by construction: rolloff at 0.999
 * and 1, filterbanks finer than the bins, and the MFCC of a pure sine.
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';
import { withMusl } from './musl.mjs';
import { yin, mpm, YinDetector } from '../../bellows/src/analysis/pitch.ts';
import { OnsetDetector, detectOnsets, estimateTempo } from '../../bellows/src/analysis/onset.ts';
import { chromaFromSpectrum, keyEstimate, ChromaAnalyzer, MAJOR_PROFILE, MINOR_PROFILE } from '../../bellows/src/analysis/chroma.ts';
import {
  spectralCentroid,
  spectralSpread,
  spectralFlatness,
  spectralRolloff,
  rms,
  zcr,
  mfccFromSpectrum,
  mfcc,
} from '../../bellows/src/analysis/descriptors.ts';
import { LoudnessMeter, kWeightingCoeffs } from '../../bellows/src/analysis/loudness.ts';
import { estimateFormants } from '../../bellows/src/analysis/formants.ts';
import { Resonator, AntiResonator, higherPoleCorrection } from '../../bellows/src/dsp/resonator.ts';
import { RealFft, hann } from '../../bellows/src/dsp/fft.ts';
import { rng } from '../../bellows/src/core/prng.ts';
import { renderOffline } from '../../bellows/src/render/offline.ts';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const REPORT = process.argv.includes('--report');
/* skip the V8 run, for a quicker gated pass */
const GATED_ONLY = process.argv.includes('--gated-only');
const REAL = process.env.BELLOWS_WASM_REAL || 'double';
const FLOAT = REAL === 'float';
const out = join(PKG, 'build', 'analysis.wasm');
buildWasm([join(PKG, 'test', 'analysis.cpp')], out, {
  include: [join(PKG, '..', 'bellows-embedded', 'src')],
  runtime: join(PKG, 'src', 'rt.c'),
  defines: ['BELLOWS_REAL=' + REAL],
});
const ex = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(out)), {}).exports;

/* ---- memory: every call allocates its arguments and frees them after ---- */

let live = [];
function alloc(bytes) {
  const p = ex.bw_alloc(Math.max(16, bytes));
  live.push(p);
  return p;
}
function f32(src) {
  const p = alloc(4 * src.length);
  new Float32Array(ex.memory.buffer, p, src.length).set(src);
  return p;
}
function f64(src) {
  const p = alloc(8 * src.length);
  new Float64Array(ex.memory.buffer, p, src.length).set(src);
  return p;
}
const readF32 = (p, n) => Float32Array.from(new Float32Array(ex.memory.buffer, p, n));
const readF64 = (p, n) => Float64Array.from(new Float64Array(ex.memory.buffer, p, n));
function call(fn) {
  try {
    return fn();
  } finally {
    for (const p of live) ex.bw_free(p);
    live = [];
  }
}

/* ---- rows ---- */

const EXACT = 0;
/* The libm calls behind each row that reaches one, for the V8 column. */
const LIBM = {
  resonator: 'Math.exp, Math.cos in the coefficients',
  'spectral flatness': 'Math.log, Math.exp',
  'mfcc from spectrum': 'Math.log10, Math.pow, Math.log, Math.cos',
  mfcc: 'Math.cos in the window, then as above',
  'k-weighting coefficients': 'Math.tan, Math.pow',
  'loudness levels': 'Math.log10, Math.pow, the coefficients',
  formants: 'Math.sin, Math.cos, Math.atan2, Math.log',
  'onset detector': 'Math.cos in the Hann window',
  'detect onsets': 'Math.cos in the Hann window',
  'tempo from audio': 'Math.cos in the Hann window',
  'chroma from spectrum': 'Math.log2',
  'chroma analyzer': 'Math.cos in the Hann window, Math.log2',
};
/* The float profile: how far float sits from the double reference, a little above measured. */
const FLOAT_GATES = {
  yin: 1e-4,
  mpm: 1e-4,
  'yin detector': 1e-6,
  'detect onsets': 1e-6,
  'detect onsets (unpaired)': 3e-2,
  'onset detector': 1e-6,
  'onset detector (unpaired)': 2e-2,
  tempo: 1e-2,
  'tempo from audio': 1e-2,
  'chroma from spectrum': 1e-6,
  key: 1e-6,
  'chroma analyzer': 1e-5,
  'centroid, spread': 1e-4,
  rolloff: 1e-6,
  'spectral flatness': 1e-4,
  'rms, zcr': 1e-5,
  'mfcc from spectrum': 1e-5,
  mfcc: 1e-3,
  'k-weighting coefficients': 1e-6,
  'loudness levels': 1e-3,
  'loudness true peak': 1e-6,
  formants: 5e-2,
  'formants (unpaired)': 1e-2,
  resonator: 1e-2,
  'higher-pole correction': EXACT,
};
/* A reset() row takes the gate and the LIBM note of the row it repeats. */
const base = (name) => name.replace(' reset()', '');
/* rows.get(name) holds both runs: musl (gated) and v8 (information). */
const rows = new Map();
let MODE = 'musl';
function row(name) {
  if (!rows.has(name)) rows.set(name, { name, gate: FLOAT ? (FLOAT_GATES[base(name)] ?? EXACT) : EXACT });
  const r = rows.get(name);
  if (!r[MODE]) r[MODE] = { fig: 0, values: 0, differ: 0 };
  return r[MODE];
}

/*
 * Compare got against want (arrays of numbers, or null for a missing result) under row name.
 * The figure is the worst |got - want| over the largest |want| in this comparison.
 */
function compare(name, got, want) {
  const r = row(name);
  if (got === null || want === null) {
    if (got !== want) r.fig = Infinity;
    r.values++;
    if (got !== want) r.differ++;
    return;
  }
  if (got.length !== want.length) {
    r.fig = Infinity;
    r.values++;
    r.differ++;
    return;
  }
  let scale = 0;
  for (const v of want) if (Number.isFinite(v)) scale = Math.max(scale, Math.abs(v));
  for (let i = 0; i < want.length; i++) {
    const a = got[i];
    const b = want[i];
    r.values++;
    if (Object.is(a, b)) continue;
    r.differ++;
    const d = !Number.isFinite(a) || !Number.isFinite(b) ? Infinity : Math.abs(a - b) / (scale > 0 ? scale : 1);
    r.fig = Math.max(r.fig, d);
  }
}

/*
 * Lists whose length a threshold decides (onset times, formants). The double build compares them
 * exactly like everything else. Float can move an entry across a threshold, so there the entries
 * are paired by their first value (within near), the pairs compared as above, and the share left
 * unpaired goes to its own row.
 */
function compareList(name, got, want, stride, near) {
  if (!FLOAT || got === null || want === null) return compare(name, got, want);
  const items = (a) => {
    const o = [];
    for (let i = 0; i < a.length; i += stride) o.push(a.slice(i, i + stride));
    return o;
  };
  const g = items(got);
  const w = items(want);
  const used = new Set();
  const pg = [];
  const pw = [];
  for (const wi of w) {
    let best = -1;
    for (let j = 0; j < g.length; j++) {
      if (used.has(j) || !near(g[j][0], wi[0])) continue;
      if (best < 0 || Math.abs(g[j][0] - wi[0]) < Math.abs(g[best][0] - wi[0])) best = j;
    }
    if (best >= 0) {
      used.add(best);
      pg.push(...g[best]);
      pw.push(...wi);
    }
  }
  compare(name, pg, pw);
  const u = row(name + ' (unpaired)');
  u.values += g.length + w.length;
  u.differ += g.length + w.length - 2 * used.size;
  u.fig = u.values ? u.differ / u.values : 0;
}

/* ---- signals ---- */

const RATES = [44100, 48000, 96000];

function sine(freq, sr, n, amp = 1, phase = 0) {
  const x = new Float32Array(n);
  const w = (2 * Math.PI * freq) / sr;
  for (let i = 0; i < n; i++) x[i] = amp * Math.sin(w * i + phase);
  return x;
}
function sum(sr, n, freqs, amp) {
  const x = new Float32Array(n);
  for (const f of freqs) {
    const w = (2 * Math.PI * f) / sr;
    for (let i = 0; i < n; i++) x[i] += amp * Math.sin(w * i);
  }
  return x;
}
function saw(freq, sr, n, harmonics, amp = 1) {
  const x = new Float32Array(n);
  for (let h = 1; h <= harmonics && h * freq < sr / 2; h++) {
    const w = (2 * Math.PI * h * freq) / sr;
    const a = (amp * 2) / (Math.PI * h);
    for (let i = 0; i < n; i++) x[i] += a * Math.sin(w * i);
  }
  return x;
}
function noise(label, n, amp = 1) {
  const r = rng(label);
  const x = new Float32Array(n);
  for (let i = 0; i < n; i++) x[i] = amp * (r() * 2 - 1);
  return x;
}
/* Noise bursts every `period` seconds with 5 ms decaying tails, as the onset tests build them. */
function clickTrack(sr, seconds, period, seed) {
  const r = rng(seed);
  const x = new Float32Array(Math.round(seconds * sr));
  const burst = Math.round(0.02 * sr);
  for (let t = 0; t + 0.01 < seconds; t += period) {
    const start = Math.round(t * sr);
    for (let i = 0; i < burst && start + i < x.length; i++) x[start + i] += 0.8 * Math.exp(-i / (0.005 * sr)) * (r() * 2 - 1);
  }
  return x;
}
function magSpectrum(x, size, offset = 0) {
  const fft = new RealFft(size);
  const win = hann(size);
  const input = new Float32Array(size);
  for (let i = 0; i < size; i++) input[i] = (x[offset + i] ?? 0) * win[i];
  const bins = (size >> 1) + 1;
  const re = new Float32Array(bins);
  const im = new Float32Array(bins);
  fft.forward(input, re, im);
  const mag = new Float32Array(bins);
  for (let k = 0; k < bins; k++) mag[k] = Math.sqrt(re[k] * re[k] + im[k] * im[k]);
  return mag;
}

/* Real material: channels of engines playing notes, rendered offline. */
function render(sr, seconds, channels, notes) {
  const score = [{ type: 'masterGain', gain: 1 }];
  channels.forEach((c, i) => {
    score.push({ type: 'createChannel', id: i + 1, engineId: c.engine, params: c.params ?? {}, seed: 'analysis-parity' });
    score.push({ type: 'channelGain', id: i + 1, gain: c.gain ?? 1 });
  });
  const ev = [];
  notes.forEach((n, i) => {
    ev.push({ time: n.t, kind: 0, target: n.ch ?? 1, a: i + 1, b: n.hz, c: n.vel ?? 0.8 });
    ev.push({ time: n.off, kind: 1, target: n.ch ?? 1, a: i + 1, b: 0, c: 0 });
  });
  score.push({ type: 'events', events: ev.sort((x, y) => x.time - y.time) });
  const r = renderOffline(score, { seconds, sampleRate: sr });
  return { left: r.left.slice(), right: r.right.slice() };
}
const material = new Map();
function realish(sr) {
  if (material.has(sr)) return material.get(sr);
  const melody = [196, 220, 247, 262, 294, 330, 349, 392, 330, 262].map((hz, i) => ({ t: i * 0.15, off: i * 0.15 + 0.13, hz, vel: 0.5 + 0.05 * i }));
  const beats = [];
  for (let b = 0; b < 6; b++) {
    beats.push({ ch: 1, t: b * 0.5, off: b * 0.5 + 0.1, hz: 55, vel: 0.9 });
    beats.push({ ch: 2, t: b * 0.5 + 0.25, off: b * 0.5 + 0.3, hz: 8000, vel: 0.5 });
  }
  const m = {
    pluck: render(sr, 1.6, [{ engine: 'pluck', params: { damp: 0.4 } }], melody).left,
    drums: render(sr, 3.2, [{ engine: 'kick' }, { engine: 'hat', gain: 0.6 }], beats).left,
    chord: render(sr, 2.2, [{ engine: 'va', params: { shape: 1, cutoff: 3000 }, gain: 0.5 }], [
      { t: 0, off: 2, hz: 220 },
      { t: 0, off: 2, hz: 261.63 },
      { t: 0, off: 2, hz: 329.63 },
    ]),
    vowels: [0, 1, 2, 3, 4].map((vowel) => render(sr, 0.5, [{ engine: 'formant', params: { vowel, vibratoDepth: 0 } }], [{ t: 0, off: 0.45, hz: 120 }]).left),
  };
  material.set(sr, m);
  return m;
}

/* Every comparison, made once with each Math (see the end). */
function suite() {
  /* ---- pitch ---- */

  for (const sr of RATES) {
    const m = realish(sr);
    const sigs = [
      sine(220, sr, 4096),
      sine(440, sr, 4096, 0.5),
      sine(1000, sr, 4096, 0.9, 0.3),
      saw(110, sr, 4096, 30, 0.5),
      sum(sr, 4096, [261.63, 329.63, 392], 0.3),
      noise('analysis/pitch/' + sr, 4096),
      new Float32Array(4096),
      m.pluck.slice(Math.round(0.31 * sr), Math.round(0.31 * sr) + 4096),
      m.vowels[2].slice(Math.round(0.2 * sr), Math.round(0.2 * sr) + 4096),
    ];
    for (const x0 of sigs) {
      for (const n of [4096, 2048, 1024, 0, 1, 7, 8, 9, 15, 16, 17, 100]) {
        const x = x0.subarray(0, n);
        for (const t of [0.1, 0.15, 0.05, 0.3, NaN, Infinity]) {
          const ts = yin(x, sr, t);
          const c = call(() => {
            const o = alloc(16);
            return ex.an_yin(f32(x), n, sr, t, o) ? Array.from(readF64(o, 2)) : null;
          });
          compare('yin', c, ts && [ts.freq, ts.probability]);
        }
        const ts = mpm(x, sr);
        const c = call(() => {
          const o = alloc(16);
          return ex.an_mpm(f32(x), n, sr, o) ? Array.from(readF64(o, 2)) : null;
        });
        compare('mpm', c, ts && [ts.freq, ts.clarity]);
      }
    }
    for (const [size, threshold, block, x] of [
      [2048, 0.1, 128, m.pluck],
      [1024, 0.15, 300, m.pluck],
      [8, 0.1, 3, m.pluck.subarray(0, 200)],
      [2048, NaN, 128, m.vowels[0]],
    ]) {
      const polls = Math.ceil(x.length / block);
      /* and again with reset() before the block halfway through */
      for (const resetAt of [0, polls >> 1]) {
        const det = new YinDetector(sr, { bufferSize: size, threshold });
        const want = [];
        for (let i = 0, b = 0; i < x.length; i += block, b++) {
          if (resetAt > 0 && b === resetAt) det.reset();
          det.push(x, i, Math.min(x.length, i + block));
          const r = det.poll();
          want.push(r ? 1 : 0, r ? r.freq : 0, r ? r.probability : 0);
        }
        const got = call(() => {
          const o = alloc(8 * 3 * polls);
          const n = ex.an_yin_detector(sr, size, threshold, f32(x), x.length, block, o, resetAt);
          return n === polls ? Array.from(readF64(o, 3 * polls)) : null;
        });
        compare(resetAt ? 'yin detector reset()' : 'yin detector', got, want);
      }
    }
  }

  /* ---- onset and tempo ---- */

  const ONSET_OPTS = [
    {},
    { frameSize: 512, hop: 128 },
    { frameSize: 2048, hop: 512, medianWindow: 7 },
    { medianWindow: 1 },
    { medianWindow: 0 },
    { refractory: 0 },
    { multiplier: 0.5, floor: 0.001 },
    { frameSize: 256, hop: 256 },
  ];
  const optsArray = (o) => [o.frameSize ?? 1024, o.hop ?? 256, o.medianWindow ?? 21, o.multiplier ?? 1.5, o.floor ?? 0.01, o.refractory ?? 0.08];
  const CAP = 4096;
  function cDetect(x, sr, o) {
    return call(() => {
      const p = alloc(8 * CAP);
      const n = ex.an_detect_onsets(f32(x), x.length, sr, f64(optsArray(o)), p, CAP);
      return n < 0 ? null : Array.from(readF64(p, n));
    });
  }
  function cTempo(onsets) {
    return call(() => {
      const p = alloc(16);
      ex.an_estimate_tempo(f64(onsets), onsets.length, p);
      return Array.from(readF64(p, 2));
    });
  }

  for (const sr of RATES) {
    const m = realish(sr);
    const sigs = [
      clickTrack(sr, 3, 0.5, 'onset/clicks'),
      clickTrack(sr, 4, 0.37, 'onset/clicks/2'),
      m.drums,
      m.pluck,
      noise('analysis/onset/' + sr, sr, 0.5),
      new Float32Array(sr),
    ];
    for (const n of [0, 100, 1023, 1024, 1025, 1280, 1281]) sigs.push(clickTrack(sr, 1, 0.1, 'onset/short').subarray(0, n));
    for (const x of sigs) {
      for (const o of ONSET_OPTS) {
        const ts = detectOnsets(x, sr, o);
        compareList('detect onsets', cDetect(x, sr, o), ts, 1, (a, b) => Math.abs(a - b) <= (o.hop ?? 256) / sr);
        compare('tempo', cTempo(ts), (({ bpm, confidence }) => [bpm, confidence])(estimateTempo(ts)));
      }
      /* the audio overload is DetectOnsets then EstimateTempo */
      const e = estimateTempo(x, sr);
      const c = cDetect(x, sr, {});
      compare('tempo from audio', c && cTempo(c), [e.bpm, e.confidence]);
    }
    for (const x of [sigs[0], m.drums, m.pluck]) {
      for (const [o, block] of [[{}, 128], [{ frameSize: 512, hop: 128 }, 333], [{ medianWindow: 5 }, 1]]) {
        /* and again with reset() before the block halfway through */
        for (const resetAt of [0, Math.ceil(x.length / block) >> 1]) {
          const det = new OnsetDetector(sr, o);
          const want = [];
          for (let i = 0, b = 0; i < x.length; i += block, b++) {
            if (resetAt > 0 && b === resetAt) det.reset();
            det.push(x, i, Math.min(x.length, i + block));
            want.push(...det.poll());
          }
          const got = call(() => {
            const p = alloc(8 * CAP);
            const n = ex.an_onset_detector(sr, f64(optsArray(o)), f32(x), x.length, block, p, CAP, resetAt);
            return n < 0 ? null : Array.from(readF64(p, n));
          });
          compareList(resetAt ? 'onset detector reset()' : 'onset detector', got, want, 1, (a, b) => Math.abs(a - b) <= (o.hop ?? 256) / sr);
        }
      }
    }
  }
  {
    const r = rng('analysis/tempo');
    const lists = [[], [0.1], [0.1, 0.6], [0, 0.5, 1], [0, 0, 0, 0], [3, 2, 1, 0], [0, 0.5, NaN, 1.5, 2], [0, 0.5, 1, Infinity]];
    for (const bpm of [50, 60, 90, 120, 140, 149.99, 150, 175, 200, 240, 300]) {
      for (const jitter of [0, 0.01, 0.04]) {
        const l = [];
        for (let i = 0; i < 16; i++) l.push((i * 60) / bpm + jitter * (r() - 0.5));
        lists.push(l.sort((a, b) => a - b));
      }
    }
    for (let k = 0; k < 40; k++) {
      const l = [];
      let t = 0;
      for (let i = 0; i < 3 + (k % 20); i++) l.push((t += 0.1 + 1.2 * r()));
      lists.push(l);
    }
    for (const l of lists) {
      const e = estimateTempo(l);
      compare('tempo', cTempo(l), [e.bpm, e.confidence]);
    }
  }

  /* ---- chroma and key ---- */

  function cChroma(mag, sr) {
    return call(() => {
      const p = alloc(48);
      ex.an_chroma_from_spectrum(f32(mag), mag.length, sr, p);
      return Array.from(readF32(p, 12));
    });
  }
  function cKey(chroma) {
    return call(() => {
      const p = alloc(24);
      if (chroma instanceof Float32Array) ex.an_key_f(f32(chroma), p);
      else ex.an_key(f64(chroma), p);
      return Array.from(readF64(p, 3));
    });
  }
  const keyOf = (k) => [k.key, k.mode === 'major' ? 0 : 1, k.confidence];
  function compareKey(chroma) {
    const got = cKey(chroma);
    const want = keyOf(keyEstimate(chroma));
    /* a different key or mode is a different answer, not a nearby one */
    compare('key', got[0] === want[0] && got[1] === want[1] ? got : null, want);
  }

  const spectra = [];
  for (const sr of RATES) {
    const m = realish(sr);
    const sigs = [
      sum(sr, 8192, [261.63, 329.63, 392], 0.3),
      sum(sr, 8192, [220, 261.63, 329.63], 0.3),
      saw(110, sr, 8192, 40, 0.5),
      noise('analysis/chroma/' + sr, 8192),
      new Float32Array(8192),
      m.chord.left.subarray(sr >> 2),
      m.vowels[1],
    ];
    for (const x of sigs) {
      for (const size of [4096, 2048, 512, 8, 2]) {
        const mag = magSpectrum(x, size);
        spectra.push({ sr, mag });
        const ts = chromaFromSpectrum(mag, sr);
        compare('chroma from spectrum', cChroma(mag, sr), Array.from(ts));
        compareKey(ts);
      }
    }
    const r = rng('analysis/mag/' + sr);
    for (const len of [0, 1, 2, 3, 1025, 2049]) {
      const mag = new Float32Array(len);
      for (let k = 0; k < len; k++) mag[k] = r() * (k % 7 === 0 ? 4 : 1);
      spectra.push({ sr, mag });
      compare('chroma from spectrum', cChroma(mag, sr), Array.from(chromaFromSpectrum(mag, sr)));
    }
    for (const [x, o, block] of [
      [m.chord.left, {}, 512],
      [m.chord.left, { frameSize: 2048, hop: 512 }, 1000],
      [m.pluck, { frameSize: 1024, hop: 1024 }, 128],
      [m.pluck, { frameSize: 8192, hop: 4096 }, 4096],
    ]) {
      const polls = Math.ceil(x.length / block);
      /* and again with reset() before the block halfway through */
      for (const resetAt of [0, polls >> 1]) {
        const a = new ChromaAnalyzer(sr, o);
        const want = [];
        for (let i = 0, b = 0; i < x.length; i += block, b++) {
          if (resetAt > 0 && b === resetAt) a.reset();
          a.push(x, i, Math.min(x.length, i + block));
          const c = a.poll();
          want.push(c ? 1 : 0, ...(c ? Array.from(c) : new Array(12).fill(0)));
        }
        const got = call(() => {
          const p = alloc(4 * 13 * polls);
          const n = ex.an_chroma_analyzer(sr, o.frameSize ?? 4096, o.hop ?? 2048, f32(x), x.length, block, p, resetAt);
          return n === polls ? Array.from(readF32(p, 13 * polls)) : null;
        });
        compare(resetAt ? 'chroma analyzer reset()' : 'chroma analyzer', got, want);
        if (!resetAt) for (let i = 0; i < want.length; i += 13) if (want[i]) compareKey(Float32Array.from(want.slice(i + 1, i + 13)));
      }
    }
  }
  {
    const r = rng('analysis/key');
    const vecs = [new Array(12).fill(0), new Array(12).fill(0.5)];
    for (let i = 0; i < 12; i++) vecs.push(Array.from({ length: 12 }, (_, k) => (k === i ? 1 : 0)));
    for (let rot = 0; rot < 12; rot++) {
      vecs.push(Array.from({ length: 12 }, (_, k) => MAJOR_PROFILE[(k - rot + 12) % 12]));
      vecs.push(Array.from({ length: 12 }, (_, k) => MINOR_PROFILE[(k - rot + 12) % 12] / 6.33));
    }
    for (let i = 0; i < 300; i++) vecs.push(Array.from({ length: 12 }, () => r()));
    for (const v of vecs) compareKey(v);
  }

  /* ---- descriptors ---- */

  for (const { sr, mag } of spectra) {
    for (const fraction of [0.85, 0.5, 1, 0, 0.999]) {
      const got = call(() => {
        const p = alloc(32);
        ex.an_spectral(f32(mag), mag.length, sr, fraction, p);
        return Array.from(readF64(p, 4));
      });
      compare('centroid, spread', [got[0], got[1]], [spectralCentroid(mag, sr), spectralSpread(mag, sr)]);
      /* at 0.999 and 1 the target is the total itself, which a float sum reaches bins early */
      if (!FLOAT || fraction <= 0.85) compare('rolloff', [got[3]], [spectralRolloff(mag, sr, fraction)]);
      if (fraction === 0.85) compare('spectral flatness', [got[2]], [spectralFlatness(mag)]);
    }
    for (const [coefficients, filters] of [[13, 26], [20, 40], [5, 8], [13, 1], [4, 0], [0, 26]]) {
      if (mag.length < 2) continue;
      /* below 1025 bins the lowest filters are narrower than a bin, and float moves their edges
       * across one, taking a log energy from 1e-10 to a real value */
      if (FLOAT && mag.length < 1025) continue;
      const ts = mfccFromSpectrum(mag, sr, { coefficients, filters });
      const got = call(() => {
        const p = alloc(4 * coefficients);
        const n = ex.an_mfcc_spectrum(f32(mag), mag.length, sr, coefficients, filters, p);
        return n === coefficients ? Array.from(readF32(p, n)) : null;
      });
      compare('mfcc from spectrum', got, Array.from(ts));
    }
  }
  for (const sr of RATES) {
    const m = realish(sr);
    const sigs = [sine(440, sr, 2048), noise('analysis/desc/' + sr, 2048), m.pluck.subarray(5000, 7048), m.vowels[3].subarray(8000, 9000), new Float32Array(2048)];
    for (const n of [0, 1, 2, 3]) sigs.push(sine(1000, sr, n, 1, 1));
    for (const x of sigs) {
      const got = call(() => {
        const p = alloc(16);
        ex.an_time(f32(x), x.length, p);
        return Array.from(readF64(p, 2));
      });
      compare('rms, zcr', got, [rms(x), zcr(x)]);
      for (const [coefficients, filters] of [[13, 26], [20, 40]]) {
        /* Float: a buffer under 2048 samples transforms to under 1025 bins (as above), and a pure
         * sine leaves most filters on the float transform's rounding floor, near -140 dB of the
         * peak, where the double transform's floor is under the 1e-10 the log adds; the two then
         * take different logs of nothing. */
        if (FLOAT && (x.length < 2048 || x === sigs[0])) continue;
        const ts = mfcc(x, sr, { coefficients, filters });
        const g = call(() => {
          const p = alloc(4 * coefficients);
          const n = ex.an_mfcc(f32(x), x.length, sr, coefficients, filters, p);
          return n === coefficients ? Array.from(readF32(p, n)) : null;
        });
        compare('mfcc', g, Array.from(ts));
      }
    }
  }

  /* ---- loudness ---- */

  for (const sr of [22050, 32000, 44100, 48000, 88200, 96000, 192000]) {
    const { shelf: s, highpass: h } = kWeightingCoeffs(sr);
    const got = call(() => {
      const p = alloc(80);
      ex.an_kweighting(sr, p);
      return Array.from(readF64(p, 10));
    });
    compare('k-weighting coefficients', got, [s.b0, s.b1, s.b2, s.a1, s.a2, h.b0, h.b1, h.b2, h.a1, h.a2]);
  }
  /* resetAt above 0: reset() before that block, under rows of their own */
  function meter(sr, left, right, block, resetAt = 0) {
    const ch = right ? 2 : 1;
    const m = new LoudnessMeter(sr, ch);
    const want = [];
    for (let i = 0, b = 0; i < left.length; i += block, b++) {
      if (resetAt > 0 && b === resetAt) m.reset();
      m.push(left, right, i, Math.min(left.length, i + block));
      want.push(m.momentary(), m.shortTerm(), m.integrated(), m.range(), m.truePeak());
    }
    const got = call(() => {
      const polls = Math.ceil(left.length / block);
      const p = alloc(8 * 5 * polls);
      const n = ex.an_loudness(sr, ch, f32(left), right ? f32(right) : 0, left.length, block, p, resetAt);
      return n === polls ? Array.from(readF64(p, 5 * polls)) : null;
    });
    const tag = resetAt ? ' reset()' : '';
    if (got === null) {
      compare('loudness levels' + tag, null, []);
      return;
    }
    const levels = (a) => a.filter((_, i) => i % 5 !== 4);
    const peaks = (a) => a.filter((_, i) => i % 5 === 4);
    /* one comparison per poll, so a level's scale is its own */
    for (let i = 0; i < want.length; i += 5) compare('loudness levels' + tag, levels(got.slice(i, i + 5)), levels(want.slice(i, i + 5)));
    compare('loudness true peak' + tag, peaks(got), peaks(want));
  }
  /* noise whose level steps every half second, so the gates and the range have work */
  function steps(sr, seconds, label) {
    const x = noise(label, Math.round(seconds * sr));
    const r = rng(label + '/levels');
    const seg = Math.round(0.5 * sr);
    for (let s = 0; s * seg < x.length; s++) {
      const g = Math.pow(10, (-50 + 48 * r()) / 20);
      for (let i = s * seg; i < Math.min(x.length, (s + 1) * seg); i++) x[i] *= g;
    }
    return x;
  }
  for (const sr of RATES) {
    const m = realish(sr);
    const tenth = Math.round(0.1 * sr);
    meter(sr, sine(997, sr, 5 * sr), null, tenth);
    meter(sr, noise('analysis/loud/' + sr, 5 * sr, 0.1), null, 1000);
    const pluckRight = new Float32Array(m.chord.left.length);
    pluckRight.set(m.pluck.subarray(0, pluckRight.length));
    meter(sr, m.chord.left, pluckRight, tenth);
    meter(sr, m.chord.left, new Float32Array(m.chord.left.length), 777);
    meter(sr, steps(sr, 8, 'analysis/steps/' + sr), null, tenth);
    meter(sr, new Float32Array(2 * sr), null, tenth);
    meter(sr, sine(500, sr, Math.round(0.3 * sr)), null, 1);
    meter(sr, m.drums, m.drums, 4096);
    /* reset() halfway: the stepped noise mono, the chord and pluck in stereo */
    meter(sr, steps(sr, 8, 'analysis/steps/' + sr), null, tenth, 40);
    meter(sr, m.chord.left, pluckRight, tenth, 11);
  }
  meter(44100, steps(44100, 40, 'analysis/steps/long'), steps(44100, 40, 'analysis/steps/long/r'), 4410);

  /* ---- formants ---- */

  /* A glottal pulse train through a five-formant cascade of the TypeScript resonators. */
  function vowel(sr, seconds, f0, formants) {
    const n = Math.round(seconds * sr);
    const x = new Float32Array(n);
    const period = sr / f0;
    for (let t = 0; t < n; t += period) x[Math.floor(t)] = 1;
    for (const [f, bw] of formants) {
      const r = new Resonator(sr);
      r.set(f, bw);
      r.process(x, 0, n);
    }
    return x;
  }
  const VOWELS = [
    [[730, 60], [1090, 90], [2440, 120], [3400, 150], [4500, 200]],
    [[270, 50], [2290, 100], [3010, 120], [3500, 150], [4500, 200]],
    [[300, 50], [870, 70], [2240, 110], [3400, 150], [4500, 200]],
  ];
  function cFormants(x, sr, center, winSec, decim, order) {
    return call(() => {
      const cap = 64;
      const p = alloc(16 * cap);
      const n = ex.an_formants(f32(x), x.length, sr, center, winSec, decim, order, p, cap);
      if (n < 0) return null;
      return Array.from(readF64(p, 2 * Math.min(n, cap)));
    });
  }
  for (const sr of RATES) {
    const m = realish(sr);
    const sigs = VOWELS.map((v, i) => vowel(sr, 0.3, 100 + 15 * i, v)).concat(m.vowels, [noise('analysis/formant/' + sr, sr >> 2), new Float32Array(sr >> 2)]);
    for (const x of sigs) {
      const mid = x.length >> 1;
      for (const [center, winSec, decim, order] of [
        [mid, 0.04, 4, 14],
        [mid, 0.025, 4, 14],
        [mid, 0.04, 2, 10],
        [mid, 0.04, 6, 18],
        [Math.round(x.length * 0.3), 0.04, 4, 12],
        [0, 0.04, 4, 14],
        [x.length - 1, 0.04, 4, 14],
        [x.length + 5000, 0.04, 4, 14],
        [mid, 0.002, 4, 14],
        /* windows past the signal: an infinite or huge one is the whole signal, wherever the
         * centre; a NaN, negative or minus infinite one is empty */
        [mid, Infinity, 4, 14],
        [0, Infinity, 2, 10],
        [x.length + 5000, 1e12, 4, 14],
        [mid, 2.5e9 / sr, 4, 14],
        [mid, -Infinity, 4, 14],
        [mid, NaN, 4, 14],
        [mid, -0.04, 4, 14],
      ]) {
        /* Float: a window as long as the signal correlates thousands of decimated samples, and
         * float moves the weaker poles past the formant gates (5.9e-2 paired, 7.0e-2 unpaired,
         * measured), across the 700 Hz bandwidth cut among them. The double build is exact there. */
        if (FLOAT && winSec * sr > x.length) continue;
        const ts = estimateFormants(x, sr, center, winSec, decim, order);
        compareList('formants', cFormants(x, sr, center, winSec, decim, order), ts.flatMap((f) => [f.f, f.bw]), 2, (a, b) => Math.abs(a - b) <= 0.02 * b);
      }
    }
  }
  {
    /* Math.hypot is V8's own algorithm; the C++ follows it */
    const r = rng('analysis/hypot');
    const got = [];
    const want = [];
    for (let i = 0; i < 200000; i++) {
      const a = (r() * 2 - 1) * Math.pow(10, Math.floor(r() * 12 - 6));
      const b = i % 3 === 0 ? r() * 2 - 1 : (r() * 2 - 1) * Math.pow(10, Math.floor(r() * 12 - 6));
      got.push(ex.an_hypot(a, b));
      want.push(Math.hypot(a, b));
    }
    for (const [a, b] of [[0, 0], [-0, 3], [Infinity, NaN], [NaN, 1], [3, 4], [1e300, 1e300], [1e-310, 1e-310]]) {
      got.push(ex.an_hypot(a, b));
      want.push(Math.hypot(a, b));
    }
    /* the float build's Hypot is plain float arithmetic, nothing to hold against V8's */
    if (!FLOAT) for (let i = 0; i < got.length; i++) compare('hypot', [got[i]], [want[i]]);
  }

  /* ---- resonator ---- */

  for (const sr of RATES) {
    const settings = [
      [500, 50],
      [0, 200],
      [2500, 100],
      [0.45 * sr + 100, 30],
      [1000, 0.5],
      [1000, 2 * sr],
      [-50, 80],
      [7000, 1500],
    ];
    for (const kind of [0, 1]) {
      for (const [f, bw] of settings) {
        const n = 2000;
        const x = new Float64Array(n);
        x[0] = 1;
        x[1] = 0.25;
        x[7] = NaN;
        x[9] = Infinity;
        x[11] = -0.5;
        const u = kind === 0 ? new Resonator(sr) : new AntiResonator(sr);
        u.set(f, bw);
        const want = Array.from(x, (v) => u.next(v));
        const got = call(() => {
          const p = alloc(8 * n);
          ex.an_resonator_next(kind, sr, f, bw, f64(x), n, p);
          return Array.from(readF64(p, n));
        });
        compare('resonator', got, want);
      }
      /* blocks of noise then silence, settings swept per block with non-finite ones among them */
      const block = 128;
      const x = new Float32Array(sr);
      x.set(noise('analysis/res/' + sr, sr >> 2, 0.5));
      x[1000] = NaN;
      x[1001] = -Infinity;
      const blocks = Math.ceil(x.length / block);
      const sets = [];
      for (let b = 0; b < blocks; b++) {
        if (b % 17 === 5) sets.push(NaN, 100);
        else if (b % 17 === 9) sets.push(800, Infinity);
        else sets.push(200 + ((b * 37) % 3800), 40 + ((b * 13) % 260));
      }
      /* and again with reset() before block 99: in the Resonator's ring at 44.1 and 48 kHz, in the noise at 96 */
      for (const [flush, resetAt] of [[0, 0], [1, 0], [0, 99], [1, 99]]) {
        const y = x.slice();
        const u = kind === 0 ? new Resonator(sr) : new AntiResonator(sr);
        for (let b = 0, i = 0; i < y.length; i += block, b++) {
          if (resetAt > 0 && b === resetAt) u.reset();
          u.set(sets[2 * b], sets[2 * b + 1]);
          u.process(y, i, Math.min(y.length, i + block));
          if (flush && kind === 0) u.flush();
        }
        const got = call(() => {
          const p = f32(x);
          ex.an_resonator(kind, sr, f64(sets), p, x.length, block, flush, resetAt);
          return Array.from(readF32(p, x.length));
        });
        compare(resetAt ? 'resonator reset()' : 'resonator', got, Array.from(y));
      }
    }
  }
  for (const sr of [8000, 13999, 14000, 16000, 19000, 22050, 28000, 32000, 40000, 44100, 48000, 64000, 96000, 192000]) {
    const h = higherPoleCorrection(sr);
    const got = call(() => {
      const p = alloc(24);
      ex.an_hpc(sr, p);
      return Array.from(readF64(p, 3));
    });
    compare('higher-pole correction', got, [h.stages, h.hz, h.bw]);
  }
}

/* ---- run and report ---- */

/* the rendered material first, on V8's Math, so both runs analyse the same input */
for (const sr of RATES) realish(sr);
await withMusl(() => {
  MODE = 'musl';
  suite();
});
MODE = 'v8';
if (!GATED_ONLY) suite();

let failed = 0;
const fmt = (r) => (r ? r.fig.toExponential(2) : '-').padStart(9);
process.stdout.write(`bellows/analysis/*.h and dsp/resonator.h against src/analysis/*.ts and dsp/resonator.ts (${REAL})\n`);
process.stdout.write(`gated: the TypeScript on the module's musl libm; V8: on V8's own Math, for information\n\n`);
process.stdout.write(`  ${'row'.padEnd(26)} ${'gated'.padStart(9)}  ${'gate'.padStart(12)}  ${'values'.padStart(7)}  ${'V8'.padStart(9)}  differ\n`);
for (const r of rows.values()) {
  const m = r.musl;
  /* the double build: every value Object.is equal, a zero's sign included */
  const bad = !(m && m.fig <= r.gate && (FLOAT || m.differ === 0));
  if (bad) failed++;
  const v = r.v8;
  const note = !FLOAT && LIBM[base(r.name)] && v && v.differ ? `  ${LIBM[base(r.name)]}` : '';
  process.stdout.write(
    `  ${r.name.padEnd(26)} ${fmt(m)}  gate ${r.gate.toExponential(1).padStart(7)}  ${String(m ? m.values : 0).padStart(7)}  ${fmt(v)}  ${String(v ? v.differ : 0).padStart(6)}${bad ? '  FAIL' : ''}${note}\n`,
  );
}
process.stdout.write(`\n${failed ? 'FAILED' : 'ok'}: ${rows.size - failed} of ${rows.size} inside their gates\n`);
if (failed && !REPORT) process.exit(1);
