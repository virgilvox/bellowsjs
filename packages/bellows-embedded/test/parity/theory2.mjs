/*
 * Value parity for the second half of theory and sequencing: progressions,
 * Scala files, voice leading, step patterns, musical time and the
 * transport, C++ against the TypeScript.
 *
 * This script is the single list of cases. It writes them as commands, one
 * per line, runs each through the TypeScript to get the expected row, and
 * hands the same commands to theory2.cpp, which runs each through the C++
 * headers and prints its row. So a case is written once and both sides
 * answer the identical question.
 *
 * Reals print as the bits of a double (x + 16 hex digits; the float build's
 * values are widened exactly), so a comparison is of values, not of
 * formatting. NaN prints as nan.
 *
 * The gates:
 *   double, WebAssembly  every row identical. The TypeScript side runs
 *                        inside bellows-wasm's withMusl, which puts the
 *                        module's musl libm in Math, so log2, pow, log and
 *                        exp are the same functions on both sides and any
 *                        difference left is a transcription bug.
 *   double, native       identical, except a value the TypeScript computed
 *                        through Math.log2, Math.pow, Math.log or Math.exp
 *                        (marked m here), which may differ through Apple's
 *                        libm by NATIVE_TOL times max(1, |value|): absolute
 *                        below 1, because a transport phase is a difference
 *                        of two beats and turns musl and Apple disagreeing
 *                        in the last bit of a beat into dozens of ulps of a
 *                        phase near zero.
 *   float                reals within FLOAT_REL relative (the TypeScript is
 *                        double); every integer, count and error identical.
 * Each run also prints how far the double build is from the TypeScript on
 * V8's own Math, for information.
 *
 *   node test/parity/theory2.mjs                 report, native, float and double
 *   node test/parity/theory2.mjs --check         exit non-zero on any failure
 *   node test/parity/theory2.mjs --wasm          the harness built as WebAssembly
 *   node test/parity/theory2.mjs --real double   one build only
 */

import { execFileSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm, loadProgram } from '../../tools/wasm/host.mjs';
import { withMusl } from '../../../bellows-wasm/test/musl.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));
const PKG = join(HERE, '..', '..');
const SRC = join(PKG, '..', 'bellows', 'src');

const WASM = process.argv.includes('--wasm');
const CHECK = process.argv.includes('--check');
const realArg = process.argv.indexOf('--real');
const REALS = realArg >= 0 ? [process.argv[realArg + 1]] : ['float', 'double'];

const NATIVE_TOL = 1e-12;
const FLOAT_REL = 2e-5;

const { rng } = await import(join(SRC, 'core/prng.ts'));
const { ChordWalker, FUNCTIONAL_WEIGHTS, buildProgression } = await import(join(SRC, 'theory/progressions.ts'));
const { parseScl, parseKbm, tuningFromScala } = await import(join(SRC, 'theory/scala.ts'));
const { Tuning, degreeFreq } = await import(join(SRC, 'theory/tuning.ts'));
const { invert, negativeHarmony, voiceLead } = await import(join(SRC, 'theory/voicelead.ts'));
const { CHORD_TYPES } = await import(join(SRC, 'theory/chords.ts'));
const P = await import(join(SRC, 'seq/pattern.ts'));
const { parseTime, beatsPerBar } = await import(join(SRC, 'seq/time.ts'));
const { Transport } = await import(join(SRC, 'seq/transport.ts'));

/* ------------------------------------------------------------------ */
/* Encoding.                                                            */
/* ------------------------------------------------------------------ */

const dv = new DataView(new ArrayBuffer(8));
const bits = (v) => {
  dv.setFloat64(0, v);
  return dv.getBigUint64(0).toString(16).padStart(16, '0');
};
/* A real in a command: its exact bits. */
const X = (v) => 'x' + bits(v);
/* A real in a row; kind m marks a value that went through libm. */
const R = (v, kind = 'x') => (Number.isNaN(v) ? 'nan' : kind + bits(v));
/* Text in a command. */
const H = (s) => 'h' + Buffer.from(s, 'utf8').toString('hex');
/* rng's next raw uint32, to show both sides took the same number of draws. */
const u32 = (r) => r() * 4294967296;

/* ------------------------------------------------------------------ */
/* The cases. gen() returns the commands and the TypeScript's rows; it    */
/* is run twice, with musl's libm in Math and with V8's.                 */
/* ------------------------------------------------------------------ */

