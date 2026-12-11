/*
 * The dynamics detectors, the C++ (bellows/fx/dynamics.h, built to WebAssembly in double) against
 * the TypeScript (src/fx/dynamics.ts), on their state rather than their output.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/dynamics-dsp.mjs [--report]
 *
 * A dB level, a gain or a window sum off in its last bit almost never reaches a float sample, so
 * test/parity.mjs cannot see one. Here both run the same input one sample at a time and the
 * state after each sample is compared: the compressor's envelope (it smooths 20 log10 of the
 * level), the limiter's required reduction (20 log10 again) and its running window sum (the
 * TypeScript adds and subtracts; it never sums afresh), and the floor and the dB to gain
 * conversion directly. Each figure is the worst absolute difference. The TypeScript runs on the
 * module's libm (test/musl.mjs), so log10 and exp are the same functions on both sides and every
 * gate is identity; --report also prints the figures with V8's Math.
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';
import { compressorDef, limiterDef } from '../../bellows/src/fx/dynamics.ts';
import { rng } from '../../bellows/src/core/prng.ts';
import { withMusl } from './musl.mjs';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const REPORT = process.argv.includes('--report');
const INCLUDE = process.env.DYN_INCLUDE || join(PKG, '..', 'bellows-embedded', 'src');
const out = join(PKG, 'build', 'dynamics-dsp.wasm');
buildWasm([join(PKG, 'test', 'dynamics-dsp.cpp')], out, { include: [INCLUDE], runtime: join(PKG, 'src', 'rt.c'), defines: ['BELLOWS_REAL=double'] });
const ex = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(out)), {}).exports;
ex.dd_init();

/* bursts of seeded noise from silence to +6 dB, so the detectors attack, hold and release */
function input(n, sr) {
  const r = rng('dynamics-dsp');
  const l = new Float32Array(n);
  const rr = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    const t = i / sr;
    const env = 2 * Math.max(0, Math.sin(2 * Math.PI * 1.7 * t)) ** 3;
    l[i] = env * (2 * r() - 1);
    rr[i] = env * (2 * r() - 1);
  }
  return [l, rr];
}

const f32 = (n) => {
  const p = ex.bw_alloc(4 * n);
  return { p, view: () => new Float32Array(ex.memory.buffer, p, n) };
};
const f64 = (n) => {
  const p = ex.bw_alloc(8 * n);
  return { p, view: () => new Float64Array(ex.memory.buffer, p, n) };
};
const worst = (a, b) => {
  let m = 0;
  for (let i = 0; i < a.length; i++) {
    const d = Math.abs(a[i] - b[i]);
    if (!(d <= m)) m = d;
  }
  return m;
};

function compressorRow(sr, n, params) {
  const [l, r] = input(n, sr);
  const fx = compressorDef.create(sr, params);
  const ts = new Float64Array(n);
  const tl = l.slice();
  const tr = r.slice();
  for (let i = 0; i < n; i++) {
    fx.process(tl, tr, i, i + 1);
    ts[i] = fx.env;
  }
  const L = f32(n), R = f32(n), E = f64(n);
  L.view().set(l);
  R.view().set(r);
  ex.dd_compressor(sr, params.threshold, params.ratio, params.knee, params.attack, params.release, params.makeup, L.p, R.p, n, E.p);
  return worst(ts, E.view());
}

function limiterRow(sr, n, params) {
  const [l, r] = input(n, sr);
  const fx = limiterDef.create(sr, params);
  const renv = new Float64Array(n);
  const sum = new Float64Array(n);
  const tl = l.slice();
  const tr = r.slice();
  for (let i = 0; i < n; i++) {
    fx.process(tl, tr, i, i + 1);
    renv[i] = fx.renv;
    sum[i] = fx.avgSum;
  }
  const L = f32(n), R = f32(n), E = f64(n), S = f64(n);
  L.view().set(l);
  R.view().set(r);
  ex.dd_limiter(sr, params.ceiling, params.release, L.p, R.p, n, E.p, S.p);
  return { renv: worst(renv, E.view()), sum: worst(sum, S.view()) };
}

/* dynamics.ts's FLOOR_LIN, computed when it loads, so with V8's Math whatever runs later */
const FLOOR_LIN = Math.pow(10, -96 / 20);

function conversions() {
  /* 20 log10 x over five decades, and exp(db * LN10 / 20) over the detectors' range, as dynamics.ts writes them */
  let level = 0;
  let gain = 0;
  for (let i = 0; i <= 20000; i++) {
    const x = 10 ** (-5 + (5 * i) / 20000);
    level = Math.max(level, Math.abs(ex.dd_level_db(x) - (x > FLOOR_LIN ? 20 * Math.log10(x) : -96)));
    const db = -96 + (120 * i) / 20000;
    gain = Math.max(gain, Math.abs(ex.dd_gain(db) - Math.exp(db * (Math.LN10 / 20))));
  }
  return { level, gain, floor: Math.abs(ex.dd_floor_lin() - FLOOR_LIN) };
}

function figures() {
  const rows = [];
  const c = conversions();
  rows.push(['floor, 10^(-96/20)', c.floor]);
  rows.push(['level, 20 log10 x', c.level]);
  rows.push(['gain, exp(db LN10/20)', c.gain]);
  for (const sr of [44100, 48000, 96000]) {
    const n = 2 * sr;
    rows.push([`compressor env @${sr}`, compressorRow(sr, n, { threshold: -30, ratio: 6, knee: 6, attack: 0.002, release: 0.08, makeup: -1 })]);
    const lim = limiterRow(sr, n, { ceiling: -18, release: 0.02 });
    rows.push([`limiter reduction @${sr}`, lim.renv]);
    rows.push([`limiter window sum @${sr}`, lim.sum]);
  }
  return rows;
}

const onMusl = await withMusl(figures);
const onV8 = REPORT ? figures() : null;
const e2 = (x) => x.toExponential(1);
process.stdout.write('dynamics state, C++ against TypeScript, worst absolute difference (TypeScript on musl)\n\n');
let failed = 0;
onMusl.forEach(([name, fig], i) => {
  const bad = !(fig === 0);
  if (bad) failed++;
  process.stdout.write(`  ${name.padEnd(28)} ${e2(fig).padStart(8)}${bad ? '  FAIL' : ''}${onV8 ? `   with V8's Math ${e2(onV8[i][1])}` : ''}\n`);
});
process.stdout.write(`\n${failed ? 'FAILED' : 'ok'}: ${onMusl.length - failed} of ${onMusl.length} identical\n`);
if (failed && !REPORT) process.exit(1);
