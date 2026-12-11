/*
 * The double build's conversions (bellows/core/fastmath.h) against the TypeScript's forms:
 * fm::PowTwo is Math.pow(2, x), CentsRatio Math.pow(2, c / 1200), SemisRatio Math.pow(2, s / 12),
 * DbToGain Math.pow(10, db / 20), and fm::Pow is Math.pow, at the arguments the engines pass.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/fastmath.mjs [--report]
 *
 * The TypeScript side runs on the module's libm (test/musl.mjs), so a faithful build computes the
 * same doubles and every gate is identity. What this guards is the compiler: at -O2 clang turns
 * pow(2, x) into exp2(x), pow(x, 0.5) into sqrt and pow(x, 2) into x * x, and folds pow of
 * constants with the host's libm, and none of those is pow to the last bit. The wasm build passes
 * -fno-builtin-pow (bellows-embedded/tools/wasm/host.mjs) so they stay calls to musl's pow.
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';
import { withMusl } from './musl.mjs';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const REPORT = process.argv.includes('--report');
const out = join(PKG, 'build', 'fastmath.wasm');
buildWasm([join(PKG, 'test', 'fastmath.cpp')], out, { include: [join(PKG, '..', 'bellows-embedded', 'src')], runtime: join(PKG, 'src', 'rt.c'), defines: ['BELLOWS_REAL=double'] });
const ex = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(out)), {}).exports;

/* count of arguments where the two differ, and the worst relative difference */
function sweep(n, arg, mine, theirs) {
  let differ = 0;
  let worst = 0;
  for (let i = 0; i <= n; i++) {
    const x = arg(i / n);
    const a = mine(x);
    const b = theirs(x);
    if (!Object.is(a, b)) {
      differ++;
      worst = Math.max(worst, Math.abs(a - b) / Math.abs(b));
    }
  }
  return { n: n + 1, differ, worst };
}

function figures() {
  const N = 200000;
  return [
    /* pitch bends, glides and vibrato in octaves */
    ['PowTwo, Math.pow(2, x)', sweep(N, (t) => -10 + 20 * t, ex.fm_pow_two, (x) => Math.pow(2, x))],
    /* detune and fine tune in cents */
    ['CentsRatio, Math.pow(2, c/1200)', sweep(N, (t) => -2400 + 4800 * t, ex.fm_cents_ratio, (c) => Math.pow(2, c / 1200))],
    /* transposition and keytracking in semitones */
    ['SemisRatio, Math.pow(2, s/12)', sweep(N, (t) => -96 + 192 * t, ex.fm_semis_ratio, (s) => Math.pow(2, s / 12))],
    ['DbToGain, Math.pow(10, db/20)', sweep(N, (t) => -120 + 144 * t, ex.fm_db_to_gain, (db) => Math.pow(10, db / 20))],
    /* the shapes clang rewrites: a square, a square root, a reciprocal */
    ['Pow(x, 2)', sweep(N, (t) => 1e-3 + 10 * t, (x) => ex.fm_pow(x, 2), (x) => Math.pow(x, 2))],
    ['Pow(x, 0.5)', sweep(N, (t) => 1e-3 + 10 * t, (x) => ex.fm_pow(x, 0.5), (x) => Math.pow(x, 0.5))],
    ['Pow(x, -1)', sweep(N, (t) => 1e-3 + 10 * t, (x) => ex.fm_pow(x, -1), (x) => Math.pow(x, -1))],
    ['Pow(10, -4.8), constant', sweep(0, () => 0, () => ex.fm_pow_const(), () => Math.pow(10, -4.8))],
  ];
}

const onMusl = await withMusl(figures);
const onV8 = REPORT ? figures() : null;
const e2 = (x) => x.toExponential(1);
process.stdout.write('double conversions, C++ against the TypeScript forms on musl: arguments that differ\n\n');
let failed = 0;
onMusl.forEach(([name, f], i) => {
  const bad = f.differ > 0;
  if (bad) failed++;
  const v8 = onV8 ? `   with V8's Math ${onV8[i][1].differ} differ, worst ${e2(onV8[i][1].worst)}` : '';
  process.stdout.write(`  ${name.padEnd(32)} ${String(f.differ).padStart(6)} of ${f.n}${bad ? `, worst ${e2(f.worst)}  FAIL` : ''}${v8}\n`);
});
process.stdout.write(`\n${failed ? 'FAILED' : 'ok'}: ${onMusl.length - failed} of ${onMusl.length} identical\n`);
if (failed && !REPORT) process.exit(1);