function gen() {
  const cmds = [];
  const rows = [];
  const add = (cmd, row) => {
    cmds.push(cmd);
    rows.push(row);
  };
  const tryRow = (group, fn) => {
    try {
      return `${group} ${fn()}`;
    } catch (e) {
      return `${group} err ${errCode(e)}`;
    }
  };

  /* ---------------- progressions ---------------- */
  {
    const cadence = [0, 0, 0, 1, 5, 0, 1.5];
    add('progw', `progw ${FUNCTIONAL_WEIGHTS.flat().map((w) => R(w)).join(' ')} ${cadence.map((w) => R(w)).join(' ')}`);

    const prog = (label, bars, cad) => {
      const r = rng(label);
      const out = buildProgression(r, bars, { cadence: cad });
      add(`prog ${H(label)} ${bars} ${cad ? 1 : 0}`, `prog ${out.length} : ${out.join(' ')} | ${u32(r)}`);
    };
    for (const l of ['prog-test', 'prog-a', 'prog-b']) prog(l, 16, true);
    prog('prog-range', 12, true);
    for (let i = 0; i < 20; i++) prog('cadence-' + i, 8, true);
    for (let i = 0; i < 20; i++) prog('free-' + i, 8, false);
    for (const b of [0, 1, 2]) prog('tiny', b, true);
    for (let i = 0; i < 20; i++) prog('half-' + i, 2, true);
    prog('two-free', 2, false);
    for (let i = 0; i < 20; i++) prog('three-' + i, 3, true);
    for (let k = 0; k < 400; k++) prog('sweep-' + k, k % 33, k % 3 !== 0);

    /* Matrices: f functional, c the test's fixed cycle, q fractional weights
     * whose totals are not exact in binary, so the draw is scaled by a
     * rounded total on both sides. */
    const cycle = Array.from({ length: 7 }, (_, i) => Array.from({ length: 7 }, (_, j) => (j === (i + 1) % 7 ? 1 : 0)));
    const frac = Array.from({ length: 7 }, (_, i) => Array.from({ length: 7 }, (_, j) => ((i * 7 + j) % 5) * 0.1 + 0.03 * j));
    /* z: even rows all zero, so the draw is 0 * 0 and the r <= 0 test meets
     * an exact 0 (a strict test would fall through to the last degree);
     * odd rows step to the next degree. */
    const zero = Array.from({ length: 7 }, (_, i) => Array.from({ length: 7 }, (_, j) => (i % 2 === 1 && j === (i + 1) % 7 ? 1 : 0)));
    const MATS = { f: FUNCTIONAL_WEIGHTS, c: cycle, q: frac, z: zero };
    const walk = (label, start, steps, mat) => {
      const r = rng(label);
      const w = new ChordWalker(r, MATS[mat], start);
      const out = [];
      for (let i = 0; i < steps; i++) out.push(w.step());
      add(`walk ${H(label)} ${start} ${steps} ${mat}`, `walk ${out.join(' ')} | ${u32(r)}`);
    };
    walk('walk', 0, 32, 'f');
    walk('cycle', 0, 4, 'c');
    for (let s = 0; s < 7; s++) walk('walk-s' + s, s, 64, 'f');
    for (let s = 0; s < 7; s += 3) walk('frac-' + s, s, 64, 'q');
    for (let s = 0; s < 7; s++) walk('zero-' + s, s, 6, 'z');
    {
      const r = rng('reset');
      const w = new ChordWalker(r);
      const a = w.step();
      w.reset(4);
      const d = w.degree;
      const b = w.step();
      add(`walkreset ${H('reset')}`, `walkreset ${a} ${d} ${b} | ${u32(r)}`);
    }
    {
      const r = rng('stats');
      const counts = new Array(7).fill(0);
      for (let i = 0; i < 1000; i++) counts[new ChordWalker(r, FUNCTIONAL_WEIGHTS, 4).step()]++;
      add(`walkstats ${H('stats')} 1000 4`, `walkstats ${counts.join(' ')} | ${u32(r)}`);
    }
  }

  /* ---------------- voice leading ---------------- */
  {
    const types = Object.values(CHORD_TYPES);
    const inv = (notes, k) => add(`inv ${k} ${notes.length} ${notes.join(' ')}`, `inv ${invert(notes, k).join(' ')}`);
    for (const iv of types) {
      for (const root of [60, 61, 67]) {
        for (let k = -4; k <= 4; k++) inv(iv.map((x) => root + x), k);
      }
    }
    for (const k of [0, 1, -1]) inv([67, 60, 64], k);
    for (let k = -2; k <= 3; k++) inv([48, 64, 67, 76], k);
    for (let k = -2; k <= 2; k++) inv([60], k);
    for (const k of [1, 2, 3, 7, -7]) inv([60, 72], k);
    for (const k of [1, 2, 13]) inv([60, 60, 67], k);
    inv([], 1);

    for (const key of [60, 62, 55]) {
      for (let m = 36; m <= 96; m += key === 60 ? 1 : 7) {
        add(`neg ${m} ${key}`, `neg ${negativeHarmony(m, key)}`);
      }
    }

    const vl = (prev, cands, opts = {}) => {
      const o = { low: 48, high: 84, crossPenalty: 2, doublePenalty: 3, ...opts };
      const cmd = `vl ${o.low} ${o.high} ${X(o.crossPenalty)} ${X(o.doublePenalty)} ${prev.length} ${prev.join(' ')} ${cands.length} ${cands
        .map((c) => `${c.length} ${c.join(' ')}`)
        .join(' ')}`;
      add(cmd.replace(/ +/g, ' '), tryRow('vl', () => voiceLead(prev, cands, opts).join(' ')));
    };
    /* The TypeScript tests' cases. */
    vl([60, 64, 67], [[65, 69, 72]]);
    vl([60, 64, 67], [[67, 71, 74]]);
    for (const [p, c] of [
      [[60, 64, 67], [65, 69, 72]],
      [[62, 65, 69], [60, 64, 67]],
      [[59, 62, 67], [57, 60, 64]],
    ])
      vl(p, [c]);
    vl([60, 64, 67], [[67, 71, 74]], { low: 60, high: 76 });
    vl([60, 64, 67, 72], [[67, 71, 74]]);
    vl([60, 65, 69], [[66, 70, 73], [65, 69, 72]]);
    vl([60, 64, 67], [[65, 69, 72], [67, 71, 74]]);
    vl([], [[60, 64, 67]], { low: 48, high: 84 });
    vl([60], [[60]], { low: 60, high: 59 });
    vl([60, 67], [[60, 64, 67, 70]]);
    vl([55, 60, 64], [[60, 62, 66, 69, 71]], { low: 48, high: 84 });
    for (const prev of [[60], [60, 67], [55, 60, 64], [52, 59, 68]]) {
      for (const cand of [[60, 64, 67, 70], [59, 62, 65, 69], [60, 63, 67, 70], [60, 62, 66, 69, 71]]) {
        for (const low of [40, 48]) {
          for (const crossPenalty of [0, 1000]) vl(prev, [cand], { low, high: 84, crossPenalty });
        }
      }
    }
    /* Every chord type on five roots, from nine previous voicings, in five ranges. */
    const PREVS = [[], [60, 64, 67], [60, 67], [55, 60, 64], [60, 64, 67, 72], [52, 59, 68], [48, 55, 64, 70, 74], [60], [59, 62, 65, 69]];
    const RANGES = [[48, 84], [40, 84], [60, 76], [55, 79], [36, 96]];
    for (const prev of PREVS) {
      for (const iv of types) {
        for (const root of [0, 5, 7, 2, 9]) {
          for (const [low, high] of RANGES) vl(prev, [iv.map((x) => 60 + root + x)], { low, high });
        }
      }
    }
    /* Two and three candidates, where ties between chords are decided by order. */
    for (const prev of PREVS) {
      for (let a = 0; a < types.length; a += 4) {
        const b = (a + 7) % types.length;
        vl(prev, [types[a].map((x) => 62 + x), types[b].map((x) => 55 + x)]);
        vl(prev, [types[b].map((x) => 55 + x), types[a].map((x) => 62 + x), types[(a + 3) % types.length].map((x) => 57 + x)]);
      }
    }
    /* Penalties: fractional, zero, huge, infinite, NaN. */
    for (const doublePenalty of [0, 0.5, 1.5, 7, Infinity, NaN]) {
      for (const crossPenalty of [0, 0.25, 1000]) {
        vl([60, 64, 67, 72], [[67, 71, 74]], { doublePenalty, crossPenalty });
        vl([48, 55, 64, 70, 74], [[62, 65, 69], [60, 64, 67, 71]], { doublePenalty, crossPenalty });
      }
    }
    vl([60, 64, 67], [[60, 64, 67, 71]], { low: 60, high: 64 });
    vl([60, 64, 67], [[]]);
    /* A voiced progression: each voicing leads the next. */
    {
      const degs = buildProgression(rng('chain'), 24);
      const triad = (d) => [0, 2, 4].map((k) => [0, 2, 4, 5, 7, 9, 11][(d + k) % 7] + 12 * Math.floor((d + k) / 7) + 48);
      let prev = [];
      for (const d of degs) {
        vl(prev, [triad(d)]);
        prev = voiceLead(prev, [triad(d)]);
      }
    }
  }

  /* ---------------- patterns ---------------- */
  {
    const STEPS = [];
    for (let s = -12; s < 24; s++) STEPS.push(s);
    const show = (v) => (Array.isArray(v) ? v.join('/') : Number.isNaN(v) ? 'nan' : String(v));
    const pat = (cmd, build, after) => {
      let row;
      try {
        const p = build();
        row = `pat ${p.length} 1 : ${STEPS.map((s) => show(p.at(s))).join(' ')}`;
        if (after) row += ` | ${after()}`;
      } catch (e) {
        row = `pat err ${errCode(e)}`;
      }
      add(`pat ${cmd}`, row);
    };
    const base = (len) => P.fromArray(Array.from({ length: len }, (_, i) => i + 1));
    const FNS = { rev: (q) => P.rev(q), fast2: (q) => P.fast(2, q), rot1: (q) => P.rotate(q, 1), slow2: (q) => P.slow(2, q) };

    pat('arr 3 10 20 30', () => P.fromArray([10, 20, 30]));
    pat('seq', () => P.seq(1, [2, 3], 4));
    pat('gates 1 0 0 1 0 0 1 0', () => P.gates([1, 0, 0, 1, 0, 0, 1, 0]));
    const gv = [0, 2, 0.5, 0, -0, NaN, -3, 1e-300];
    pat(`gatesf ${gv.length} ${gv.map(X).join(' ')}`, () => P.gates(gv));
    pat('stack2', () => P.stack(P.fromArray([1, 2]), P.fromArray([10, 20, 30])));
    pat('stack3', () => P.stack(P.fromArray([1, 2]), P.fromArray([3, 4, 5]), P.fromArray([6, 7, 8, 9])));
    for (const n of [1, 2, 3]) {
      for (const fn of Object.keys(FNS)) {
        for (const len of [3, 5]) pat(`every ${n} ${fn} ${len}`, () => P.every(n, FNS[fn], base(len)));
      }
    }
    for (const prob of [0, 0.25, 0.5, 0.75, 1, NaN, 0.1, 0.9]) {
      for (const label of ['st-1', 'st-0', 'st-a', 'st-x']) {
        for (const len of [3, 8, 13]) {
          const r = rng(label);
          pat(`some ${X(prob)} ${H(label)} ${len}`, () => P.sometimes(prob, (v) => v + 100, base(len), r), () => u32(r));
        }
      }
    }
    for (let len = 1; len <= 7; len++) {
      for (let n = 1; n <= 5; n++) pat(`fast ${n} ${len}`, () => P.fast(n, base(len)));
      for (let n = 1; n <= 4; n++) pat(`slow ${n} ${len}`, () => P.slow(n, base(len)));
      pat(`rev ${len}`, () => P.rev(base(len)));
    }
    for (const len of [4, 5]) {
      for (let n = -5; n <= 5; n++) pat(`rot ${n} ${len}`, () => P.rotate(base(len), n));
    }
    pat('comp 1', () => P.fast(3, P.slow(3, base(4))));
    pat('comp 2', () => P.rotate(P.rev(base(4)), 1));
    pat('comp 3', () => P.rev(P.rev(base(5))));
    pat('comp 4', () => P.rotate(P.rotate(base(4), 3), -3));
    pat('comp 5', () => P.every(2, (q) => P.fast(2, q), P.slow(2, base(3))));
    {
      const r = rng('st-c');
      pat('comp 6', () => P.sometimes(0.5, (v) => v * 3, P.rev(P.fast(2, base(8))), r), () => u32(r));
    }
    pat('comp 7', () => P.every(3, (q) => P.rotate(q, 2), P.stack(base(2), base(3))));
    pat('comp 8', () => P.slow(2, P.stack(P.fast(2, base(5)), P.rev(base(3)))));
    /* Where the TypeScript throws. */
    pat('empty', () => P.fromArray([]));
    pat('every 0 rev 3', () => P.every(0, FNS.rev, base(3)));
    pat('fast 0 3', () => P.fast(0, base(3)));
    pat('slow 0 3', () => P.slow(0, base(3)));
    pat('slow -1 3', () => P.slow(-1, base(3)));
    for (const prob of [1.5, -0.1]) {
      const r = rng('st-x');
      pat(`some ${X(prob)} ${H('st-x')} 3`, () => P.sometimes(prob, (v) => v, base(3), r));
    }
  }

  /* ---------------- musical time ---------------- */
  {
    for (let num = 1; num <= 13; num++) {
      for (const den of [1, 2, 3, 4, 5, 8, 12, 16]) add(`bpb ${num} ${den}`, `bpb ${R(beatsPerBar({ num, den }))}`);
    }
    for (const [num, den] of [[0, 4], [4, 0], [-3, 4], [4, -8]]) add(`bpb ${num} ${den}`, tryRow('bpb', () => R(beatsPerBar({ num, den }))));
    for (const v of [2, 0, -1.5, NaN, Infinity, -Infinity, -0, 1e-300, 123.456, 5e-324]) add(`ptn ${X(v)}`, tryRow('ptn', () => R(parseTime(v))));

    const strings = [
      '1n', '2n', '4n', '8n', '16n', '32n', '4n.', '4nd', '8n.', '2nd', '8t', '4t', '16t',
      '2m', '1m', '0.5m', '3/8', '1/4', '5/16', '0:0:0', '2:1:2', '1:0:0', '0:3:3',
      '3', '2.5', '-1', '-0', '0.1', '000123.4500', '1.23456789012345678901234', '12345678901234567890',
      '9007199254740993', '9007199254740995', '9007199254740993.000000000000000000000001', '16777217', '16777219',
      '0.1000000000000000055511151231257827021181583404541015625', '0.1000000000000000124900090270330610871315002441406250',
      '99999999999999999999999', '0.30000000000000004', '-2.000000000000000000001', '1e3', '+1', '1.', '.5',
      '99999999999999999999n', '12345678901234567890t', '0.1m', '00.50m', '3.333m', '7.75m', '10m', '1.25m',
      ' 4n ', '\t2.5\n', '\u00a08n\u00a0', '\ufeff1m', '\u30003/8\u3000', '\u2028 1:0:0 \u2029', '\r\n4nd\r\n', '\u200b4n',
      '\u20051/3\u1680', '\u202f2.5\u205f', `0.${'0'.repeat(320)}5`, `0.${'0'.repeat(400)}1`, `1${'0'.repeat(320)}`,
      '0.000000000000000000000000000000000000000000001401298464324817070923729583289916131280261941876515771757068283889791082685860601486638188362121582031250',
      '', 'xyz', '4x', 'n4', '0n', '00n', '1/0', '1:2', '4n..', '4m.', '1:2:3:4', '4N', '-1m', '1.5n', '0x10',
      'Infinity', '1:2:', ':1:2', '1::2', '1:2.:3', '1:2:3.', '1/2/3', '1 /2', '\u0663n', '4n d', '4nd.', '0t', '1.0/2', '-1/2',
    ];
    for (let d = 0; d <= 64; d++) for (const suf of ['n', 't', 'n.', 'nd', 't.', 'td']) strings.push(d + suf);
    for (const d of [96, 128, 7, 192, 1000]) for (const suf of ['n', 't', 'n.']) strings.push(d + suf);
    for (let a = 0; a <= 9; a++) for (let b = 0; b <= 17; b++) strings.push(`${a}/${b}`);
    for (let bar = 0; bar <= 3; bar++) {
      for (const beat of ['0', '1', '2.5', '3.75', '0.1']) {
        for (const six of ['0', '1', '2', '3.5', '0.333']) strings.push(`${bar}:${beat}:${six}`);
      }
    }
    const METERS = [[4, 4], [3, 4], [6, 8], [7, 8], [5, 4], [12, 8], [2, 2], [3, 16], [5, 12], [0, 4]];
    for (const [num, den] of METERS) {
      for (const s of strings) add(`pt ${num} ${den} ${H(s)}`, tryRow('pt', () => R(parseTime(s, { num, den }))));
    }
  }

  /* ---------------- Scala ---------------- */
  {
    const JI = ['! major_ji.scl', '!', '5-limit just intonation major', ' 7', '!', '', ' 9/8', ' 5/4  just third', ' 4/3', '', ' 3/2', ' 5/3', ' 15/8', ' 2/1'].join('\n');
    const EDO22 = ['! 22edo.scl', '22 tone equal temperament', '22', ...Array.from({ length: 22 }, (_, i) => ((1200 * (i + 1)) / 22).toFixed(5))].join('\n');
    const lines = (desc, ps) => [desc, String(ps.length), ...ps].join('\n');
    const SCL = [
      JI,
      EDO22,
      'one note\n1\n2',
      '! comment first\n\n2\n100.0\n1200.0',
      'd\n2\n700.\n-3.5',
      'desc\nabc\n',
      'desc\n3\n100.0\n200.0',
      'desc\n1\nfoo',
      'desc\n1\n12.3.4',
      'desc\n1\n3/0',
      'desc\n1\n0/2',
      '!only a comment',
      '',
      '\n',
      lines('12-edo', Array.from({ length: 12 }, (_, i) => `${(i + 1) * 100}.0`)),
      'empty\n0',
      'bad\n1\n-100.0',
      'zero\n1\n0.0',
      lines('pythagorean', ['256/243', '9/8', '32/27', '81/64', '4/3', '729/512', '3/2', '128/81', '27/16', '16/9', '243/128', '2/1']),
      lines('meantone', ['76.04900', '193.15686', '310.26303', '386.31371', '503.42157', '579.47057', '696.57843', '772.62743', '889.73529', '1006.84314', '1082.89214', '1200.00000']),
      lines('werckmeister', ['90.22500', '192.18000', '294.13500', '390.22500', '498.04500', '588.27000', '696.09000', '792.18000', '888.27000', '996.09000', '1092.18000', '2/1']),
      lines('bohlen-pierce', ['27/25', '25/21', '9/7', '7/5', '75/49', '5/3', '9/5', '49/25', '15/7', '7/3', '63/25', '25/9', '3/1']),
      lines('31-edo', Array.from({ length: 31 }, (_, i) => ((1200 * (i + 1)) / 31).toPrecision(17))),
      lines('harmonics 8-16', ['9/8', '10/8', '11/8', '12/8', '13/8', '14/8', '15/8', '16/8']),
      lines('slendro', ['231.0', '474.0', '717.0', '955.0', '1200.0']),
      JI.replace(/\n/g, '\r\n'),
      '\ufeff! bom\n  ! indented comment\n\t desc with spaces \t\n\t3\t\n\u00a0100.0\u3000cents\n3/2\tfifth\n2\u2003octave',
      'counts\n1e1\n1\n2\n3\n4\n5\n6\n7\n8\n9\n10',
      'counts\n0x3\n100.0\n200.0\n1200.0',
      'counts\n+3\n100.0\n200.0\n1200.0',
      'counts\n3.0\n100.0\n200.0\n1200.0',
      'counts\n-0\n',
      'counts\n-1\n',
      'counts\nInfinity\n',
      'counts\n3abc\n',
      'counts\n3 notes\n100.0\n200.0\n1200.0',
      'counts\n0b11\n100.0\n200.0\n1200.0',
      'counts\n0o3\n100.0\n200.0\n1200.0',
      'counts\n.3e1\n100.0\n200.0\n1200.0',
      'counts\n2.5\n100.0',
      lines('forms', ['+100.0', '.5', '-.5', '5.', '701.95500086538743', '1200.000000000000000000001', '00003/0002', '3/2 fifth', '3 / 2', '1000000000000000000000/1', '0.000001', '0.0', '1200.0']),
      'p\n1\n1.2e3',
      'p\n1\n1e3',
      'p\n1\n3/2/1',
      'p\n1\n-3/2',
      'p\n1\n0',
      'p\n1\n+3/2',
      'p\n1\n.',
      'p\n1\n+.',
      'p\n1\n3/',
      'p\n1\n/2',
      'p\n1\n0x10',
      'big\n2\n1000.0\n1000000.0',
      `inf\n2\n${'9'.repeat(400)}.0\n1200.0`,
      lines('tiny-period', ['0.000000000001']),
      lines('ratios', ['17/16', '19/16', '21/16', '23/16', '25/16', '27/16', '29/16', '31/16', '2/1']),
      lines('mixed', ['111.731', '7/6', '315.641', '5/4', '498.045', '11/8', '701.955', '13/8', '968.826', '1088.269', '2/1']),
      'a\n1\n2\nextra lines\nare ignored',
    ];
    const WHITE = ['! white.kbm', '12', '0', '127', '60', '69', '440.0', '7', '0', 'x', '1', 'x', '2', '3', 'x', '4', 'x', '5', 'x', '6'].join('\n');
    const KBM = [
      WHITE,
      '3\n0\n127\n60\n69\n440.0\n3\n0\n1',
      '0\n0\n127\n60\n69\n432.0\n0',
      '12\n0\n127',
      '',
      '12',
      '12\n0',
      '12\n0\n127\n60',
      '12\n0\n127\n60\n69',
      '12\n0\n127\n60\n69\n440',
      'twelve\n0\n127\n60\n69\n440.0\n12',
      '0\n0\n127\n60\n69\n-5\n0',
      '2\n0\n127\n60\n69\n440.0\n2\n0\nfoo',
      '0\n1.5\n127\n60\n69\n440\n0',
      '0\n0\nabc\n60\n69\n440\n0',
      '0\n0\n127\n6O\n69\n440\n0',
      '0\n0\n127\n60\n6.9e1\n440\n0',
      '0\n0\n127\n60\n69\n440\nx',
      '-3\n0\n127\n60\n69\n440\n0',
      '-0\n0\n127\n60\n69\n440\n0',
      '0\n0\n127\n60\n69\n4.4e2\n0',
      '0\n0\n127\n60\n69\n0x1B8\n0',
      '0\n0\n127\n60\n69\n+440\n0',
      '0\n0\n127\n60\n69\n.440e3\n0',
      '0\n0\n127\n60\n69\nInfinity\n0',
      '0\n0\n127\n60\n69\n1e400\n0',
      '0\n0\n127\n60\n69\n0\n0',
      '0\n0\n127\n60\n69\n261.6255653005986\n0',
      '0\n0\n127\n60\n69\n1e-30\n0',
      '7\n0\n127\n60\n69\n440\n12\n0\n-1\n2\nX\n14\n-0\n7',
      '0\n0\n127\n57\n57\n220.0\n0',
      WHITE.replace('\n69\n', '\n61\n'),
      '2\n0\n127\n60\n60\n440\n0\n0\n1',
      '0\n0\n127\n60\n69\n440\n5',
      '12\n0\n127\n60\n45\n110\n7\n0\nx\n1\nx\n2\n3\nx\n4\nx\n5\nx\n6',
      '0\n0\n127\n60\n60\n261.63\n0',
      '! map\r\n12\r\n0\r\n127\r\n60\r\n69\r\n440.0\r\n12\r\n0\r\n1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7\r\n8\r\n9\r\n10\r\n11',
      '4\n0\n127\n60\n69\n440\n4\nx  hole\n1 one\n2\n3',
      '3\n0\n127\n60\n69\n440\n3\n1e1\n0x2\n1',
      '3\n0\n127\n60\n69\n440\n3\n1.5',
      '5\n0\n127\n62\n69\n440\n3\n0\n1\n2\nx\n-2',
    ];
    const sclOk = [];
    const kbmOk = [];
    const sclKinds = [];
    SCL.forEach((text, i) => {
      let row;
      try {
        const s = parseScl(text);
        sclOk[i] = s;
        const kinds = pitchKinds(text);
        sclKinds[i] = kinds.includes('m') ? 'm' : 'x';
        row = `scl ok ${Buffer.from(s.description, 'utf8').toString('hex') || '-'} ${s.size} : ${s.notes.map((c, k) => R(c, kinds[k])).join(' ')}`;
      } catch (e) {
        row = `scl err ${errCode(e)}`;
      }
      add(`scl ${H(text)}`, row);
    });
    KBM.forEach((text, i) => {
      let row;
      try {
        const k = parseKbm(text);
        kbmOk[i] = k;
        row = `kbm ok ${k.mapSize} ${k.firstNote} ${k.lastNote} ${k.middleNote} ${k.refNote} ${R(k.refFreq)} ${k.octaveDegree} : ${k.mapping.map((d) => (d === null ? 'x' : String(d + 0))).join(' ')}`;
      } catch (e) {
        row = `kbm err ${errCode(e)}`;
      }
      add(`kbm ${H(text)}`, row);
    });
    for (let si = 0; si < SCL.length; si++) {
      for (let ki = -1; ki < KBM.length; ki++) {
        const freqs = ki < 3 ? 1 : 0;
        let row;
        if (!sclOk[si] || (ki >= 0 && !kbmOk[ki])) {
          row = 'stu skip';
        } else {
          try {
            const t = tuningFromScala(sclOk[si], ki >= 0 ? kbmOk[ki] : undefined);
            const kind = sclKinds[si];
            row = `stu ok ${t.size} ${R(t.periodCents, kind)} ${R(t.refFreq, 'm')} ${t.refIndex} : ${t.degreeCents.map((c) => R(c, kind)).join(' ')}`;
            if (freqs) {
              const f = [];
              for (let m = 0; m < 128; m += 3) f.push(R(t.freqOf(m), 'f'));
              row += ` | ${f.join(' ')}`;
            }
          } catch (e) {
            row = `stu err ${errCode(e)}`;
          }
        }
        add(`stu ${si} ${ki} ${freqs}`, row);
      }
    }
  }

  /* ---------------- transport ---------------- */
  {
    let t = null;
    let kind = 'x';
    const T = (cmd, fn) => add(cmd, tryRow(cmd.split(' ')[0], fn));
    /* A time argument: a number, or { sec: b, plus: d } for secondsAt(b) + d
     * evaluated by each side on its own transport when the command runs. */
    const A = (v) => (typeof v === 'number' ? X(v) : 'S' + bits(v.sec) + 'p' + bits(v.plus || 0));
    const V = (v) => (typeof v === 'number' ? v : t.secondsAt(v.sec) + (v.plus || 0));
    const tnew = (bpm, num = 4, den = 4) => {
      kind = 'x';
      add(`tnew ${X(bpm)} ${num} ${den}`, tryRow('tnew', () => {
        t = new Transport({ bpm, meter: { num, den } });
        return 'ok';
      }));
    };
    const ok = () => 'ok';
    const tramp = (b, bpm) => {
      kind = 'm';
      T(`tramp ${X(b)} ${X(bpm)}`, () => (t.tempo.rampTo(b, bpm), 'ok'));
    };
    const tstep = (b, bpm) => T(`tstep ${X(b)} ${X(bpm)}`, () => (t.tempo.setBpm(b, bpm), 'ok'));
    const start = (s) => T(`start ${X(s)}`, () => (t.start(s), t.state));
    const stop = () => T('stop', () => (t.stop(), t.state));
    const pause = (s) => T(`pause ${A(s)}`, () => (t.pause(V(s)), t.state));
    const resume = (s) => T(`resume ${A(s)}`, () => (t.resume(V(s)), t.state));
    const setbpm = (bpm, s) => T(`setbpm ${X(bpm)}${s === undefined ? '' : ' ' + X(s)}`, () => (t.setBpm(bpm, s), ok()));
    const rampbpm = (bpm, over, s) => {
      kind = 'm';
      T(`rampbpm ${X(bpm)} ${X(over)}${s === undefined ? '' : ' ' + X(s)}`, () => (t.rampBpm(bpm, over, s), ok()));
    };
    const meter = (bar, num, den) => T(`meter ${bar} ${num} ${den}`, () => (t.setMeter(bar, { num, den }), ok()));
    const swing = (a, sub) => T(`swing ${X(a)} ${X(sub)}`, () => (t.setSwing(a, sub), ok()));
    const beat = (s) => T(`beat ${A(s)}`, () => R(t.beatAt(V(s)), kind));
    const sec = (b) => T(`sec ${X(b)}`, () => R(t.secondsAt(b), kind));
    const pos = (s) =>
      T(`pos ${X(s)}`, () => {
        const p = t.position(s);
        return `${p.bar} ${p.beat} ${R(p.phase, kind)}`;
      });
    const swung = (b) => T(`swung ${X(b)}`, () => R(t.swungBeat(b)));
    const bpmat = (b) => T(`bpmat ${X(b)}`, () => R(t.tempo.bpmAt(b)));
    const hor = (from, to, sub) =>
      T(`hor ${X(from)} ${A(to)} ${X(sub)}`, () => {
        const ticks = Array.from(t.scheduleHorizon(from, V(to), sub));
        return `${ticks.length} : ${ticks.map((k) => `${R(k.beat, kind)} ${R(k.seconds, kind)} ${k.step}`).join(' ')}`;
      });

    /* The TypeScript tests' scenarios. */
    tnew(120);
    start(10);
    beat(10);
    beat(11);
    sec(4);
    tnew(120);
    tramp(8, 60);
    tstep(12, 150);
    start(3);
    for (let b = 0; b <= 16; b += 0.5) {
      sec(b);
      beat({ sec: b });
    }
    tnew(120);
    beat(99);
    start(0);
    pause(2);
    beat(50);
    stop();
    beat(50);
    tnew(120);
    start(0);
    pause(2);
    resume(5);
    beat(5);
    beat(5.5);
    sec(6);
    tnew(120);
    tramp(8, 60);
    start(0);
    pause({ sec: 3 });
    resume({ sec: 3, plus: 10 });
    beat({ sec: 3, plus: 10 });
    beat({ sec: 6 });
    tnew(120);
    pause(1);
    start(0);
    resume(2);
    beat(1);
    tnew(120);
    start(0);
    beat(2);
    setbpm(60, 2);
    beat(2);
    beat(3);
    sec(6);
    tnew(120);
    setbpm(60);
    start(0);
    beat(2);
    tnew(120);
    start(0);
    pos(2.25);
    pos(0);
    tnew(60, 3, 4);
    start(0);
    pos(3);
    pos(4);
    tnew(60);
    meter(2, 3, 4);
    start(0);
    for (const s of [7, 8, 10, 11, 14]) pos(s);
    tnew(60);
    meter(1, 6, 8);
    meter(3, 2, 4);
    start(0);
    for (const s of [4, 10, 13]) pos(s);
    meter(-1, 4, 4);
    meter(1, 0, 4);
    tnew(120);
    swing(0.5, 0.5);
    for (const b of [0, 0.5, 1, 1.5]) swung(b);
    tnew(120);
    swung(0.5);
    swing(1, 0.5);
    swung(0.5);
    swing(-0.1, 0.5);
    swing(1.1, 0.5);
    swing(0.5, 0);
    swing(NaN, 0.5);
    tnew(120);
    hor(0, 10, 0.5);
    start(0);
    hor(0, 2, 0.5);
    tnew(137);
    tramp(16, 92);
    start(1);
    hor(1, 2.3, 0.25);
    hor(2.3, 4.1, 0.25);
    tnew(120);
    tramp(8, 60);
    start(0);
    hor(0, { sec: 8 }, 0.5);
    tnew(120);
    swing(0.6, 0.5);
    start(0);
    hor(0, 2, 0.5);
    tnew(120);
    swing(1, 0.5);
    start(0);
    hor(0, 0.3, 0.5);
    hor(0.3, 0.5, 0.5);
    tnew(120);
    start(5);
    hor(0, 6, 0.5);
    tnew(120);
    start(0);
    pause(1);
    resume(10);
    hor(10, 11, 0.5);
    tnew(96, 3, 4);
    tramp(6, 132);
    swing(0.3, 0.25);
    meter(4, 4, 4);
    start(2);
    hor(2, 8, 0.25);
    for (let s = 2; s < 8; s += 0.7) {
      beat(s);
      pos(s);
    }
    tnew(120);
    start(0);
    beat(4);
    rampbpm(180, 4, 4);
    beat(4);
    bpmat(4);
    bpmat(12);
    hor(0, 0, 0.5);
    hor(0, 1, 0);
    setbpm(0);
    setbpm(-5, 1);
    setbpm(Infinity, 1);
    rampbpm(100, 0);
    rampbpm(100, -1, 1);
    rampbpm(Infinity, 2, 1);
    rampbpm(100, Infinity, 1);
    tnew(0);
    tnew(NaN);

    /* Sweeps: six tempo curves, a meter map, live edits, swing, horizons. */
    const CURVES = [
      [],
      [['step', 4, 90], ['step', 10, 140]],
      [['ramp', 8, 180]],
      [['ramp', 8, 60], ['step', 12, 150]],
      [['ramp', 4, 140], ['ramp', 12, 70], ['ramp', 20, 200]],
      [['step', 3, 61.7], ['ramp', 9, 133.3], ['step', 15, 45]],
    ];
    CURVES.forEach((curve, ci) => {
      tnew(ci === 1 ? 97.3 : 120, 4, 4);
      for (const [k, b, bpm] of curve) (k === 'ramp' ? tramp : tstep)(b, bpm);
      meter(2, 3, 4);
      meter(5, 7, 8);
      meter(8, 6, 8);
      meter(5, 5, 4);
      meter(11, 5, 12);
      start(1.25);
      for (let s = 0; s <= 30; s += 0.173) {
        beat(s);
        pos(s);
      }
      for (let b = -2; b <= 40; b += 0.61) sec(b);
      for (let b = 0; b <= 24; b += 0.37) bpmat(b);
      for (let k = 0; k < 40; k++) hor(1.25 + k * 0.25, 1.25 + (k + 1) * 0.25, 0.25);
      setbpm(133, 4.1);
      for (let s = 4; s <= 9; s += 0.29) pos(s);
      rampbpm(77, 6, 7.3);
      for (let s = 7; s <= 14; s += 0.31) {
        beat(s);
        pos(s);
      }
      pause(9.9);
      beat(11);
      pos(11);
      hor(10, 12, 0.5);
      resume(12.2);
      for (let s = 12; s <= 20; s += 0.43) pos(s);
      for (const [amount, sub] of [[0.6, 0.5], [0.5, 1 / 3], [1, 0.25], [0.25, 1]]) {
        swing(amount, sub);
        for (let b = 0; b <= 8; b += 0.125) swung(b);
        hor(12.2, 15.7, sub);
      }
      stop();
      pos(14);
      hor(0, 5, 0.5);
    });
  }

  /*
   * bellows::Tuning on its own (theory/tuning.h): equal divisions at other references, just tables
   * (each ratio through log2), transpositions by cents, ratio and steps, fractional indices and
   * degreeFreq. Since tuning.h moved to real, every value is the TypeScript's in the double build.
   */
  {
    const FRAC = [60.37, 61.5, 33.125, 99.9];
    const MAJOR = [0, 2, 4, 5, 7, 9, 11];
    const DEGREES = [-9, -1, 0, 3, 7, 15];
    const tunRow = (t) => {
      const f = [];
      for (let m = 0; m < 128; m += 5) f.push(R(t.freqOf(m), 'f'));
      for (const x of FRAC) f.push(R(t.freqOf(x), 'f'));
      f.push(R(t.centsOf(64.25), 'f'));
      for (const d of DEGREES) f.push(R(degreeFreq(t, 60, MAJOR, d, 1), 'f'));
      return `tun ${t.size} ${R(t.periodCents, 'f')} ${R(t.refFreq, 'f')} ${t.refIndex} : ${f.join(' ')}`;
    };
    const EDOS = [[12, 440, 69], [19, 432, 60], [31, 415.3, 57], [53, 440, 69], [5, 261.63, 60], [24, 440, 69]];
    const JIS = [
      [[1, 16 / 15, 9 / 8, 6 / 5, 5 / 4, 4 / 3, 45 / 32, 3 / 2, 8 / 5, 5 / 3, 9 / 5, 15 / 8], 2, 440, 69],
      [[1, 9 / 8, 5 / 4, 4 / 3, 3 / 2, 5 / 3, 7 / 4], 2, 261.6255653005986, 60],
      [[1, 27 / 25, 25 / 21, 9 / 7, 7 / 5, 75 / 49, 5 / 3, 9 / 5, 49 / 25, 15 / 7, 7 / 3, 63 / 25, 25 / 9], 3, 220, 57],
    ];
    const MOVES = [['none'], ['cents', 13.7], ['cents', -50.25], ['ratio', 1.5], ['steps', 3]];
    const moved = (t, [kind, v]) =>
      kind === 'cents' ? t.transposeCents(v) : kind === 'ratio' ? t.transposeRatio(v) : kind === 'steps' ? t.transposeSteps(v) : t;
    const moveCmd = ([kind, v]) => (kind === 'none' ? 'none' : kind === 'steps' ? `steps ${v}` : `${kind} ${X(v)}`);
    for (const mv of MOVES) {
      for (const [n, ref, idx] of EDOS) add(`tun edo ${n} ${X(ref)} ${idx} ${moveCmd(mv)}`, tunRow(moved(Tuning.edo(n, ref, idx), mv)));
      for (const [ratios, period, base, idx] of JIS) {
        add(`tun ji ${ratios.length} ${ratios.map(X).join(' ')} ${X(period)} ${X(base)} ${idx} ${moveCmd(mv)}`, tunRow(moved(Tuning.ji(ratios, base, idx, period), mv)));
      }
    }
  }

  return { cmds, rows };
}

