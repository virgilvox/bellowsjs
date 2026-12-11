/*
 * The TypeScript DSP that had no C++ until now, held against its C++ (built to WebAssembly from
 * test/offline.cpp, outside the module and its ABI) on the same input:
 *
 *   timeStretch, pitchShiftOffline        bellows/fx/timestretch.h     src/fx/spectral.ts
 *   Stft, Istft, StftProcessor windows    bellows/dsp/stft.h           src/dsp/stft.ts
 *   WavetableSet.fromFrames, levelFor,    bellows/dsp/wavetable_build.h, src/dsp/wavetable.ts,
 *     classicWavetables, a voice on a set   engines/wavetable.h          src/engines/wavetable.ts
 *   Adsr.fill                             bellows/dsp/envelopes.h      src/dsp/envelopes.ts
 *   the NamedRng helpers                  bellows/core/prng.h          src/core/prng.ts
 *   the sampler's velocity crossfade      bellows/engines/sampler.h    src/engines/sampler.ts
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/offline-dsp.mjs [--report] [--gated-only]
 *
 * A row's figure is the worst absolute difference over the largest TypeScript magnitude in each
 * comparison; a result on one side only (a throw against a success) or a different length is
 * Infinity. Where the TypeScript throws, the C++ returns false, and the row compares those too.
 *
 * The TypeScript side runs twice, as in analysis.mjs. Inside withMusl (test/musl.mjs) Math's
 * transcendentals are the module's own musl, so every row of the double build is gated EXACT (0):
 * a difference left over is a transcription bug. It then runs on V8's own Math, and that figure is
 * printed beside it for information. LIBM names the calls behind the rows where the two differ.
 *
 * BELLOWS_WASM_REAL=float builds the microcontroller profile, and the rows take FLOAT gates, set a
 * little above what float measures: how close float stays, not a claim that it is exact. The phase
 * vocoder rows compare envelopes there rather than samples (see vocoder()).
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';
import { withMusl } from './musl.mjs';
import { timeStretch, pitchShiftOffline } from '../../bellows/src/fx/spectral.ts';
import { Stft, Istft, StftProcessor } from '../../bellows/src/dsp/stft.ts';
import { hann, hamming, blackmanHarris } from '../../bellows/src/dsp/fft.ts';
import { WavetableSet, classicWavetables } from '../../bellows/src/dsp/wavetable.ts';
import { makeWavetableEngine } from '../../bellows/src/engines/wavetable.ts';
import { Adsr } from '../../bellows/src/dsp/envelopes.ts';
import { SamplerBank, makeSamplerEngine, velCrossfadeGain } from '../../bellows/src/engines/sampler.ts';
import { rng } from '../../bellows/src/core/prng.ts';
import { pluckEngine } from '../../bellows/src/engines/pluck.ts';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const REPORT = process.argv.includes('--report');
const GATED_ONLY = process.argv.includes('--gated-only');
const REAL = process.env.BELLOWS_WASM_REAL || 'double';
const FLOAT = REAL === 'float';
const out = join(PKG, 'build', 'offline.wasm');
buildWasm([join(PKG, 'test', 'offline.cpp')], out, {
  include: [join(PKG, '..', 'bellows-embedded', 'src')],
  runtime: join(PKG, 'src', 'rt.c'),
  defines: ['BELLOWS_REAL=' + REAL],
});
const ex = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(out)), {}).exports;

/* ---- memory: one growing block per name, so the runtime's free lists stay short ---- */

const slots = new Map();
function slot(name, bytes) {
  let size = 16;
  while (size < bytes) size *= 2;
  const have = slots.get(name);
  if (have && have.size >= size) return have.p;
  if (have) ex.bw_free(have.p);
  const p = ex.bw_alloc(size);
  slots.set(name, { p, size });
  return p;
}
const F32 = (p, n) => new Float32Array(ex.memory.buffer, p, n);
const F64 = (p, n) => new Float64Array(ex.memory.buffer, p, n);
const I32 = (p, n) => new Int32Array(ex.memory.buffer, p, n);
function putF32(name, a) {
  const p = slot(name, 4 * a.length);
  F32(p, a.length).set(a);
  return p;
}
function putF64(name, a) {
  const p = slot(name, 8 * a.length);
  F64(p, a.length).set(a);
  return p;
}
const getF32 = (p, n) => Float32Array.from(F32(p, n));
function putLabel(s) {
  const p = slot('label', s.length + 1);
  const b = new Uint8Array(ex.memory.buffer, p, s.length + 1);
  for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i);
  b[s.length] = 0;
  return p;
}
/* the TypeScript's answer, or null where it throws */
function attempt(fn) {
  try {
    return fn();
  } catch {
    return null;
  }
}

/* ---- rows ---- */

const EXACT = 0;
const LIBM = {
  'time stretch': 'Math.atan2, Math.cos, Math.sin, Math.cos in the window',
  'time stretch options': 'as above',
  'time stretch edges': 'as above',
  'pitch shift offline': 'Math.pow, then as above',
  'pitch shift offline edges': 'as above',
  'stft frames, callback': 'Math.cos in the Hann window and the twiddles',
  'stft frames, queue': 'as above',
  istft: 'as above',
  'stft processor windows': 'the twiddles, and Math.cos, Math.sin in the test edit',
  'wavetable fromFrames': 'Math.cos, Math.sin in the twiddles',
  'classic wavetables': 'as above',
  'wavetable voice': 'the set, Math.exp in the Adsr, Math.sin in the LFO, Math.cos, Math.sin in the pan',
  'wavetable voice, set at another rate': 'as above',
  'adsr fill': 'Math.exp in the coefficients',
  'vel crossfade gain': 'Math.sin, Math.cos',
  'sampler voice, crossfade': 'Math.pow, Math.log2, Math.exp, Math.sin, Math.cos',
};
/*
 * The float profile, measured and set a little above. The phase vocoders are compared by envelope
 * there (see vocoder() below), and their figure is float transforms of float input against double
 * ones. Adsr.fill and the voices carry float envelope coefficients through seconds of recursion.
 * Rows left out are exact in float too: integer draws and their counts (int, pick, chance,
 * weighted, shuffle), mip level choice, and zone matching. The one departure by design is the set
 * at another rate: the float build chooses mip levels by the oscillator's rate, not the set's
 * (dsp/wavetable.h), so a set built at one rate and played at another can sound a level apart.
 */
