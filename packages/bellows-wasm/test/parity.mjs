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
 * The module computes in double where the TypeScript does and stores float where it does
 * (bellows-embedded's BELLOWS_REAL), so a row is the TypeScript's samples bit for bit, and that is
 * its gate: every sample of both channels identical (Object.is) at all three rates. The printed
 * figure is the RMS of the difference over the RMS of the TypeScript render, both channels ('same'
 * where every sample is identical). Rows in LIBM are not identical in a page: the module's libm
 * (musl) and V8's Math (fdlibm) differ in the last bit of atan2, sin, cos, pow, exp and tanh on a
 * small share of inputs (0.15 to 1.4 percent of 200000 each for the first five), and those rows
 * carry it into the output. Each LIBM row names the Math functions it reaches and is gated twice:
 * on V8's Math at the bound measured (or, where a feedback loop makes that figure chaotic, printed
 * and not gated), and with only those functions swapped for musl's (test/musl.mjs), where it must
 * be identical like the rest. That second gate is what says the named functions are the whole of
 * the difference. A wrong param mapping lands between 1e-1 and 1.
 *
 * Every wasm- unit a row makes must be the module's own. install.js hands back the TypeScript's
 * voice or effect when the module refuses one (a rate above its own, or no memory), and a row that
 * fell back would hold the TypeScript against itself and pass, so each wasm- def is watched and a
 * row that made any TypeScript unit fails.
 *
 * reset() mid-stream: each effect straight from its def, on seeded noise with its first row's
 * params, reset() between two blocks halfway, the module's against the TypeScript's, gated as the
 * rows are. The kernel never calls reset(), so nothing above reaches it.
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

import { getEffect, getEngine, registerBuiltins, renderOffline, rng } from 'bellowsjs';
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
const e2 = (x) => x.toExponential(1);

const opts = { single: SINGLE };
const P = (row) => (DEFAULTS ? {} : row.params);
const change = (kind, row) => (NO_CHANGE ? undefined : changer(kind, row));

function render(score, sampleRate, onBlock, seconds = SECONDS) {
  return renderOffline(score, { seconds, sampleRate, onBlock });
}

/* rel: RMS of the difference over the RMS of a, both channels. same: every sample Object.is. */
function compare(a, b) {
  let d = 0;
  let s = 0;
  let same = true;
  for (const ch of ['left', 'right']) {
    const x = a[ch];
    const y = b[ch];
    if (x.length !== y.length) same = false;
    for (let i = 0; i < x.length; i++) {
      if (!Object.is(x[i], y[i])) same = false;
      d += (x[i] - y[i]) ** 2;
      s += x[i] ** 2;
    }
  }
  return { same, rel: Math.sqrt(d / Math.max(s, 1e-30)), rms: Math.sqrt(s / (2 * a.left.length)) };
}

/* Every row is gated on identity but these, where libm's last bit reaches the output (see the
 * header). fns: the Math functions the row reaches, found by swapping one at a time, and the only
 * ones swapped for musl's in its second gate. gate: the bound on V8's Math, worst of the three
 * rates, a little above measured (resetGate the same for its reset() row); null where the figure
 * is chaotic and printed only. The 2048-point transform under freeze and denoise is where their
 * Math.cos and Math.sin come in: V8 and musl differ on 31 of its 2048 twiddle cosines and 37 of
 * its sines (the Hann window's are the same arguments). */
const LIBM = {
  'va/bounded': {
    gate: 1e-11,
    fns: ['tanh'],
    why: "the VA's ladder is a Math.tanh per stage per sample, and these notes (11 to 19 kHz) reach inputs where V8's last bit and musl's differ",
  },
  string: { gate: 1e-16, fns: ['pow'], why: 'the bow friction curve is a Math.pow per sample' },
  freeze: {
    gate: 1e-17,
    resetGate: 3e-17,
    fns: ['cos', 'sin'],
    why: 'the 2048-point transform (Math.cos, Math.sin twiddles and window), and the held bins resynthesised through Math.cos and Math.sin each hop',
  },
  denoise: { gate: 1e-17, resetGate: 3e-17, fns: ['cos', 'sin'], why: 'the 2048-point transform: Math.cos and Math.sin in its twiddles and window' },
};
/* The ladder driven hard near the top of its range: four Math.tanh stages and the feedback round
 * them per sample, where a last bit of difference grows to the size of the signal (1.3e-1 and
 * 2.5e-1 at 44.1 and 48 kHz on 2026-12-10). V8's figure is printed and not gated; with musl's tanh
 * (and pow, where the cutoff glides) the rows are identical. */