/* Kind of each listed pitch of an .scl file: x for cents, m for a ratio
 * (it goes through log2). The reader is parseScl's, cut down. */
function pitchKinds(text) {
  const lines = text.split(/\r?\n/).filter((l) => !l.trimStart().startsWith('!'));
  const rest = lines.slice(1).filter((l) => l.trim() !== '');
  return rest.slice(1).map((l) => (l.trim().split(/\s+/)[0].includes('.') ? 'x' : 'm'));
}

/* The TypeScript's throws, by message, as the C++ error names them. */
function errCode(e) {
  const m = String(e && e.message);
  const table = [
    [/expected description/, 'scl-eof-desc'],
    [/expected note count/, 'scl-eof-count'],
    [/invalid note count/, 'scl-count'],
    [/expected \d+ pitches/, 'scl-short'],
    [/invalid cents/, 'scl-cents'],
    [/cannot parse pitch/, 'scl-pitch'],
    [/invalid ratio/, 'scl-ratio'],
    [/kbm: unexpected end of file, expected map size/, 'kbm-eof-0'],
    [/kbm: unexpected end of file, expected first midi note/, 'kbm-eof-1'],
    [/kbm: unexpected end of file, expected last midi note/, 'kbm-eof-2'],
    [/kbm: unexpected end of file, expected middle note/, 'kbm-eof-3'],
    [/kbm: unexpected end of file, expected reference note/, 'kbm-eof-4'],
    [/kbm: unexpected end of file, expected reference frequency/, 'kbm-eof-5'],
    [/kbm: unexpected end of file, expected octave degree/, 'kbm-eof-6'],
    [/kbm: invalid map size/, 'kbm-bad-0'],
    [/kbm: invalid first midi note/, 'kbm-bad-1'],
    [/kbm: invalid last midi note/, 'kbm-bad-2'],
    [/kbm: invalid middle note/, 'kbm-bad-3'],
    [/kbm: invalid reference note/, 'kbm-bad-4'],
    [/kbm: invalid octave degree/, 'kbm-bad-6'],
    [/must not be negative/, 'kbm-negative'],
    [/invalid reference frequency/, 'kbm-freq'],
    [/invalid mapping entry/, 'kbm-entry'],
    [/scale has no notes/, 'no-notes'],
    [/period must be positive/, 'bad-period'],
    [/spans no cents/, 'octave-no-cents'],
    [/is not mapped/, 'ref-unmapped'],
    [/period must span/, 'tuning-period'],
    [/reference frequency must be positive/, 'tuning-ref'],
    [/degree cents must be finite/, 'tuning-cents'],
    [/non-finite time value/, 'non-finite'],
    [/invalid note division/, 'zero-division'],
    [/invalid meter/, 'meter'],
    [/zero denominator/, 'zero-den'],
    [/unparseable time value/, 'unparseable'],
    [/no voicing fits/, 'no-voicing'],
    [/values is empty/, 'empty'],
    [/n must be a positive integer/, 'n'],
    [/prob must be in/, 'prob'],
  ];
  for (const [re, code] of table) if (re.test(m)) return code;
  return 'other';
}