const FLOAT_GATES = {
  'time stretch': 5e-3,
  'time stretch options': 5e-6,
  'time stretch edges': 5e-6,
  'pitch shift offline': 2e-2,
  'pitch shift offline edges': 2e-5,
  'stft frames, callback': 5e-7,
  'stft frames, queue': 5e-7,
  'stft queue overrun keeps the newest': 5e-7,
  istft: 5e-5,
  'stft processor windows': 1e-4,
  'wavetable fromFrames': 2e-7,
  'classic wavetables': 2e-5,
  'wavetable voice': 5e-4,
  'wavetable voice, set at another rate': 2e-1,
  'adsr fill': 2e-3,
  'rng range': 1e-7,
  'rng gauss': 5e-7,
  'rng next': 5e-8,
  /* the reals among the integer draws, on the integers' scale */
  'rng mixed': 1e-12,
  'vel crossfade gain': 2e-7,
  'sampler voice, crossfade': 2e-4,
};
const rows = new Map();
let MODE = 'musl';
function row(name) {
  if (!rows.has(name)) rows.set(name, { name, gate: FLOAT ? (FLOAT_GATES[name] ?? EXACT) : EXACT });
  const r = rows.get(name);
  if (!r[MODE]) r[MODE] = { fig: 0, values: 0, differ: 0 };
  return r[MODE];
}

/* got and want: arrays of numbers, or null for a refusal (a throw, a false). unit floors the
 * scale, for values whose own scale is known (a gain is out of 1). */
function compare(name, got, want, unit = 0) {
  const r = row(name);
  if (got === null || want === null) {
    r.values++;
    if (got !== want) {
      r.fig = Infinity;
      r.differ++;
    }
    return;
  }
  if (got.length !== want.length) {
    r.fig = Infinity;
    r.values++;
    r.differ++;
    return;
  }
  let scale = unit;
  for (const v of want) if (Number.isFinite(v)) scale = Math.max(scale, Math.abs(v));
  for (let i = 0; i < want.length; i++) {
    const a = got[i];
    const b = want[i];
    r.values++;
    if (a === b || (Number.isNaN(a) && Number.isNaN(b))) continue;
    r.differ++;
    const d = !Number.isFinite(a) || !Number.isFinite(b) ? Infinity : Math.abs(a - b) / (scale > 0 ? scale : 1);
    r.fig = Math.max(r.fig, d);
  }
}

/*
 * The phase vocoders in float. Each frame's synthesis phase is carried from the frame before, and
 * the peaks a frame picks decide which phase each bin takes, so a difference in either stays in
 * every later frame. Measured: on the steady inputs float's samples stay within 1e-5 to 1e-2 of
 * the TypeScript's, and at ratio 1 within 1e-6, but on the pluck material, notes and near-silence,
 * they drift up to a whole phase away (figures near 1). The waveform then says nothing about how
 * close float stays, so the float build compares the length and the RMS of each block of 1024
 * samples, on a scale of at least the input's peak (a one-sample input stretches to an envelope
 * near 1e-9). The double build compares samples.
 */
const BLOCK = 1024;
function envelope(x) {
  const e = new Float64Array(Math.ceil(x.length / BLOCK));
  for (let b = 0; b < e.length; b++) {
    let s = 0;
    const to = Math.min(x.length, (b + 1) * BLOCK);
    for (let i = b * BLOCK; i < to; i++) s += x[i] * x[i];
    e[b] = Math.sqrt(s / (to - b * BLOCK));
  }
  return e;
}
function vocoder(name, x, got, want) {
  if (!FLOAT || got === null || want === null || got.length !== want.length) return compare(name, got, want);
  let peak = 0;
  for (const v of x) peak = Math.max(peak, Math.abs(v));
  compare(name, envelope(got), envelope(want), peak);
}

/* ---- signals, made once on V8's Math so both runs see the same input ---- */

const RATES = [44100, 48000, 96000];
function sine(freq, sr, n, amp = 0.8) {
  const x = new Float32Array(n);
  const w = (2 * Math.PI * freq) / sr;
  for (let i = 0; i < n; i++) x[i] = amp * Math.sin(w * i);
  return x;
}
function chord(sr, n) {
  const x = new Float32Array(n);
  for (const f of [220, 277.18, 329.63, 440]) {
    const w = (2 * Math.PI * f) / sr;
    for (let i = 0; i < n; i++) x[i] += 0.2 * Math.sin(w * i) * Math.exp(-i / (0.6 * sr));
  }
  return x;
}
function noise(label, n, amp = 0.5) {
  const r = rng(label);
  const x = new Float32Array(n);
  for (let i = 0; i < n; i++) x[i] = amp * (2 * r() - 1);
  return x;
}
function clicks(sr, n) {
  const x = new Float32Array(n);
  const r = rng('offline/clicks/' + sr);
  for (let t = 0; t < n; t += Math.round(0.09 * sr)) {
    for (let i = 0; i < 400 && t + i < n; i++) x[t + i] = 0.7 * Math.exp(-i / 60) * (2 * r() - 1);
  }
  return x;
}
/* six notes of the TypeScript pluck, one voice each, summed: real instrument material */
function pluckMelody(sr, seconds) {
  const n = Math.round(seconds * sr);
  const l = new Float32Array(n);
  const r = new Float32Array(n);
  const params = {};
  for (const spec of pluckEngine.params) params[spec.name] = spec.default;
  [196, 247, 294, 392, 330, 262].forEach((hz, i) => {
    const v = pluckEngine.createVoice(sr, { ...params }, rng('offline/pluck/' + i));
    const on = Math.round(i * 0.08 * sr);
    const off = Math.round((i * 0.08 + 0.07) * sr);
    v.noteOn(hz, 0.7);
    for (let t = on; t < n; ) {
      let to = Math.min(n, t + 128);
      if (t < off && to > off) to = off;
      v.process(l, r, t, to);
      if (to === off) v.noteOff();
      t = to;
    }
  });
  return l;
}
const material = new Map();
function inputs(sr) {
  if (material.has(sr)) return material.get(sr);
  const n = Math.round(0.3 * sr);
  const m = {
    sine: sine(441, sr, n),
    chord: chord(sr, n),
    noise: noise('offline/noise/' + sr, n),
    clicks: clicks(sr, n),
    pluck: pluckMelody(sr, 0.5),
  };
  material.set(sr, m);
  return m;
}