const LADDER = "the ladder's Math.tanh stages driven hard: chaotic on V8's Math, so printed, not gated";
LIBM['filter/ladder-hot'] = { gate: null, fns: ['tanh', 'pow'], why: LADDER + '; the cutoff glides by Math.pow' };
LIBM['filter/ladder-top'] = { gate: null, fns: ['tanh'], why: LADDER };
for (const [name, row] of [...Object.entries(ENGINES), ...Object.entries(EFFECTS)]) row.libm = LIBM[name] ?? null;
const gateText = (libm) => (libm && !MUSL ? (libm.gate === null ? 'printed' : e2(libm.gate)) : 'same');

/* the TypeScript's own defs, which the reset() rows take straight from the registry */
registerBuiltins();
const plugin = bellowsWasm();
plugin.register();
const pick = (name) => !ONLY.length || ONLY.includes(name);

/* A unit that only plays a registered bank (the sampler) has no plugin def to render here;
 * test/banks.mjs covers it, and the bank-backed granular, through the bank exports. */
const bankOnly = new Set(
  JSON.parse(readFileSync(new URL('../src/manifest.gen.json', import.meta.url), 'utf8'))
    .filter((u) => u.bankOnly)
    .map((u) => u.id),
);

/* What each wasm- def made since the last take(): the module's own units, and the TypeScript's
 * it fell back to. The module's are install.js's WasmVoice and WasmEffect. */
const made = { module: 0, ts: 0 };
const isModule = (o) => o?.constructor?.name === 'WasmVoice' || o?.constructor?.name === 'WasmEffect';
const count = (o) => (isModule(o) ? made.module++ : made.ts++, o);
for (const id of engineIds) {
  if (bankOnly.has(id)) continue;
  const def = getEngine('wasm-' + id);
  const createVoice = def.createVoice;
  def.createVoice = function (...args) {
    return count(createVoice.apply(this, args));
  };
}
for (const id of effectIds) {
  const def = getEffect('wasm-' + id);
  const create = def.create;
  def.create = function (...args) {
    return count(create.apply(this, args));
  };
}
function take() {
  const m = { ...made };
  made.module = 0;
  made.ts = 0;
  return m;
}
/* a gated row made only the module's units, and some */
const allModule = (m) => m.ts === 0 && m.module > 0;

const rows = [];
async function measure(kind, name, row) {
  const id = row.engine ?? name;
  const pair = (sr) => {
    const ts = render(rowScore(kind, id, row, P(row), opts), sr, change(kind, row), row.seconds);
    take();
    const wa = render(rowScore(kind, 'wasm-' + id, row, P(row), opts), sr, change(kind, row), row.seconds);
    return { ...compare(ts, wa), made: take() };
  };
  /* an effect row's VA chord is the TypeScript's on both sides, so both renders run inside withMusl */
  const figs = MUSL ? await withMusl(() => RATES.map(pair)) : RATES.map(pair);
  const musl = row.libm && !MUSL ? await withMusl(() => RATES.map(pair), row.libm.fns) : null;
  const all = [...figs, ...(musl ?? [])];
  const fellBack = all.some((f) => !allModule(f.made));
  const worst = Math.max(...figs.map((f) => f.rel));
  let bad;
  if (row.libm && !MUSL) bad = (row.libm.gate !== null && !(worst <= row.libm.gate)) || !musl.every((f) => f.same);
  else bad = !figs.every((f) => f.same);
  rows.push({ kind, name, figs, musl, libm: row.libm, bad: bad || fellBack, fellBack });
}
for (const [name, row] of Object.entries(ENGINES)) if (pick(name)) await measure('engine', name, row);
for (const [name, row] of Object.entries(EFFECTS)) if (pick(name)) await measure('effect', name, row);

const covered = new Set(rows.map((r) => r.name.split('/')[0]));
const missing = DIAG ? [] : [...engineIds, ...effectIds].filter((u) => !covered.has(u) && !bankOnly.has(u));

const cell = (f) => (f.same ? 'same' : e2(f.rel));
process.stdout.write(`bellows-wasm against the TypeScript: rel RMS of the difference ('same': every sample identical), ${SECONDS} s a row\n\n`);
process.stdout.write(`  ${'unit'.padEnd(20)} ${RATES.map((r) => String(r).padStart(8)).join('')}      gate\n`);
let failed = 0;
for (const r of rows) {
  if (r.bad) failed++;
  const gate = gateText(r.libm);
  const musl = r.musl ? `   with musl ${r.libm.fns.join(', ')}: ${r.musl.map(cell).join(' ')}` : '';
  process.stdout.write(
    `  ${r.name.padEnd(20)} ${r.figs.map((f) => cell(f).padStart(8)).join('')}  ${gate.padStart(8)}${r.bad ? '  FAIL' : ''}` +
      `${r.fellBack ? '  (a wasm- unit fell back to the TypeScript)' : ''}${musl}${r.libm ? '   ' + r.libm.why : ''}\n`,
  );
}
if (missing.length) process.stdout.write(`\nnot covered: ${missing.join(', ')}\n`);

/* ---------------- reset() mid-stream ---------------- */