/* ------------------------------------------------------------------ */
/* Build, run, compare.                                                 */
/* ------------------------------------------------------------------ */


function runCpp(real, input) {
  mkdirSync(join(HERE, 'build'), { recursive: true });
  const name = `theory2-${real}`;
  if (WASM) {
    const run = loadProgram(buildWasm([join(HERE, 'theory2.cpp')], join(HERE, 'build', name + '.wasm'), { defines: [`BELLOWS_REAL=${real}`] }));
    return run([input]).toString();
  }
  const bin = join(HERE, 'build', name);
  /* -ffp-contract=off: Apple's clang fuses a * b + c by default on arm64, a
   * rounding the TypeScript never makes (WebAssembly has no fused form). */
  execFileSync('c++', ['-std=c++17', '-O2', '-ffp-contract=off', `-DBELLOWS_REAL=${real}`, '-I', join(PKG, 'src'), join(HERE, 'theory2.cpp'), '-o', bin], {
    stdio: ['ignore', 'inherit', 'inherit'],
  });
  const inFile = join(HERE, 'build', 'theory2.in');
  writeFileSync(inFile, input);
  return execFileSync(bin, [inFile], { maxBuffer: 1 << 28 }).toString();
}

const hexToDouble = (h) => {
  dv.setBigUint64(0, BigInt('0x' + h));
  return dv.getFloat64(0);
};
/* Units in the last place between two doubles of the same sign. */
const ulps = (ha, hb) => {
  const a = BigInt('0x' + ha);
  const b = BigInt('0x' + hb);
  const sa = a >> 63n;
  const sb = b >> 63n;
  if (sa !== sb) return Infinity;
  const d = a > b ? a - b : b - a;
  return Number(d);
};

