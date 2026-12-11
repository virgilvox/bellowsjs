/*
 * The plugin against the TypeScript: every unit the module carries, played through the real
 * kernel both ways and compared.
 *
 *   npm test -w packages/bellows-wasm        build, then compare, gated
 *   ... parity.mjs --report                  print the figures without gating
 *   ... --only=va,plate --no-change --defaults --single   take a row apart
 *   ... --musl                               every row with the TypeScript on the module's libm
 *
 * Each engine row is one channel playing three overlapping notes with params off their defaults,
 * one param changed while all three sound, and the notes released, rendered once with the
 * TypeScript engine ('va') and once with the module's ('wasm-va'), with the same seed. Each effect
 * row runs the same TypeScript VA chord into the TypeScript effect and into the module's, params
 * off their defaults and one changed mid-render. A row therefore sees creation params, a live
 * setParam, polyphony and the per-voice streams, where bellows-embedded's parity rows play one
 * note on creation params. Each row runs at 44.1, 48 and 96 kHz, because the module serves every
 * rate from one build.
 *
 * The figure is the RMS of the difference over the RMS of the TypeScript render, both channels,
 * and the gate is on the worst of the three rates. The module computes in double where the
 * TypeScript does and stores float where it does (bellows-embedded's BELLOWS_REAL), so a row is
 * the TypeScript's samples bit for bit and its gate is EXACT, 1e-12 only so a row reads as a
 * figure. Rows in LIBM are not: the module's libm (musl) and V8's Math (fdlibm) differ in the last
 * bit of atan2, sin, cos, pow and exp on 0.15 to 1.4 percent of inputs (measured on 200000 each),
 * and those rows carry it into the output. LIBM below gives their bounds and reasons; with the
 * TypeScript on musl (test/musl.mjs) they are gated exact like the rest. A wrong param mapping
 * lands between 1e-1 and 1.
 *
 * Then the paths: the plugin's worklet script is run in a worklet scope on this thread
 * (renderWorkletInProcess, what a page without an OfflineAudioContext gets) and its output must be
 * bit for bit what register() and renderOffline gave for the same score, so the script a page
 * loads is the code this file measured.
 *
 * Last, a rate above the module's (bw_max_rate, 192 kHz): the module makes no voice or effect
 * there, so each wasm- unit is the TypeScript's own and its render must be bit for bit the
 * TypeScript's, on the units whose buffers are sized for the top rate.
 */

import { renderOffline } from 'bellowsjs';
import { renderWorkletInProcess } from '../../bellows/src/kernel/offline-context.ts';
import { readFileSync } from 'node:fs';
import { bellowsWasm, engineIds, effectIds } from '../dist/index.js';
import { ENGINES, EFFECTS, RATES, SECONDS, changer, engineScore, fxScore, rowScore } from './rows.mjs';
import { withMusl } from './musl.mjs';

const REPORT = process.argv.includes('--report');
const ONLY = (process.argv.find((a) => a.startsWith('--only=')) ?? '').slice(7).split(',').filter(Boolean);
const NO_CHANGE = process.argv.includes('--no-change');
const DEFAULTS = process.argv.includes('--defaults');
const SINGLE = process.argv.includes('--single');
const MUSL = process.argv.includes('--musl');
const DIAG = ONLY.length > 0 || NO_CHANGE || DEFAULTS || SINGLE || MUSL;

const opts = { single: SINGLE };
const P = (row) => (DEFAULTS ? {} : row.params);
const change = (kind, row) => (NO_CHANGE ? undefined : changer(kind, row));

function render(score, sampleRate, onBlock, seconds = SECONDS) {
  return renderOffline(score, { seconds, sampleRate, onBlock });
}

function relErr(a, b) {
  let d = 0;
  let s = 0;
  for (const ch of ['left', 'right']) {
    const x = a[ch];
    const y = b[ch];
    for (let i = 0; i < x.length; i++) {
      d += (x[i] - y[i]) ** 2;
      s += x[i] ** 2;
    }
  }
  return { rel: Math.sqrt(d / Math.max(s, 1e-30)), rms: Math.sqrt(s / (2 * a.left.length)) };
}

function identical(a, b) {
  for (const ch of ['left', 'right']) {
    if (a[ch].length !== b[ch].length) return false;
    for (let i = 0; i < a[ch].length; i++) if (!Object.is(a[ch][i], b[ch][i])) return false;
  }
  return true;
}

/* Every row is exact but these, where libm's last bit reaches the output (see the header). Each is
 * gated twice: as a page plays it, at a measured bound, and with the TypeScript computing through
 * the module's own libm (test/musl.mjs), where it must be exact like the rest, so what is left
 * between V8's Math and the module is libm's last bit and nothing else. */
const EXACT = 1e-12;
const LIBM = {
  string: { gate: 1e-16, why: 'the bow friction curve is a Math.pow per sample' },
  freeze: { gate: 1e-17, why: 'the held phase advances by atan2 differences each hop, through cos and sin' },
  denoise: { gate: 1e-17, why: "the noise floor's rise and smoothing coefficients come from pow and exp" },
  'va/bounded': { gate: 1e-11, why: 'above the crossover each oscillator is a cos and a sin per sample' },
};
for (const [name, row] of [...Object.entries(ENGINES), ...Object.entries(EFFECTS)]) {
  row.gate = LIBM[name]?.gate ?? EXACT;
  row.why = LIBM[name]?.why;
  row.libm = name in LIBM;
}

const plugin = bellowsWasm();
plugin.register();
const pick = (name) => !ONLY.length || ONLY.includes(name);

