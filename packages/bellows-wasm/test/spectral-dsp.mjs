/*
 * The FFT and STFT under the spectral effects, the C++ (bellows/dsp/fft.h, stft.h, built to
 * WebAssembly) against the TypeScript (src/dsp/fft.ts, stft.ts), on the same seeded input.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/spectral-dsp.mjs [--report]
 *
 * Every row compares a float array the TypeScript fills with the one the module fills, and is
 * gated on identity: every value Object.is equal. Transform figures are the worst absolute
 * difference over the largest TypeScript magnitude; window figures are the worst absolute
 * difference; STFT figures are the worst absolute difference over a full scale input, and the
 * relative RMS. They are printed, 'same' where the arrays are identical.
 *
 * The suite runs twice. The gated run has the TypeScript on the module's own Math.cos and
 * Math.sin (test/musl.mjs), the only transcendentals in fft.ts and stft.ts (the twiddles and the
 * windows), so every row must be identical: a difference left is a transcription bug. Then on
 * V8's own Math, as a page runs it: identical too, but for the rows in LIBM, which carry V8's last
 * bit of a 2048-point twiddle or window cosine (V8 and musl differ on 31 of the 2048) through to
 * the output, and are held to a stated bound there. Swapping musl's cos alone makes them
 * identical; its sin alone does not.
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';
import { Fft, RealFft, hann, hamming, blackmanHarris } from '../../bellows/src/dsp/fft.ts';
import { StftProcessor } from '../../bellows/src/dsp/stft.ts';
import { rng } from '../../bellows/src/core/prng.ts';
import { withMusl } from './musl.mjs';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const REPORT = process.argv.includes('--report');
const out = join(PKG, 'build', 'spectral-dsp.wasm');
/* the module's own build: double, as the TypeScript computes (BELLOWS_REAL) */
buildWasm([join(PKG, 'test', 'spectral-dsp.cpp')], out, {
  include: [join(PKG, '..', 'bellows-embedded', 'src')],
  runtime: join(PKG, 'src', 'rt.c'),
  defines: ['BELLOWS_REAL=' + (process.env.BELLOWS_WASM_REAL || 'double')],
});
const ex = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(out)), {}).exports;

/* The Math functions the gated run takes from musl. */
const FNS = ['cos', 'sin'];
/* Rows that differ on V8's Math, with the bound held there (a little above measured on
 * 2026-12-10: 2.2e-19 and 8.2e-21) and the calls behind it. */
const LIBM = {
  'stft 2048/512 odd bins out max': { gate: 1e-18, why: 'Math.cos in the 2048-point twiddles and Hann window' },
  'stft 2048/512 odd bins out rel rms': { gate: 1e-19, why: 'as above' },
};

function arr(n) {
  const p = ex.bw_alloc(4 * n);
  return { p, n, get: () => new Float32Array(ex.memory.buffer, p, n) };
}
function put(a, src) {
  a.get().set(src);
}
const noise = (label, n) => {
  const r = rng(label);
  const x = new Float32Array(n);
  for (let i = 0; i < n; i++) x[i] = 2 * r() - 1;
  return x;
};
const maxAbs = (x) => x.reduce((m, v) => Math.max(m, Math.abs(v)), 0);
const maxDiff = (a, b, from = 0) => {
  let m = 0;
  for (let i = from; i < a.length; i++) m = Math.max(m, Math.abs(a[i] - b[i]));
  return m;
};
const identical = (...pairs) => pairs.every(([a, b]) => a.length === b.length && a.every((v, i) => Object.is(v, b[i])));