/* Compare one C++ row with one TypeScript row. Returns null when they agree
 * under the gate, else a reason; stats collects the libm tolerance used. */
function compareRow(cpp, js, real, stats) {
  if (cpp === js) return null;
  const a = cpp.split(' ');
  const b = js.split(' ');
  if (a.length !== b.length) return 'shape';
  let reason = null;
  for (let i = 0; i < a.length; i++) {
    const x = a[i];
    const y = b[i];
    if (x === y) continue;
    const realTok = /^[xmf][0-9a-f]{16}$/;
    if (!(realTok.test(x) && realTok.test(y))) {
      reason = reason || 'token';
      continue;
    }
    if (x.slice(1) === y.slice(1)) continue;
    /* f: a frequency through bellows::Tuning. Since tuning.h moved to real (2026-12-10) the
     * double build computes it as the TypeScript does (log2, pow), so it is held to what an m
     * value is held to: identical in WebAssembly, within the platform libm natively. */
    if (real === 'float') {
      const u = hexToDouble(x.slice(1));
      const v = hexToDouble(y.slice(1));
      const rel = Math.abs(u - v) / Math.max(Math.abs(v), 1e-30);
      if (y[0] === 'f') stats.tuningRel = Math.max(stats.tuningRel, rel);
      else stats.floatRel = Math.max(stats.floatRel, rel);
      if (!(rel <= FLOAT_REL) && !(Math.abs(u - v) <= 1e-9)) reason = reason || 'float';
      continue;
    }
    const d = ulps(x.slice(1), y.slice(1));
    if (!WASM && (y[0] === 'm' || y[0] === 'f')) {
      const u = hexToDouble(x.slice(1));
      const v = hexToDouble(y.slice(1));
      const err = Math.abs(u - v) / Math.max(1, Math.abs(v));
      if (err <= NATIVE_TOL) {
        stats.libmTokens++;
        stats.maxUlp = Math.max(stats.maxUlp, d);
        stats.libmErr = Math.max(stats.libmErr, err);
        continue;
      }
    }
    reason = reason || `${d} ulp`;
  }
  return reason;
}