/* ---- the C++ calls ---- */

function cStretch(x, sr, ratio, opts) {
  const len = ex.og_stretch_length(x.length, ratio);
  const pin = putF32('in', x);
  const pout = slot('out', 4 * Math.max(1, len));
  const ok = ex.og_time_stretch(pin, x.length, sr, ratio, opts?.fftSize ?? 2048, opts?.hop ?? 0, pout, len);
  return ok ? getF32(pout, len) : null;
}
function cPitch(x, sr, semitones) {
  const len = ex.og_pitch_length(x.length, semitones);
  const pin = putF32('in', x);
  const pout = slot('out', 4 * Math.max(1, len));
  return ex.og_pitch_shift(pin, x.length, sr, semitones, pout, len) ? getF32(pout, len) : null;
}

/* frames flattened as re0, im0, re1, im1 ... */
function cStft(n, hop, win, x, block, mode, queue) {
  const bins = (n >> 1) + 1;
  const max = Math.ceil(x.length / Math.max(1, hop)) + 2;
  const pw = win ? putF32('win', win) : 0;
  const px = putF32('in', x);
  const pre = slot('re', 4 * bins * max);
  const pim = slot('im', 4 * bins * max);
  const pd = slot('dropped', 4);
  const count = ex.og_stft(n, hop, pw, px, x.length, block, mode, queue, pre, pim, max, pd);
  if (count < 0) return null;
  const re = getF32(pre, bins * count);
  const im = getF32(pim, bins * count);
  const flat = [];
  for (let f = 0; f < count; f++) flat.push(re.subarray(f * bins, (f + 1) * bins), im.subarray(f * bins, (f + 1) * bins));
  return { frames: flat, dropped: I32(pd, 1)[0] };
}
function tsStft(n, hop, win, x, block, mode) {
  const s = attempt(() => new Stft(n, hop, win ?? undefined));
  if (!s) return null;
  const frames = [];
  const perPush = [];
  if (mode === 0) s.onFrame = (re, im) => frames.push(Float32Array.from(re), Float32Array.from(im));
  for (let i = 0; i < x.length; i += block) {
    const before = frames.length;
    s.push(x, i, Math.min(x.length, i + block));
    if (mode === 1) {
      let f;
      while ((f = s.nextFrame())) frames.push(Float32Array.from(f.re), Float32Array.from(f.im));
    }
    perPush.push(frames.slice(before));
  }
  return { frames, perPush };
}
const flatten = (frames) => {
  let n = 0;
  for (const f of frames) n += f.length;
  const o = new Float32Array(n);
  let at = 0;
  for (const f of frames) {
    o.set(f, at);
    at += f.length;
  }
  return o;
};

function cIstft(n, hop, win, ana, frames) {
  const bins = (n >> 1) + 1;
  const count = frames.length / 2;
  const re = new Float32Array(bins * count);
  const im = new Float32Array(bins * count);
  for (let f = 0; f < count; f++) {
    re.set(frames[2 * f], f * bins);
    im.set(frames[2 * f + 1], f * bins);
  }
  const pw = win ? putF32('win', win) : 0;
  const pa = ana ? putF32('ana', ana) : 0;
  const pre = putF32('re', re);
  const pim = putF32('im', im);
  const po = slot('out', 4 * Math.max(1, count * hop));
  return ex.og_istft(n, hop, pw, pa, pre, pim, count, po) ? getF32(po, count * hop) : null;
}
function tsIstft(n, hop, win, ana, frames) {
  const s = attempt(() => new Istft(n, hop, win ?? undefined, ana ?? undefined));
  if (!s) return null;
  const count = frames.length / 2;
  const y = new Float32Array(count * hop);
  for (let f = 0; f < count; f++) s.pushFrame(frames[2 * f], frames[2 * f + 1], y, f * hop);
  return y;
}

function edit(mode) {
  if (mode === 1) return (re, im) => {
    for (let k = 1; k < re.length; k += 2) re[k] = im[k] = 0;
  };
  if (mode === 2) return (re, im) => {
    for (let k = 0; k < re.length; k++) {
      const c = Math.cos(k);
      const s = Math.sin(k);
      const r = re[k];
      const i = im[k];
      re[k] = r * c - i * s;
      im[k] = r * s + i * c;
    }
  };
  return null;
}
function cProcessor(n, hop, win, x, mode) {
  const pw = win ? putF32('win', win) : 0;
  const px = putF32('in', x);
  const po = slot('out', 4 * x.length);
  return ex.og_stft_processor(n, hop, pw, px, po, x.length, mode) ? getF32(po, x.length) : null;
}
function tsProcessor(n, hop, win, x, mode) {
  const p = attempt(() => new StftProcessor(n, hop, win ?? undefined));
  if (!p) return null;
  p.spectral = edit(mode);
  const y = new Float32Array(x.length);
  for (let t = 0; t < x.length; t++) y[t] = p.tick(x[t]);
  return y;
}

function cBuild(frames, sr) {
  const count = frames.length;
  const length = count ? frames[0].length : 0;
  const flat = new Float32Array(Math.max(1, count * length));
  frames.forEach((f, i) => flat.set(f, i * length));
  const levels = ex.og_wt_levels(length);
  const pf = putF32('frames', flat);
  const pd = slot('data', 4 * Math.max(1, levels * count * length));
  const ph = slot('harm', 4 * Math.max(1, levels));
  if (!ex.og_wt_build(pf, count, length, sr, pd, ph)) return null;
  return [...getF32(pd, levels * count * length), ...Array.from(I32(ph, levels))];
}
function tsSetValues(set) {
  const o = [];
  for (const level of set.levels) for (const f of level) o.push(...f);
  return [...o, ...set.maxHarm];
}

const WT_PARAMS = ['position', 'scanRate', 'scanDepth', 'envToPosition', 'attack', 'decay', 'sustain', 'release', 'filter', 'cutoff', 'resonance', 'pan'];