/* Every comparison, made once with each Math (see the end). Returns the rows. */
function suite() {
  const rows = [];
  const row = (name, fig, same) => rows.push({ name, fig, same });

  for (const n of [2, 4, 8, 256, 1024, 2048]) {
    const nb = (n >> 1) + 1;
    const x = noise('fft/' + n, n);
    const ts = new RealFft(n);
    const re = new Float32Array(nb), im = new Float32Array(nb);
    ts.forward(x, re, im);
    const a = arr(n), r = arr(nb), i = arr(nb), o = arr(n);
    put(a, x);
    if (!ex.sd_real_forward(n, a.p, r.p, i.p)) throw new Error('RealFft Init failed at ' + n);
    const scale = Math.max(maxAbs(re), maxAbs(im));
    row(`real forward ${n}`, Math.max(maxDiff(r.get(), re), maxDiff(i.get(), im)) / scale, identical([r.get(), re], [i.get(), im]));
    /* inverse of the TypeScript bins, so the two inverses see the same input */
    const back = new Float32Array(n);
    ts.inverse(re, im, back);
    put(r, re);
    put(i, im);
    ex.sd_real_inverse(n, r.p, i.p, o.p);
    row(`real inverse ${n}`, maxDiff(o.get(), back) / maxAbs(back), identical([o.get(), back]));

    const cr = noise('cfft/re/' + n, n), ci = noise('cfft/im/' + n, n);
    for (const inverse of [0, 1]) {
      const tr = cr.slice(), tim = ci.slice();
      const f = new Fft(n);
      inverse ? f.inverse(tr, tim) : f.forward(tr, tim);
      const wr = arr(n), wi = arr(n);
      put(wr, cr);
      put(wi, ci);
      ex.sd_complex(n, wr.p, wi.p, inverse);
      const s = Math.max(maxAbs(tr), maxAbs(tim));
      row(`complex ${inverse ? 'inverse' : 'forward'} ${n}`, Math.max(maxDiff(wr.get(), tr), maxDiff(wi.get(), tim)) / s, identical([wr.get(), tr], [wi.get(), tim]));
    }
  }

  for (const [kind, name, fn] of [[0, 'hann', hann], [1, 'hamming', hamming], [2, 'blackman-harris', blackmanHarris]]) {
    for (const n of [1024, 2048]) {
      const w = arr(n);
      ex.sd_window(kind, n, w.p);
      const t = fn(n);
      row(`${name} ${n}`, maxDiff(w.get(), t), identical([w.get(), t]));
    }
  }

  /*
   * [n, hop]. The effects run hop n/4, where the overlap-add sum is 1.5 everywhere. Hop 1000 of 1024
   * is the far edge of what stft.ts accepts: the sum falls to 3.7e-6 at offset 12, so synthesis
   * multiplies by 2.7e5 there, which magnified any last-place difference while the C++ was float.
   */
  const STFT = [
    [1024, 256],
    [2048, 512],
    [1024, 1000],
  ];
  for (const [n, hop] of STFT) {
    for (const mode of [0, 1]) {
      const len = 6 * n;
      const sr = 48000;
      const x = new Float32Array(len);
      const r = rng('stft/' + n);
      for (let t = 0; t < len; t++) x[t] = 0.6 * Math.sin((2 * Math.PI * 431 * t) / sr) + 0.4 * (2 * r() - 1);
      const p = new StftProcessor(n, hop);
      if (mode === 1) p.spectral = (re, im) => { for (let k = 1; k < re.length; k += 2) re[k] = im[k] = 0; };
      const y = new Float32Array(len);
      for (let t = 0; t < len; t++) y[t] = p.tick(x[t]);
      const a = arr(len), o = arr(len);
      put(a, x);
      if (!ex.sd_stft(n, hop, a.p, o.p, len, mode)) throw new Error('StftProcessor Init failed');
      const w = o.get();
      let d = 0, s = 0;
      for (let t = 0; t < len; t++) { d += (w[t] - y[t]) ** 2; s += y[t] ** 2; }
      const same = identical([w, y]);
      row(`stft ${n}/${hop}${mode ? ' odd bins out' : ''} max`, maxDiff(w, y), same);
      row(`stft ${n}/${hop}${mode ? ' odd bins out' : ''} rel rms`, Math.sqrt(d / s), same);
    }
  }
  return rows;
}

const gated = await withMusl(suite, FNS);
const v8 = suite();

let failed = 0;
const fig = (r) => (r.same ? 'same' : r.fig.toExponential(2));
process.stdout.write('bellows/dsp/fft.h and stft.h against src/dsp/fft.ts and stft.ts\n');
process.stdout.write(`gated: every value identical, with the TypeScript on musl's ${FNS.join(' and ')}; V8: on V8's own Math, identical but for the bounds given\n\n`);
process.stdout.write(`  ${'row'.padEnd(36)} ${'musl'.padStart(9)}  ${'V8'.padStart(9)}  V8 gate\n`);
gated.forEach((g, i) => {
  const v = v8[i];
  const libm = LIBM[g.name];
  const bad = !g.same || (libm ? !(v.fig <= libm.gate) : !v.same);
  if (bad) failed++;
  process.stdout.write(
    `  ${g.name.padEnd(36)} ${fig(g).padStart(9)}  ${fig(v).padStart(9)}  ${(libm ? libm.gate.toExponential(1) : 'same').padStart(7)}${bad ? '  FAIL' : ''}${libm ? '   ' + libm.why : ''}\n`,
  );
});
process.stdout.write(`\n${failed ? 'FAILED' : 'ok'}: ${gated.length - failed} of ${gated.length} inside their gates\n`);
if (failed && !REPORT) process.exit(1);