const rows = [];
async function measure(kind, name, row) {
  const id = row.engine ?? name;
  const pair = (sr) => {
    const ts = render(rowScore(kind, id, row, P(row), opts), sr, change(kind, row), row.seconds);
    const wa = render(rowScore(kind, 'wasm-' + id, row, P(row), opts), sr, change(kind, row), row.seconds);
    return relErr(ts, wa).rel;
  };
  /* an effect row's VA chord is the TypeScript's on both sides, so both renders run inside withMusl */
  const figs = MUSL ? await withMusl(() => RATES.map(pair)) : RATES.map(pair);
  const musl = row.libm && !MUSL ? await withMusl(() => RATES.map(pair)) : null;
  rows.push({ kind, name, figs, musl, worst: Math.max(...figs), gate: row.gate, why: row.why });
}
for (const [name, row] of Object.entries(ENGINES)) if (pick(name)) await measure('engine', name, row);
for (const [name, row] of Object.entries(EFFECTS)) if (pick(name)) await measure('effect', name, row);

/* A unit that only plays a registered bank (the sampler) has no plugin def to render here;
 * test/banks.mjs covers it, and the bank-backed granular, through the bank exports. */
const bankOnly = new Set(
  JSON.parse(readFileSync(new URL('../src/manifest.gen.json', import.meta.url), 'utf8'))
    .filter((u) => u.bankOnly)
    .map((u) => u.id),
);
const covered = new Set(rows.map((r) => r.name.split('/')[0]));
const missing = DIAG ? [] : [...engineIds, ...effectIds].filter((u) => !covered.has(u) && !bankOnly.has(u));

const e2 = (x) => x.toExponential(1);
process.stdout.write(`bellows-wasm against the TypeScript: rel RMS of the difference, ${SECONDS} s a row\n\n`);
process.stdout.write(`  ${'unit'.padEnd(16)} ${RATES.map((r) => String(r).padStart(8)).join('')}      gate\n`);
let failed = 0;
for (const r of rows) {
  /* negated, so a NaN figure fails */
  const bad = !(r.worst <= r.gate) || (r.musl && !(Math.max(...r.musl) <= EXACT));
  if (bad) failed++;
  const musl = r.musl ? `   on musl ${r.musl.map(e2).join(' ')}` : '';
  process.stdout.write(
    `  ${r.name.padEnd(16)} ${r.figs.map((f) => e2(f).padStart(8)).join('')}  ${e2(r.gate).padStart(8)}${bad ? '  FAIL' : ''}${musl}${r.why ? '   ' + r.why : ''}\n`,
  );
}
if (missing.length) process.stdout.write(`\nnot covered: ${missing.join(', ')}\n`);

/* The worklet script, run in a worklet scope, against register() + renderOffline. */
const pathChecks = DIAG
  ? []
  : [
      ['va', engineScore('wasm-va', ENGINES.va)],
      ['string', engineScore('wasm-string', ENGINES.string)],
      ['plate', fxScore('wasm-plate', EFFECTS.plate)],
      ['limiter', fxScore('wasm-limiter', EFFECTS.limiter, { ...EFFECTS.limiter.params, truePeak: 1 })],
    ];
let paths = 0;
if (pathChecks.length) process.stdout.write('\nthe worklet script against the calling thread, bit for bit\n\n');
for (const [name, score] of pathChecks) {
  const sr = 48000;
  const a = render(score, sr);
  const b = renderWorkletInProcess(score, { frames: Math.ceil(SECONDS * sr), sampleRate: sr, plugins: [plugin] });
  const same = identical(a, b);
  if (!same) paths++;
  process.stdout.write(`  ${name.padEnd(16)} ${same ? 'identical' : 'DIFFERENT ' + e2(relErr(a, b).rel)}\n`);
}

/* Above the module's rate every wasm- unit is the TypeScript's. */
const ABOVE = 384000;
const aboveChecks = DIAG
  ? []
  : [
      ['engine', 'string/20hz', ENGINES['string/20hz']],
      ['engine', 'string', ENGINES.string],
      ['engine', 'pluck', { ...ENGINES.pluck, notes: [{ t: 0, hz: 25, vel: 0.9, off: 0.5 }] }],
      ['engine', 'tube', { ...ENGINES.tube, notes: [{ t: 0, hz: 30, vel: 0.9, off: 0.5 }] }],
      ['effect', 'limiter', EFFECTS.limiter],
      ['effect', 'compressor', { ...EFFECTS.compressor, params: { ...EFFECTS.compressor.params, lookahead: 0.01 } }],
      ['effect', 'chorus', EFFECTS.chorus],
      ['effect', 'flanger', EFFECTS.flanger],
    ];
let above = 0;
if (aboveChecks.length) process.stdout.write(`\nat ${ABOVE} Hz, above the module's rate, the TypeScript's own units, bit for bit\n\n`);
for (const [kind, name, row] of aboveChecks) {
  const id = row.engine ?? name.split('/')[0];
  const a = render(rowScore(kind, id, row), ABOVE, changer(kind, row), row.seconds);
  const b = render(rowScore(kind, 'wasm-' + id, row), ABOVE, changer(kind, row), row.seconds);
  const same = identical(a, b);
  if (!same) above++;
  process.stdout.write(`  ${name.padEnd(16)} ${same ? 'identical' : 'DIFFERENT ' + e2(relErr(a, b).rel)}\n`);
}

const ok = !failed && !paths && !above && !missing.length;
process.stdout.write(
  `\n${ok ? 'ok' : 'FAILED'}: ${rows.length - failed} of ${rows.length} rows inside their gates` +
    `${pathChecks.length ? `, ${pathChecks.length - paths} of ${pathChecks.length} paths identical` : ''}` +
    `${aboveChecks.length ? `, ${aboveChecks.length - above} of ${aboveChecks.length} identical above the module's rate` : ''}\n`,
);
if (!REPORT && !ok) process.exit(1);