const BLOCK = 128;
function resetInput(sr) {
  const r = rng('wasm-parity/reset');
  const n = sr;
  const left = new Float32Array(n);
  const right = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    const e = 0.6 * Math.sin((Math.PI * i) / n);
    left[i] = e * (2 * r() - 1);
    right[i] = e * (2 * r() - 1);
  }
  return { left, right };
}
/* One second through the effect in blocks, reset() before the block at `at` (none when -1). */
function resetRun(def, sr, params, at) {
  const fx = def.create(sr, { ...params });
  const { left, right } = resetInput(sr);
  for (let i = 0; i < left.length; i += BLOCK) {
    if (i === at) fx.reset();
    fx.process(left, right, i, Math.min(left.length, i + BLOCK));
  }
  return { left, right };
}
const resetRows = [];
if (!NO_CHANGE && !DEFAULTS && !SINGLE) {
  for (const id of effectIds) {
    if (ONLY.length && !ONLY.includes(id) && !ONLY.includes('reset')) continue;
    const params = EFFECTS[id]?.params ?? {};
    const libm = LIBM[id] ?? null;
    const pair = (sr) => {
      const at = BLOCK * Math.round(sr / 2 / BLOCK);
      const ts = resetRun(getEffect(id), sr, params, at);
      take();
      const wa = resetRun(getEffect('wasm-' + id), sr, params, at);
      const made = take();
      /* for information: how much of the TypeScript's output reset() moved */
      const moved = compare(ts, resetRun(getEffect(id), sr, params, -1));
      return { ...compare(ts, wa), made, moved: !moved.same };
    };
    const figs = MUSL ? await withMusl(() => RATES.map(pair)) : RATES.map(pair);
    const musl = libm && !MUSL ? await withMusl(() => RATES.map(pair), libm.fns) : null;
    const all = [...figs, ...(musl ?? [])];
    const fellBack = all.some((f) => !allModule(f.made));
    const worst = Math.max(...figs.map((f) => f.rel));
    let bad;
    if (libm && !MUSL) bad = !(worst <= libm.resetGate) || !musl.every((f) => f.same);
    else bad = !figs.every((f) => f.same);
    resetRows.push({ name: id, figs, musl, libm, bad: bad || fellBack, fellBack, moved: figs.some((f) => f.moved) });
  }
}
let resetFailed = 0;
if (resetRows.length) process.stdout.write(`\nreset() halfway through a second of noise, straight from the def\n\n`);
for (const r of resetRows) {
  if (r.bad) resetFailed++;
  const gate = r.libm && !MUSL ? e2(r.libm.resetGate) : 'same';
  const musl = r.musl ? `   with musl ${r.libm.fns.join(', ')}: ${r.musl.map(cell).join(' ')}` : '';
  process.stdout.write(
    `  ${r.name.padEnd(20)} ${r.figs.map((f) => cell(f).padStart(8)).join('')}  ${gate.padStart(8)}${r.bad ? '  FAIL' : ''}` +
      `${r.fellBack ? '  (a wasm- unit fell back to the TypeScript)' : ''}${r.moved ? '' : '   reset() moves nothing here'}${musl}\n`,
  );
}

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
  take();
  const a = render(score, sr);
  const fell = !allModule(take());
  const b = renderWorkletInProcess(score, { frames: Math.ceil(SECONDS * sr), sampleRate: sr, plugins: [plugin] });
  const c = compare(a, b);
  if (!c.same || fell) paths++;
  process.stdout.write(`  ${name.padEnd(16)} ${c.same ? 'identical' : 'DIFFERENT ' + e2(c.rel)}${fell ? '  FAIL: a wasm- unit fell back' : ''}\n`);
}

/* Above the module's rate every wasm- unit is the TypeScript's: here each must have fallen back. */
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
  take();
  const b = render(rowScore(kind, 'wasm-' + id, row), ABOVE, changer(kind, row), row.seconds);
  const m = take();
  const fell = m.module === 0 && m.ts > 0;
  const same = compare(a, b).same;
  if (!same || !fell) above++;
  process.stdout.write(
    `  ${name.padEnd(16)} ${same ? 'identical' : 'DIFFERENT ' + e2(compare(a, b).rel)}${fell ? '' : '  FAIL: the module made a unit above its rate'}\n`,
  );
}

const ok = !failed && !resetFailed && !paths && !above && !missing.length;
process.stdout.write(
  `\n${ok ? 'ok' : 'FAILED'}: ${rows.length - failed} of ${rows.length} rows inside their gates` +
    `${resetRows.length ? `, ${resetRows.length - resetFailed} of ${resetRows.length} reset() rows` : ''}` +
    `${pathChecks.length ? `, ${pathChecks.length - paths} of ${pathChecks.length} paths identical` : ''}` +
    `${aboveChecks.length ? `, ${aboveChecks.length - above} of ${aboveChecks.length} identical above the module's rate` : ''}\n`,
);
if (!REPORT && !ok) process.exit(1);