/* events: [sample, kind, a, b]: 0 note on (hz, velocity), 1 note off, 2 param (name, value) */
function blocks(len, events, apply, process) {
  let e = 0;
  for (let t = 0; t < len; ) {
    while (e < events.length && events[e][0] <= t) apply(events[e++]);
    let to = Math.min(len, t + 128);
    if (e < events.length && events[e][0] < to) to = events[e][0];
    process(t, to);
    t = to;
  }
}
function cWtVoice(frames, setRate, sr, params, events, len) {
  if (cBuild(frames, setRate) === null) return null;
  const pv = putF64('params', WT_PARAMS.map((n) => params[n]));
  const ps = putF64('score', events.flatMap(([t, kind, a, b]) => [t, kind, kind === 2 ? WT_PARAMS.indexOf(a) : a, b]));
  const pl = slot('l', 4 * len);
  const pr = slot('r', 4 * len);
  F32(pl, len).fill(0);
  F32(pr, len).fill(0);
  if (!ex.og_wt_voice(sr, pv, ps, events.length, pl, pr, len)) return null;
  return [...getF32(pl, len), ...getF32(pr, len)];
}
function tsWtVoice(frames, setRate, sr, params, events, len) {
  const set = WavetableSet.fromFrames(frames, setRate);
  const v = makeWavetableEngine(set).createVoice(sr, { ...params }, rng('offline/wt'));
  const l = new Float32Array(len);
  const r = new Float32Array(len);
  blocks(
    len,
    events,
    ([, kind, a, b]) => (kind === 0 ? v.noteOn(a, b) : kind === 1 ? v.noteOff() : v.setParam(a, b)),
    (from, to) => v.process(l, r, from, to),
  );
  return [...l, ...r];
}

function morphFrames(n) {
  const sine = new Float32Array(n);
  const tri = new Float32Array(n);
  const saw = new Float32Array(n);
  const square = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    const t = i / n;
    sine[i] = Math.sin(2 * Math.PI * t);
    tri[i] = t < 0.5 ? 4 * t - 1 : 3 - 4 * t;
    saw[i] = 2 * t - 1;
    square[i] = t < 0.5 ? 1 : -1;
  }
  return [sine, tri, saw, square];
}

/* SetSamplerZone's field order in offline.cpp */
const LOOP_MODE = { none: 0, loop: 1, loopRelease: 2 };
const opt = (v) => (v === undefined ? NaN : v);
const zoneFields = (z) => [
  z.sampleRate, z.rootKey, opt(z.fineTune), z.keyLo, z.keyHi, z.velLo, z.velHi, opt(z.loopStart), opt(z.loopEnd),
  LOOP_MODE[z.loopMode], opt(z.gainDb), opt(z.pan), opt(z.env?.attack), opt(z.env?.hold), opt(z.env?.decay),
  opt(z.env?.sustain), opt(z.env?.release), opt(z.roundRobinGroup), opt(z.seqPosition),
];
const SAMPLER_PARAMS = ['attack', 'decay', 'sustain', 'release', 'loopXfade', 'veltrack', 'gain', 'pan'];

function tone(sr, seconds, hz, partials, decay = 2) {
  const n = Math.round(sr * seconds);
  const x = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    const t = i / sr;
    let s = 0;
    partials.forEach((a, k) => (s += a * Math.sin(2 * Math.PI * hz * (k + 1) * t)));
    x[i] = 0.5 * s * Math.exp(-decay * t) * Math.min(1, i / 32);
  }
  return x;
}
let layeredZones = null;
/* Three velocity layers on one key range, a layer pair inside a round robin group, a stereo pair
 * of layers with loops and envelopes, and a full-range zone the fades never touch. */
function samplerZones() {
  if (layeredZones) return layeredZones;
  const base = { loopMode: 'none', sampleRate: 44100 };
  layeredZones = [
    { ...base, data: tone(44100, 0.4, 220, [1, 0.1]), rootKey: 57, keyLo: 48, keyHi: 71, velLo: 0, velHi: 40 },
    { ...base, data: tone(44100, 0.4, 220, [1, 0.4, 0.2]), rootKey: 57, keyLo: 48, keyHi: 71, velLo: 41, velHi: 90, gainDb: -1 },
    { ...base, data: tone(44100, 0.4, 220, [1, 0.7, 0.5, 0.3]), rootKey: 57, keyLo: 48, keyHi: 71, velLo: 91, velHi: 127, pan: 0.3 },
    { ...base, data: tone(32000, 0.3, 110, [1, 0.5]), sampleRate: 32000, rootKey: 45, keyLo: 36, keyHi: 47, velLo: 0, velHi: 63, roundRobinGroup: 1, seqPosition: 2 },
    { ...base, data: tone(32000, 0.3, 112, [1, 0.3]), sampleRate: 32000, rootKey: 45, keyLo: 36, keyHi: 47, velLo: 0, velHi: 63, roundRobinGroup: 1, seqPosition: 1 },
    { ...base, data: tone(32000, 0.3, 110, [1, 0.8, 0.6]), sampleRate: 32000, rootKey: 45, keyLo: 36, keyHi: 47, velLo: 64, velHi: 127, roundRobinGroup: 2 },
    {
      ...base,
      data: tone(48000, 0.5, 440, [1, 0.3], 0.5),
      dataR: tone(48000, 0.5, 441.5, [1, 0.2, 0.2], 0.6),
      sampleRate: 48000,
      rootKey: 69,
      fineTune: 9,
      keyLo: 72,
      keyHi: 96,
      velLo: 0,
      velHi: 70,
      loopStart: 4000,
      loopEnd: 20000,
      loopMode: 'loop',
    },
    {
      ...base,
      data: tone(48000, 0.5, 440, [1, 0.6, 0.4], 0.5),
      sampleRate: 48000,
      rootKey: 69,
      keyLo: 72,
      keyHi: 96,
      velLo: 71,
      velHi: 127,
      loopStart: 3000,
      loopEnd: 18000,
      loopMode: 'loopRelease',
      env: { attack: 0.01, hold: 0.03, decay: 0.2, sustain: 0.6, release: 0.15 },
    },
    { ...base, data: tone(44100, 0.3, 880, [1]), rootKey: 81, keyLo: 97, keyHi: 108, velLo: 0, velHi: 127 },
  ];
  return layeredZones;
}
/* the module's bank: zone audio copied in once per bank, freed with it */
let bankBlocks = [];
function cBank(zones, width) {
  for (const p of bankBlocks) ex.bw_free(p);
  bankBlocks = [];
  ex.og_sampler_bank(zones.length, width);
  zones.forEach((z, i) => {
    const frames = z.dataR ? Math.min(z.data.length, z.dataR.length) : z.data.length;
    const copy = (d) => {
      const p = ex.bw_alloc(4 * Math.max(1, frames));
      F32(p, frames).set(d.subarray(0, frames));
      bankBlocks.push(p);
      return p;
    };
    const l = copy(z.data);
    const r = z.dataR ? copy(z.dataR) : 0;
    ex.og_sampler_zone(i, putF64('fields', zoneFields(z)), l, r, frames);
  });
}
function tsBank(zones, width) {
  const bank = new SamplerBank({ velXfade: width });
  for (const z of zones) bank.addZone(z);
  return bank;
}

