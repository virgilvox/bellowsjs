/*
 * The west coast voice's low pass gate, the C++ (bellows/engines/westcoast.h, built to
 * WebAssembly in double) against the TypeScript (src/engines/westcoast.ts), on its cutoff and
 * level at every control tick rather than on the output.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/westcoast-dsp.mjs [--report]
 *
 * The cutoff is a double that reaches the audio only through the Svf's coefficients, and a last
 * bit there almost never survives the float output, so test/parity.mjs cannot see it. The
 * TypeScript computes it as exp(log 16000 * (1 - c) + log(40 * 500^v) * c); the float build folds
 * the logs into one exp2, which is a different rounding of the same curve. Each figure is the
 * count of ticks whose cutoff or level differ. The TypeScript runs on the module's libm
 * (test/musl.mjs), so every gate is identity; --report adds the figures with V8's Math.
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';
import { westcoastEngine } from '../../bellows/src/engines/westcoast.ts';
import { rng } from '../../bellows/src/core/prng.ts';
import { withMusl } from './musl.mjs';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const REPORT = process.argv.includes('--report');
const INCLUDE = process.env.WC_INCLUDE || join(PKG, '..', 'bellows-embedded', 'src');
const out = join(PKG, 'build', 'westcoast-dsp.wasm');
buildWasm([join(PKG, 'test', 'westcoast-dsp.cpp')], out, { include: [INCLUDE], runtime: join(PKG, 'src', 'rt.c'), defines: ['BELLOWS_REAL=double'] });
const ex = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(out)), {}).exports;

const f64 = (n) => {
  const p = ex.bw_alloc(8 * n);
  return { p, view: () => new Float64Array(ex.memory.buffer, p, n) };
};

function row(sr, color, decay, freq) {
  const ticks = Math.floor((1.2 * sr) / 16);
  const v = westcoastEngine.createVoice(sr, { lpgColor: color, lpgDecay: decay }, rng('westcoast-dsp'));
  v.noteOn(freq, 0.9);
  const l = new Float32Array(16);
  const r = new Float32Array(16);
  const C = f64(ticks);
  const A = f64(ticks);
  ex.wc_gate(sr, color, decay, freq, ticks, C.p, A.p);
  const cut = C.view();
  const amp = A.view();
  let differ = 0;
  for (let t = 0; t < ticks; t++) {
    if (t === ticks >> 1) v.noteOff();
    l.fill(0);
    r.fill(0);
    v.process(l, r, 0, 16);
    if (!Object.is(v.lpg.cutoffHz, cut[t]) || !Object.is(v.amp, amp[t])) differ++;
  }
  return { ticks, differ };
}

function figures() {
  const rows = [];
  for (const sr of [44100, 48000, 96000]) {
    for (const [color, decay] of [
      [1, 0.5],
      [0.7, 0.5],
      [0.3, 2],
      [0.55, 5],
    ]) {
      rows.push([`color ${color}, decay ${decay} @${sr}`, row(sr, color, decay, 110)]);
    }
  }
  return rows;
}

const onMusl = await withMusl(figures);
const onV8 = REPORT ? figures() : null;
process.stdout.write('west coast gate, C++ against TypeScript: control ticks whose cutoff or level differ (TypeScript on musl)\n\n');
let failed = 0;
onMusl.forEach(([name, f], i) => {
  const bad = f.differ > 0;
  if (bad) failed++;
  process.stdout.write(`  ${name.padEnd(30)} ${String(f.differ).padStart(5)} of ${f.ticks}${bad ? '  FAIL' : ''}${onV8 ? `   with V8's Math ${onV8[i][1].differ}` : ''}\n`);
});
process.stdout.write(`\n${failed ? 'FAILED' : 'ok'}: ${onMusl.length - failed} of ${onMusl.length} identical\n`);
if (failed && !REPORT) process.exit(1);
