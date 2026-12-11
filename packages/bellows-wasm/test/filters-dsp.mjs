/*
 * The filters' non-finite policy, the C++ (bellows/dsp/filters.h, built to WebAssembly in double)
 * against the TypeScript (src/dsp/filters.ts): a setter handed a non-finite value is ignored and
 * keeps the last good setting, and a non-finite input sample is read as 0.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/filters-dsp.mjs [--report]
 *
 * Each unit runs twice: on seeded noise with every setter called once per argument with a
 * non-finite value partway, and on the same noise holding a NaN and an infinity. Its output must
 * be the TypeScript's bit for bit.
 * Without the policy one NaN latches the unit's state, and every sample after it is NaN. The
 * TypeScript runs on the module's libm (test/musl.mjs), since the coefficients go through tan and
 * exp, so every gate is identity.
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';
import { DcBlocker, LadderFilter, OnePole, Svf } from '../../bellows/src/dsp/filters.ts';
import { rng } from '../../bellows/src/core/prng.ts';
import { withMusl } from './musl.mjs';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const REPORT = process.argv.includes('--report');
const INCLUDE = process.env.FD_INCLUDE || join(PKG, '..', 'bellows-embedded', 'src');
const out = join(PKG, 'build', 'filters-dsp.wasm');
buildWasm([join(PKG, 'test', 'filters-dsp.cpp')], out, { include: [INCLUDE], runtime: join(PKG, 'src', 'rt.c'), defines: ['BELLOWS_REAL=double'] });
const ex = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(out)), {}).exports;

const N = 4096;
const POISON = 1500;

function input(dirty) {
  const r = rng('filters-dsp');
  const x = new Float32Array(N);
  for (let i = 0; i < N; i++) x[i] = 2 * r() - 1;
  if (dirty) {
    x[700] = NaN;
    x[1100] = Infinity;
  }
  return x;
}

/* the same sequence as fd_run, in the TypeScript */
function ts(unit, sr, x, poison) {
  const svf = new Svf(sr);
  const ladder = new LadderFilter(sr);
  const one = new OnePole(sr);
  const dc = new DcBlocker(sr);
  svf.set(1200, 0.7);
  ladder.set(1200, 0.4, 1.5);
  one.setLowpass(2000);
  const y = new Float32Array(N);
  for (let i = 0; i < N; i++) {
    if (i === poison) {
      svf.set(NaN, 0.7);
      svf.set(1200, Infinity);
      svf.set(1200, 0.7, -Infinity);
      ladder.set(NaN, 0.4, 1.5);
      ladder.set(1200, NaN, 1.5);
      ladder.set(1200, 0.4, Infinity);
      one.setLowpass(NaN);
      one.setHighpass(Infinity);
    }
    y[i] = [svf, ladder, one, dc][unit].next(x[i]);
  }
  return y;
}

const pIn = ex.bw_alloc(4 * N);
const pOut = ex.bw_alloc(4 * N);

function figures() {
  const rows = [];
  for (const [what, x, poison] of [
    ['setters', input(false), POISON],
    ['samples', input(true), -1],
  ]) {
    for (const sr of [44100, 48000, 96000]) {
      /* the DcBlocker has no setter, so only its samples row means anything */
      ['Svf', 'LadderFilter', 'OnePole', 'DcBlocker'].forEach((name, unit) => {
        if (what === 'setters' && name === 'DcBlocker') return;
        new Float32Array(ex.memory.buffer, pIn, N).set(x);
        ex.fd_run(unit, sr, pIn, pOut, N, poison);
        const c = new Float32Array(ex.memory.buffer, pOut, N);
        const t = ts(unit, sr, x, poison);
        let differ = 0;
        let nonFinite = 0;
        for (let i = 0; i < N; i++) {
          if (!Object.is(c[i], t[i])) differ++;
          if (!Number.isFinite(c[i])) nonFinite++;
        }
        rows.push([`${name} ${what} @${sr}`, { differ, nonFinite }]);
      });
    }
  }
  return rows;
}

const onMusl = await withMusl(figures);
const onV8 = REPORT ? figures() : null;
process.stdout.write('filters fed non-finite values, C++ against TypeScript: samples that differ (TypeScript on musl)\n\n');
let failed = 0;
onMusl.forEach(([name, f], i) => {
  const bad = f.differ > 0;
  if (bad) failed++;
  const v8 = onV8 ? `   with V8's Math ${onV8[i][1].differ}` : '';
  process.stdout.write(`  ${name.padEnd(30)} ${String(f.differ).padStart(5)} of ${N}${f.nonFinite ? `, ${f.nonFinite} not finite` : ''}${bad ? '  FAIL' : ''}${v8}\n`);
});
process.stdout.write(`\n${failed ? 'FAILED' : 'ok'}: ${onMusl.length - failed} of ${onMusl.length} identical\n`);
if (failed && !REPORT) process.exit(1);