/* ---- every comparison, made once with each Math (see the end) ---- */

function suite() {
  /* ---- time stretch ---- */

  const RATIOS = [0.25, 0.5, 0.8, 1, 1.25, 1.5, 2, 3, 4];
  for (const sr of RATES) {
    const m = inputs(sr);
    for (const [name, x] of Object.entries(m)) {
      for (const ratio of RATIOS) {
        if (sr === 96000 && name !== 'pluck' && name !== 'chord') continue;
        vocoder('time stretch', x, cStretch(x, sr, ratio), attempt(() => timeStretch(x, sr, ratio)));
      }
    }
  }
  {
    const sr = 48000;
    const x = inputs(sr).chord.map((v, i) => v + inputs(sr).noise[i] * 0.2);
    const OPTS = [
      { fftSize: 1024 },
      { fftSize: 512, hop: 64 },
      { fftSize: 512, hop: 256 },
      { fftSize: 256, hop: 100 },
      { fftSize: 256, hop: 3 },
      { fftSize: 4096, hop: 1000 },
      { fftSize: 64, hop: 1 },
      { fftSize: 8, hop: 2 },
      { fftSize: 4 },
      { fftSize: 2048, hop: 1024 },
      { fftSize: 1024, hop: 1000 },
    ];
    for (const opts of OPTS) {
      for (const ratio of [0.5, 1.3, 3.7]) {
        const xs = opts.hop === 1 || opts.hop === 3 ? x.subarray(0, 3000) : x;
        vocoder('time stretch options', xs, cStretch(xs, sr, ratio, opts), attempt(() => timeStretch(xs, sr, ratio, opts)));
      }
    }
    /* where the TypeScript throws: not a power of two, a hop past the window, and Hann at
     * hop = size, which cannot reconstruct; and an empty input, which returns before that test */
    const REFUSE = [{ fftSize: 3 }, { fftSize: 0 }, { fftSize: 1 }, { fftSize: 1000 }, { fftSize: 256, hop: 257 }, { fftSize: 256, hop: 256 }, { fftSize: 2048, hop: 2048 }, { fftSize: 2, hop: 2 }];
    for (const opts of REFUSE) {
      for (const xs of [x.subarray(0, 4000), x.subarray(0, 0), x.subarray(0, 1)]) {
        for (const ratio of [1, 0.25]) vocoder('time stretch edges', xs, cStretch(xs, sr, ratio, opts), attempt(() => timeStretch(xs, sr, ratio, opts)));
      }
    }
    for (const len of [0, 1, 2, 3, 100, 511, 512, 2047, 2048, 2049, 5000]) {
      for (const ratio of [0.25, 0.26, 1, 4, NaN, Infinity, -Infinity, -1, 1e-9, 1e9]) {
        for (const opts of [undefined, { fftSize: 16, hop: 4 }]) {
          const xs = x.subarray(0, len);
          vocoder('time stretch edges', xs, cStretch(xs, sr, ratio, opts), attempt(() => timeStretch(xs, sr, ratio, opts)));
        }
      }
    }
  }

  /* ---- offline pitch shift ---- */

  const SEMIS = [-24, -12, -7, -1, -0.5, 0, 0.3, 1, 5, 12, 24, 30, -40, NaN];
  for (const sr of RATES) {
    const m = inputs(sr);
    for (const name of ['sine', 'chord', 'pluck', 'noise']) {
      if (sr !== 48000 && name === 'noise') continue;
      for (const s of SEMIS) vocoder('pitch shift offline', m[name], cPitch(m[name], sr, s), attempt(() => pitchShiftOffline(m[name], sr, s)));
    }
  }
  {
    const x = inputs(44100).pluck;
    for (const len of [0, 1, 5, 2047, 2048, 4097]) {
      for (const s of [0, 12, -12, 24, -24, 7.3]) {
        const xs = x.subarray(2000, 2000 + len);
        vocoder('pitch shift offline edges', xs, cPitch(xs, 44100, s), attempt(() => pitchShiftOffline(xs, 44100, s)));
      }
    }
  }

  /* ---- STFT halves and custom windows ---- */

  const sig = (sr, n) => {
    const a = inputs(sr);
    const x = new Float32Array(n);
    for (let i = 0; i < n; i++) x[i] = 0.6 * a.chord[i % a.chord.length] + 0.3 * a.noise[i % a.noise.length];
    return x;
  };
  const rect = (n) => new Float32Array(n).fill(1);
  const ramp = (n) => Float32Array.from({ length: n }, (_, i) => 0.25 + 0.75 * Math.sin((Math.PI * (i + 0.5)) / n));
  const WINDOWS = [null, hann, hamming, blackmanHarris, rect, ramp];
  const SIZES = [
    [8, 2],
    [16, 3],
    [64, 7],
    [256, 64],
    [512, 512],
    [1024, 256],
    [1024, 1000],
    [2048, 512],
  ];
  for (const [n, hop] of SIZES) {
    const x = sig(48000, Math.max(6 * n, 3000));
    for (const wf of WINDOWS) {
      const win = wf ? wf(n) : null;
      for (const block of [128, 1, 777]) {
        if (block === 1 && n > 256) continue;
        const ts = tsStft(n, hop, win, x, block, 0);
        const c = cStft(n, hop, win, x, block, 0, 0);
        compare('stft frames, callback', c && flatten(c.frames), ts && flatten(ts.frames));
        const queue = Math.ceil(block / hop) + 1;
        const tq = tsStft(n, hop, win, x, block, 1);
        const cq = cStft(n, hop, win, x, block, 1, queue);
        compare('stft frames, queue', cq && flatten(cq.frames), tq && flatten(tq.frames));
        compare('stft frames, queue', cq && [cq.dropped], tq && [0]);
      }
      /* a queue of one frame under pushes of several hops: the newest frame of each push stays */
      const block = 3 * hop + 5;
      const tq = tsStft(n, hop, win, x, block, 1);
      const cq = cStft(n, hop, win, x, block, 1, 1);
      const newest = tq && tq.perPush.flatMap((f) => f.slice(-2));
      compare('stft queue overrun keeps the newest', cq && flatten(cq.frames), newest && flatten(newest));
    }
  }
  /* Istft over frames a TypeScript Stft made, synthesis and analysis windows in pairs */
  const PAIRS = [
    [null, null],
    [hann, null],
    [hamming, null],
    [hamming, hann],
    [blackmanHarris, hann],
    [rect, hann],
    [ramp, hamming],
    [rect, rect],
  ];
  for (const [n, hop] of SIZES) {
    const x = sig(44100, Math.max(6 * n, 3000));
    for (const [sw, aw] of PAIRS) {
      const win = sw ? sw(n) : null;
      const ana = aw ? aw(n) : null;
      const analysis = tsStft(n, hop, ana ?? win, x, 512, 0);
      if (!analysis) continue;
      compare('istft', cIstft(n, hop, win, ana, analysis.frames), tsIstft(n, hop, win, ana, analysis.frames));
    }
  }
  for (const [n, hop] of [...SIZES, [256, 256], [64, 64], [1024, 1024]]) {
    const x = sig(96000, Math.max(5 * n, 4000));
    for (const wf of WINDOWS) {
      const win = wf ? wf(n) : null;
      for (const mode of [0, 1, 2]) compare('stft processor windows', cProcessor(n, hop, win, x, mode), tsProcessor(n, hop, win, x, mode));
    }
  }

  /* ---- wavetables ---- */

  for (const length of [4, 8, 16, 64, 512, 2048, 4096]) {
    for (const sr of [44100, 48000]) {
      const frames = morphFrames(length);
      compare('wavetable fromFrames', cBuild(frames, sr), attempt(() => tsSetValues(WavetableSet.fromFrames(frames, sr))));
      compare('wavetable fromFrames', cBuild(frames.slice(2, 3), sr), attempt(() => tsSetValues(WavetableSet.fromFrames(frames.slice(2, 3), sr))));
    }
  }
  {
    const r = rng('offline/wt/frames');
    const random = (count, n) => Array.from({ length: count }, () => Float32Array.from({ length: n }, () => 2 * r() - 1));
    const sets = [random(8, 256), random(3, 32), random(1, 4), [new Float32Array(64).fill(0.5)], [Float32Array.from({ length: 16 }, (_, i) => (i === 3 ? NaN : i / 16))]];
    for (const frames of sets) compare('wavetable fromFrames', cBuild(frames, 48000), attempt(() => tsSetValues(WavetableSet.fromFrames(frames, 48000))));
    /* refusals: no frames, a length that is not a power of two of at least 4 */
    for (const frames of [[], [new Float32Array(2)], [new Float32Array(6)], [new Float32Array(0)], [new Float32Array(100)]]) {
      compare('wavetable fromFrames', cBuild(frames, 48000), attempt(() => tsSetValues(WavetableSet.fromFrames(frames, 48000))));
    }
  }
  for (const sr of [22050, 44100, 48000, 96000]) {
    const sets = classicWavetables(sr);
    [sets.saw, sets.square, sets.triangle].forEach((set, shape) => {
      const levels = set.levels.length;
      const pd = slot('data', 4 * levels * 2048);
      const ok = ex.og_wt_classic(shape, sr, pd);
      const values = [];
      for (const level of set.levels) values.push(...level[0]);
      compare('classic wavetables', ok ? Array.from(F32(pd, levels * 2048)) : null, values);
      const hz = [-1, 0, 1, 20, 21.5, 100, 440, 1000, 5000, 11025, 20000, 1e6, NaN, Infinity];
      compare('wavetable level for', hz.map((h) => ex.og_wt_level_for(h)), hz.map((h) => set.levelFor(h)));
    });
  }
  {
    const PARAMS = { position: 0.2, scanRate: 0.7, scanDepth: 0.3, envToPosition: 0.2, attack: 0.01, decay: 0.15, sustain: 0.7, release: 0.12, filter: 0, cutoff: 6000, resonance: 0.2, pan: -0.25 };
    const score = (sr) => [
      [0, 0, 220, 0.8],
      [Math.round(0.05 * sr), 2, 'position', 0.6],
      [Math.round(0.08 * sr), 2, 'scanDepth', 0.6],
      [Math.round(0.1 * sr), 2, 'scanRate', 4],
      [Math.round(0.15 * sr), 0, 3100, 0.6],
      [Math.round(0.2 * sr) + 3, 2, 'filter', 1],
      [Math.round(0.22 * sr), 2, 'cutoff', 2500],
      [Math.round(0.25 * sr), 0, 55, 0.9],
      [Math.round(0.3 * sr), 0, 9000, 0.5],
      [Math.round(0.33 * sr), 2, 'envToPosition', -0.5],
      [Math.round(0.4 * sr), 1, 0, 0],
    ];
    const frames = [...morphFrames(512), ...classicWavetables(44100).saw.levels[0]];
    for (const [setRate, sr] of [
      [44100, 44100],
      [48000, 48000],
      [96000, 96000],
      [44100, 48000],
      [48000, 96000],
      [96000, 44100],
      [22050, 48000],
    ]) {
      const len = Math.round(0.6 * sr);
      const name = setRate === sr ? 'wavetable voice' : 'wavetable voice, set at another rate';
      const fr = frames.map((f) => (f.length === 512 ? f : f.filter((_, i) => i % 4 === 0)));
      compare(name, cWtVoice(fr, setRate, sr, PARAMS, score(sr), len), tsWtVoice(fr, setRate, sr, PARAMS, score(sr), len));
    }
  }

  /* ---- Adsr.fill ---- */

  for (const sr of RATES) {
    const SCRIPTS = [
      [[2, 0.01, 0.1, 0.7, 0.2, 0], [0, 0, 0, 0, 0, 900], [4, 0, 0, 0, 0, 7000], [1, 0, 0, 0, 0, 12000], [4, 0, 0, 0, 0, 5000]],
      [[2, 0, 0, 1, 0, 0], [0, 0, 0, 0, 0, 3], [1, 0, 0, 0, 0, 3], [4, 0, 0, 0, 0, 3]],
      [[2, 0.5, 2, 0.2, 1.5, 0], [0, 0, 0, 0, 0, 5000], [2, 0.001, 0.3, 0.9, 0.05, 1000], [1, 0, 0, 0, 0, 300], [0, 0, 0, 0, 0, 4000], [3, 0, 0, 0, 0, 10], [0, 0, 0, 0, 0, 20000]],
      [[2, NaN, 0.1, 0.5, 0.1, 0], [2, -1, Infinity, 0.5, 0.1, 0], [0, 0, 0, 0, 0, 3000], [2, 0.01, 0.01, 2, 0.01, 500], [1, 0, 0, 0, 0, 4000]],
      [[2, 0.003, 0.05, 0, 0.3, 0], [0, 0, 0, 0, 0, 40000], [1, 0, 0, 0, 0, 1], [1, 0, 0, 0, 0, 30000]],
    ];
    for (const steps of SCRIPTS) {
      const total = steps.reduce((s, st) => s + st[5], 0);
      const want = new Float32Array(total);
      const a = new Adsr(sr);
      let at = 0;
      for (const [kind, p, q, s, r, n] of steps) {
        if (kind === 0) a.trigger();
        else if (kind === 1) a.release();
        else if (kind === 2) a.set(p, q, s, r);
        else if (kind === 3) a.reset();
        a.fill(want, at, at + n);
        at += n;
      }
      const ps = putF64('steps', steps.flat());
      const po = slot('out', 4 * Math.max(1, total));
      const n = ex.og_adsr_fill(sr, ps, steps.length, po);
      compare('adsr fill', n === total ? getF32(po, total) : null, want);
    }
  }

  /* ---- the Rng helpers ---- */

  {
    const values = [0.5, 1, 2, 0, 3, 0.25, 7, 0, 0, 1e-9, 4, 1, 1, 1, 1, 1, 100, 0.1, 0.2, 0.3];
    const pv = putF64('values', values);
    function run(label, ops) {
      const want = [];
      const r = rng(label);
      for (const [kind, a, b] of ops) {
        if (kind === 0) want.push(r.int(a));
        else if (kind === 1) want.push(r.pick(values.slice(a, a + b)) ?? NaN);
        else if (kind === 2) want.push(r.range(a, b));
        else if (kind === 3) want.push(r.chance(a) ? 1 : 0);
        else if (kind === 4) want.push(r.gauss());
        else if (kind === 5) want.push(r.weighted(values.slice(a, a + b)));
        else if (kind === 6) want.push(...r.shuffle(Array.from({ length: a }, (_, i) => i)));
        else want.push(r());
      }
      const outLen = ops.reduce((s, [kind, a]) => s + (kind === 6 ? a : 1), 0);
      const po = slot('rngout', 8 * Math.max(1, outLen));
      const n = ex.og_rng(putLabel(label), putF64('ops', ops.flat()), ops.length, pv, po);
      return { got: n === outLen ? Array.from(F64(po, n)) : null, want };
    }
    const KINDS = { int: 0, pick: 1, range: 2, chance: 3, gauss: 4, weighted: 5, shuffle: 6, next: 7 };
    const LABELS = ['a', 'piece::ch0::v1', 'seq/arp', 'markov', 'offline/rng/' + 12345, ''];
    const gen = rng('offline/rng/args');
    for (const label of LABELS) {
      const sets = {
        int: Array.from({ length: 400 }, (_, i) => [0, [1, 2, 3, 7, 12, 100, 2 ** 20, 2 ** 31 - 1, -5, 0, -(2 ** 31)][i % 11], 0]),
        pick: Array.from({ length: 300 }, (_, i) => [1, i % 20, [1, 2, 5, 20, 0][i % 5]]).map(([k, a, b]) => [k, a, Math.min(b, 20 - a)]),
        range: Array.from({ length: 300 }, (_, i) => [2, [-1, 0, 20, 1e-3][i % 4], [1, 440, 20000, -3][i % 4]]),
        chance: Array.from({ length: 300 }, (_, i) => [3, [0, 0.1, 0.5, 0.9, 1, 0.3, 2, -1, NaN][i % 9], 0]),
        gauss: Array.from({ length: 300 }, () => [4, 0, 0]),
        weighted: Array.from({ length: 300 }, (_, i) => [5, [0, 4, 7, 10, 16, 3][i % 6], [4, 3, 3, 6, 4, 0][i % 6]]),
        shuffle: Array.from({ length: 60 }, (_, i) => [6, [0, 1, 2, 5, 12, 50][i % 6], 0]),
        next: Array.from({ length: 300 }, () => [7, 0, 0]),
      };
      for (const [kind, ops] of Object.entries(sets)) {
        const { got, want } = run(label, ops);
        compare('rng ' + kind, got, want);
      }
      /* interleaved, so each helper's draw count is held against the next one's start */
      const kinds = Object.values(KINDS);
      const mixed = Array.from({ length: 2000 }, () => {
        const k = kinds[(gen() * kinds.length) | 0];
        const pool = sets[Object.keys(KINDS)[k]];
        return pool[(gen() * pool.length) | 0];
      });
      const { got, want } = run(label, mixed);
      compare('rng mixed', got, want);
    }
  }

  /* ---- the sampler's velocity crossfade ---- */

  {
    const RANGES = [[0, 127], [0, 63], [64, 127], [30, 90], [0, 0], [127, 127], [50, 50], [10, 5]];
    const WIDTHS = [0, -1, 1, 4, 10, 30, 127, 300, NaN, Infinity];
    const vels = [...Array.from({ length: 128 }, (_, v) => v), -3, 0.5, 63.5, 64.25, 200, NaN];
    for (const [lo, hi] of RANGES) {
      const z = { data: new Float32Array(4), sampleRate: 44100, rootKey: 60, keyLo: 0, keyHi: 127, velLo: lo, velHi: hi, loopMode: 'none' };
      const pf = putF64('fields', zoneFields(z));
      for (const w of WIDTHS) {
        compare('vel crossfade gain', vels.map((v) => ex.og_vel_gain(pf, v, w)), vels.map((v) => velCrossfadeGain(z, v, w)), 1);
      }
    }
    const zones = samplerZones();
    for (const width of [0, 6, 20, 64, NaN, -2]) {
      cBank(zones, width);
      const bank = tsBank(zones, width);
      const got = [];
      const want = [];
      const po = slot('zones', 4 * 8);
      for (const key of [36, 40, 47, 48, 60, 71, 72, 80, 96, 100, 120]) {
        for (let vel = 0; vel <= 127; vel += 3) {
          for (const rr of [0, 1, 2, 5]) {
            const n = ex.og_sampler_zones_for(key, vel, rr, po);
            got.push(n, ...I32(po, n));
            const zs = bank.zonesFor(key, vel, rr);
            want.push(zs.length, ...zs.map((z) => bank.zones.indexOf(z)));
          }
        }
      }
      compare('sampler zones for, crossfade', got, want);
    }
    for (const sr of RATES) {
      for (const width of [0, 6, 20, 64]) {
        const params = { attack: 0.004, decay: 0.2, sustain: 0.8, release: 0.1, loopXfade: 10, veltrack: 70, gain: -2, pan: 0.1 };
        cBank(zones, width);
        const def = makeSamplerEngine(tsBank(zones, width));
        const VOICES = 4;
        const pp = putF64('params', SAMPLER_PARAMS.map((n) => params[n]));
        const cv = [];
        const tv = [];
        for (let v = 0; v < VOICES; v++) {
          cv.push(ex.og_sampler_voice(sr, pp));
          tv.push(def.createVoice(sr, { ...params }, rng('offline/sampler')));
        }
        const len = Math.round(0.9 * sr);
        const t = (s) => Math.round(s * sr);
        const mtof = (k) => 440 * Math.pow(2, (k - 69) / 12);
        /* [sample, voice, kind, a, b]: 0 on (key, velocity 0..1), 1 off, 2 param (name, value) */
        const events = [
          [0, 0, 0, 60, 0.3],
          [t(0.02), 1, 0, 64, 0.33],
          [t(0.05), 2, 0, 40, 0.5],
          [t(0.1), 3, 0, 80, 0.55],
          [t(0.15), 0, 1],
          [t(0.17), 0, 0, 62, 0.72],
          [t(0.2), 1, 2, 'veltrack', 30],
          [t(0.22), 1, 0, 45, 0.48],
          [t(0.3), 2, 0, 84, 0.6],
          [t(0.35), 3, 1],
          [t(0.36), 3, 0, 67, 0.7],
          [t(0.42), 0, 0, 100, 0.9],
          [t(0.45), 2, 2, 'release', 0.4],
          [t(0.5), 2, 1],
          [t(0.55), 1, 0, 38, 0.52],
          [t(0.6), 0, 1],
          [t(0.62), 3, 0, 75, 1],
          [t(0.7), 1, 1],
          [t(0.75), 3, 1],
        ];
        const wl = new Float32Array(len);
        const wr = new Float32Array(len);
        const pl = slot('l', 4 * len);
        const pr = slot('r', 4 * len);
        F32(pl, len).fill(0);
        F32(pr, len).fill(0);
        let e = 0;
        for (let at = 0; at < len; ) {
          while (e < events.length && events[e][0] <= at) {
            const [, v, kind, a, b] = events[e++];
            if (kind === 0) {
              tv[v].noteOn(mtof(a), b);
              ex.og_sampler_on(cv[v], mtof(a), b);
            } else if (kind === 1) {
              tv[v].noteOff();
              ex.og_sampler_off(cv[v]);
            } else {
              params[a] = b;
              tv[v].setParam(a, b);
              ex.og_sampler_set(cv[v], putF64('params', SAMPLER_PARAMS.map((n) => params[n])));
            }
          }
          let to = Math.min(len, at + 128);
          if (e < events.length && events[e][0] < to) to = events[e][0];
          for (let v = 0; v < VOICES; v++) {
            tv[v].process(wl, wr, at, to);
            ex.og_sampler_mix(cv[v], pl, pr, at, to);
          }
          at = to;
        }
        compare('sampler voice, crossfade', [...getF32(pl, len), ...getF32(pr, len)], [...wl, ...wr]);
      }
    }
  }
}