const ref = await withMusl(() => gen());
const v8 = gen();
const input = ref.cmds.join('\n') + '\n';

let failed = false;
console.log(`value parity, theory and sequencing part 2: C++${WASM ? ' (WebAssembly)' : ''} against the TypeScript`);
for (const real of REALS) {
  const cpp = runCpp(real, input).split('\n');
  if (cpp[cpp.length - 1] === '') cpp.pop();
  const stats = { floatRel: 0, tuningRel: 0, maxUlp: 0, libmTokens: 0, libmErr: 0 };
  const groups = {};
  const bad = [];
  let v8Diff = 0;
  const v8Groups = {};
  for (let i = 0; i < ref.rows.length; i++) {
    const js = ref.rows[i];
    const c = cpp[i] ?? '<missing>';
    const g = js.split(' ')[0];
    groups[g] ||= { rows: 0, bad: 0, exact: 0 };
    groups[g].rows++;
    /* Exact means every value bit-identical, the frequency tail through bellows::Tuning included. */
    const norm = (r) => r.replace(/ [mf]([0-9a-f]{16})/g, ' x$1');
    if (norm(c) === norm(js)) groups[g].exact++;
    const why = compareRow(c, js, real, stats);
    if (why) {
      groups[g].bad++;
      bad.push({ i, why, cmd: ref.cmds[i], cpp: c, js });
    }
    if (real === 'double' && norm(c) !== norm(v8.rows[i])) {
      v8Diff++;
      v8Groups[g] = (v8Groups[g] || 0) + 1;
    }
  }
  if (cpp.length !== ref.rows.length) bad.push({ i: -1, why: `C++ printed ${cpp.length} rows, expected ${ref.rows.length}` });
  const gate =
    real === 'float'
      ? `reals within ${FLOAT_REL} relative, all else identical`
      : WASM
        ? 'every row identical (TypeScript on musl libm)'
        : `identical; libm-marked values within ${NATIVE_TOL} of max(1, |v|)`;
  console.log(`\n${real} build, gate: ${gate}`);
  console.log(`${'group'.padEnd(10)}${'rows'.padStart(7)}${'exact'.padStart(7)}${'bad'.padStart(6)}  result`);
  for (const [g, s] of Object.entries(groups)) {
    console.log(`${g.padEnd(10)}${String(s.rows).padStart(7)}${String(s.exact).padStart(7)}${String(s.bad).padStart(6)}  ${s.bad ? 'FAIL' : 'pass'}`);
  }
  const total = ref.rows.length;
  const exact = Object.values(groups).reduce((n, s) => n + s.exact, 0);
  console.log(`${total} rows, ${exact} bit-identical, ${bad.length} failing`);
  if (real === 'float') console.log(`largest relative difference of a real: ${stats.floatRel.toExponential(2)}`);
  if (real === 'float') console.log(`frequencies through bellows::Tuning: largest relative difference ${stats.tuningRel.toExponential(2)} (gate ${FLOAT_REL})`);
  if (real === 'double' && !WASM) {
    console.log(`libm-marked values not bit-identical: ${stats.libmTokens}, largest ${stats.maxUlp} ulp, ${stats.libmErr.toExponential(2)} of max(1, |v|)`);
  }
  if (real === 'double') {
    const by = Object.entries(v8Groups).map(([k, n]) => `${k} ${n}`).join(', ');
    console.log(`for information, against the TypeScript on V8's own Math: ${v8Diff} of ${total} rows differ${by ? ` (${by})` : ''}`);
  }
  for (const m of bad.filter((b) => process.argv.includes('--group') ? b.js && b.js.startsWith(process.argv[process.argv.indexOf('--group') + 1]) : true).slice(0, 8)) {
    console.log(`  row ${m.i} (${m.why})\n    cmd: ${(m.cmd || '').slice(0, 160)}\n    C++: ${(m.cpp || '').slice(0, 300)}\n    JS : ${(m.js || '').slice(0, 300)}`);
  }
  if (bad.length) failed = true;
}
if (CHECK && failed) process.exit(1);