/* inputs made on V8's Math before either run */
for (const sr of RATES) inputs(sr);
samplerZones();

MODE = 'musl';
await withMusl(suite);
if (!GATED_ONLY) {
  MODE = 'v8';
  suite();
}

const e2 = (x) => (x === 0 ? '0' : x.toExponential(1));
process.stdout.write(`offline DSP, rng helpers and the sampler crossfade: the ${REAL} build against the TypeScript\n`);
process.stdout.write(`figure: worst |C++ - TypeScript| over the largest TypeScript magnitude; the TypeScript on musl is gated, on V8 shown\n\n`);
process.stdout.write(`  ${'row'.padEnd(38)} ${'values'.padStart(9)} ${'musl'.padStart(8)} ${'gate'.padStart(8)} ${'v8'.padStart(8)}\n`);
let failed = 0;
for (const r of rows.values()) {
  const m = r.musl ?? { fig: Infinity, values: 0 };
  const bad = !(m.fig <= r.gate) || m.values === 0;
  if (bad) failed++;
  const v8 = r.v8 ? e2(r.v8.fig) : '-';
  const why = r.v8 && r.v8.fig > 0 && LIBM[r.name] ? `   ${LIBM[r.name]}` : '';
  process.stdout.write(`  ${r.name.padEnd(38)} ${String(m.values).padStart(9)} ${e2(m.fig).padStart(8)} ${e2(r.gate).padStart(8)} ${v8.padStart(8)}${bad ? '  FAIL' : ''}${why}\n`);
}
process.stdout.write(`\n${failed ? 'FAILED' : 'ok'}: ${rows.size - failed} of ${rows.size} rows inside their gates\n`);
if (failed && !REPORT) process.exit(1);
