/*
 * Value parity for the modules that make no sound.
 *
 * The audio harness in parity.mjs cannot see these. A wrong scale table, a
 * wrong chord stack, an off-by-one euclidean pattern or a mis-parsed MIDI
 * byte produces a note that is confident, plausible and wrong, and every
 * buffer-listening test passes anyway. So this compares values, and it
 * compares them EXACTLY: integers have no rounding excuse.
 *
 * The tempo map is the one thing here that is real-valued. It prints every
 * real as the bits of a double. Built as WebAssembly the dumper links
 * musl's log and exp, and the TypeScript runs on the same functions
 * (bellows-wasm/test/musl.mjs), so there it is compared exactly too. Built
 * natively it links the platform's libm, whose last bit of log and exp
 * (beatToSeconds, secondsToBeat) can differ from V8's Math.log and
 * Math.exp; those values are held to TEMPO_NATIVE_ULP units in the last
 * place, and every other value in the row exactly.
 *
 * KNOWN lists rows where the C++ is measured to differ from the
 * TypeScript. They are printed with both lines and do not fail the check;
 * a known row that comes to agree is reported so the entry can go.
 *
 *   node test/parity/tables.mjs            report
 *   node test/parity/tables.mjs --check    exit non-zero on any mismatch
 *   node test/parity/tables.mjs --wasm     the dumper built as WebAssembly instead
 */

import { execFileSync } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm, loadProgram } from '../../tools/wasm/host.mjs';
import { withMusl } from '../../../bellows-wasm/test/musl.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));
const PKG = join(HERE, '..', '..');
const SRC = join(PKG, '..', 'bellows', 'src');

/* Enum order in the C++ headers, which is what the dumper indexes by. */
const SCALE_NAMES = JSON.parse(execFileSync('node', ['-e', `
  const fs=require('fs');
  const s=fs.readFileSync(${JSON.stringify(join(PKG, 'src/bellows/theory/scales.h'))},'utf8');
  const b=s.match(/kScaleNames\\[kScaleCount\\] = \\{([\\s\\S]*?)\\};/)[1];
  process.stdout.write(JSON.stringify([...b.matchAll(/"([^"]*)"/g)].map(m=>m[1])));
`]).toString());

const CHORD_NAMES = JSON.parse(execFileSync('node', ['-e', `
  const fs=require('fs');
  const s=fs.readFileSync(${JSON.stringify(join(PKG, 'src/bellows/theory/chords.h'))},'utf8');
  const b=s.match(/kChordNames\\[kChordCount\\] = \\{([\\s\\S]*?)\\};/)[1];
  process.stdout.write(JSON.stringify([...b.matchAll(/"([^"]*)"/g)].map(m=>m[1])));
`]).toString());

const { euclid, rotate } = await import(join(SRC, 'seq/euclid.ts'));
const { SCALES, Scale } = await import(join(SRC, 'theory/scales.ts'));
const { CHORD_TYPES } = await import(join(SRC, 'theory/chords.ts'));
const { parseNote, noteName } = await import(join(SRC, 'theory/notes.ts'));
const { ElementaryCA } = await import(join(SRC, 'seq/automata.ts'));
const { lsystem, mapToDegrees } = await import(join(SRC, 'seq/lsystem.ts'));
const { Arpeggiator } = await import(join(SRC, 'seq/arp.ts'));
const { Markov } = await import(join(SRC, 'seq/markov.ts'));
const { TempoMap } = await import(join(SRC, 'seq/tempomap.ts'));
const { parseMidiMessage } = await import(join(SRC, 'io/webmidi.ts'));

const WASM = process.argv.includes('--wasm');
const out = [];

/* Euclid. */
for (let steps = 1; steps <= 16; steps++) {
  for (let pulses = 0; pulses <= steps; pulses++) {
    out.push(`euclid ${pulses} ${steps} ${euclid(pulses, steps).join('')}`);
  }
}
for (let rot = -3; rot <= 3; rot++) {
  out.push(`euclidrot ${rot} ${euclid(3, 8, rot).join('')}`);
}

/* Scales, indexed in C++ enum order. */
SCALE_NAMES.forEach((name, i) => {
  const iv = SCALES[name];
  out.push(`scale ${i} ${name} ${iv ? iv.join(' ') + ' ' : 'MISSING'}`);
});

/* Chords, indexed in C++ enum order. */
CHORD_NAMES.forEach((name, i) => {
  const iv = CHORD_TYPES[name];
  out.push(`chord ${i} ${iv ? iv.join(' ') + ' ' : 'MISSING'}`);
});

/* Note parsing. The C++ returns a sentinel where the JS throws, since
 * there are no exceptions on an MCU, so a throw maps to that sentinel. */
const kNoteInvalid = -2147483648;
for (const n of ['C4', 'C#4', 'Db-1', 'g3', 'A0', 'B8', 'Fx', 'H4']) {
  let v;
  try {
    v = parseNote(n);
  } catch {
    v = kNoteInvalid;
  }
  out.push(`parsenote ${n} ${v}`);
}
for (let m = 0; m <= 127; m += 7) out.push(`notename ${m} ${noteName(m)}`);

/* Elementary CA. */
for (const rule of [30, 90, 110, 150]) {
  const ca = new ElementaryCA(rule, 32);
  for (let g = 0; g < 8; g++) {
    out.push(`ca ${rule} ${g} ${Array.from(ca.row).join('')}`);
    ca.step();
  }
}

/* Arp. Random is excluded on both sides: it draws from an rng. */
for (const mode of ['up', 'down', 'updown', 'downup', 'order']) {
  const a = new Arpeggiator({ mode, octaves: 2 });
  a.setNotes([60, 64, 67]);
  const seq = [];
  for (let i = 0; i < 12; i++) seq.push(a.next());
  out.push(`arp ${mode} ${seq.join(' ')} `);
}

/*
 * L-systems. Every other ported seq/ module was compared here from the
 * start and this one was not, so the rewrite was carried, built into
 * s9m_seq and quoted in the size tables without ever being diffed
 * against its source of truth. A rewrite that diverges plays a
 * confident, plausible, wrong sequence and no audio test can hear it.
 *
 * Only the deterministic form is compared, for the reason the arp rows
 * give above: the stochastic rule draws from an rng, and there the two
 * sides genuinely differ. Rng::Next() rounds the uint32 to float before
 * scaling and the JS keeps it in double, so a weighted draw that lands
 * near a boundary can pick different branches. That is the same rounding
 * the fxin rows in parity.mjs exist to pin, and it is a property of the
 * generator rather than of the L-system.
 *
 * kMaxLen on the C++ side is 512 so nothing here truncates. Truncation
 * is a C++-only behaviour with no JS counterpart, so it is not a parity
 * question and is not asked.
 */
const LSYS_CASES = [
  { name: 'algae', axiom: 'A', rules: { A: 'AB', B: 'A' }, gens: 8 },
  { name: 'cross', axiom: 'AB', rules: { A: 'BA', B: 'AAB' }, gens: 5 },
  { name: 'through', axiom: 'A[B]C+A', rules: { A: 'AB' }, gens: 4 },
  { name: 'erase', axiom: 'ABABA', rules: { A: 'AB', B: '' }, gens: 4 },
  { name: 'koch', axiom: 'F', rules: { F: 'F+F-F-F+F' }, gens: 3 },
];
for (const c of LSYS_CASES) {
  for (let g = 0; g <= c.gens; g++) {
    const r = lsystem(c.axiom, c.rules, g);
    out.push(`lsys ${c.name} ${g} 1 ${r.length} ${r}`);
  }
}
{
  const r = lsystem('A', { A: 'AB[C]', B: 'A-C' }, 4);
  /* -128 is kRestDegree in the C++, standing in for the JS null. */
  const degs = mapToDegrees(r, { A: 0, B: 2, C: null }).map((d) => (d === null ? -128 : d));
  out.push(`lsysdeg ${degs.length} ${degs.join(' ')} `);
}

/*
 * Markov chains.
 *
 * This is the one module here that is a REWRITE and not a transcription:
 * the JS keys a context by JSON.stringify into a Map per order and grows
 * for as long as you train, and the C++ packs the context into a uint32
 * and holds a fixed number of them. So there is more to get wrong here
 * than anywhere else in this file, and the sentence at the top applies
 * hardest: a wrong transition table plays a confident, plausible, wrong
 * melody and no audio test can hear it.
 *
 * Three things are compared, not one.
 *
 * The whole TABLE, per order, in the order contexts were first recorded,
 * which is the order both a JS Map and the C++ array iterate. Reading the
 * private `tables` field is deliberate: the table is what has to be right,
 * and the notes coming out of the chain only sample it.
 *
 * The ORDERING INSIDE each distribution, which the row carries because
 * symbols print in first-seen order. rng.weighted subtracts along the
 * array, so the same weights in a different order pick a different symbol
 * from the same draw, and nothing else would notice.
 *
 * And the WALK, step by step, so the backoff from order k down to 0 is
 * compared rather than assumed.
 *
 * The draw is compared here, where the arp's random mode above and the
 * L-system's stochastic rules are excluded because they draw from an rng.
 * What makes it possible is that Markov::NextWith on the C++ side takes
 * the uniform instead of drawing it, so both sides walk the same r. Every
 * r is a multiple of 1/16 and every weight is a small integer, so r *
 * total and the subtraction chain are exact in float and in double alike:
 * that is what keeps the generator's float rounding, which the fxin rows
 * in parity.mjs exist to pin, out of a comparison that is not about it.
 *
 * The six line weighted walk below is written out rather than taken from
 * rng.weighted, because a fixed r cannot be pushed into a NamedRng
 * closure. It is the reference, so what it gates is the C++ walk against
 * the JS one; prng.ts's own copy is not under test here and never was.
 *
 * Truncation is C++ only, like the L-system's, so it is not asked.
 */
{
  /* (2i + 1) / 16, matching the kDraws array in tables.cpp. No odd
   * numerator can land on a cumulative boundary of the cases below, whose
   * totals are 2, 3, 4, 5 and 10. */
  const DRAWS = [0.0625, 0.1875, 0.3125, 0.4375, 0.5625, 0.6875, 0.8125, 0.9375];
  /* Draws that land EXACTLY on a boundary of the `edge` chain, whose every
   * distribution sums to 16. Without them nothing here can tell `r <= 0`
   * from `r < 0`, and the two sides have to agree on the tie. */
  const EDGE_DRAWS = [0.25, 0.5, 0.75, 0.125, 0.375, 0.625, 0.875, 0.5];
  const fixed = (r) => ({
    weighted(weights) {
      let total = 0;
      for (let i = 0; i < weights.length; i++) total += weights[i];
      let x = r * total;
      for (let i = 0; i < weights.length; i++) {
        x -= weights[i];
        if (x <= 0) return i;
      }
      return weights.length - 1;
    },
  });

  const dump = (name, m) => {
    /* `tables` is private to TypeScript and an ordinary property at
     * runtime, which is the only way to see the table at all. */
    const tables = m.tables;
    let contexts = 0;
    for (let k = 0; k <= m.order; k++) contexts += tables[k].size;
    out.push(`mkvinfo ${name} ${m.order} ${contexts}`);
    for (let k = 0; k <= m.order; k++) {
      for (const [ck, bucket] of tables[k]) {
        const ctx = k === 0 ? '-' : JSON.parse(ck).join('');
        let line = `mkvtab ${name} ${k} ${ctx} ${bucket.values.length}`;
        for (let j = 0; j < bucket.values.length; j++) {
          line += ` ${bucket.values[j]} ${bucket.weights[j].toFixed(6)}`;
        }
        out.push(line);
      }
    }
  };

  const walk = (name, m, seed, draws = DRAWS) => {
    m.seed(seed);
    for (let i = 0; i < draws.length; i++) {
      let ok = 1;
      let v = -1;
      try {
        v = m.next(fixed(draws[i]));
      } catch {
        /* The C++ returns false where this throws, since an MCU has no
         * exceptions to throw. */
        ok = 0;
      }
      out.push(`mkvwalk ${name} ${i} ${draws[i].toFixed(4)} ${ok} ${v}`);
    }
  };

  const TUNE = [0, 1, 0, 2, 1, 0, 1, 2, 2, 0];
  for (const order of [1, 2]) {
    const m = new Markov(order);
    m.train(TUNE);
    dump(`o${order}`, m);
    walk(`o${order}`, m, [0, 1]);
  }
  {
    const m = new Markov(2);
    m.addTransition([0], 1, 1);
    m.addTransition([0], 1, 1);
    m.addTransition([0], 2, 3);
    m.addTransition([0, 1], 2, 1);
    m.addTransition([0, 1], 3, 2);
    m.addTransition([], 0, 1);
    m.addTransition([], 3, 4);
    dump('add', m);
    walk('add', m, [0, 1]);
  }
  {
    const m = new Markov(2);
    m.train([3, 0, 1]);
    dump('bko', m);
    walk('bko', m, [2, 0]);
  }
  {
    dump('empty', new Markov(2));
    walk('empty', new Markov(2), [0, 1]);
  }
  {
    /* Every distribution sums to 16, so a draw that is a multiple of 1/16
     * can leave the running total at exactly zero. Walked from the empty
     * context, the first three draws each land on a boundary. */
    const m = new Markov(1);
    m.addTransition([], 0, 4);
    m.addTransition([], 1, 12);
    m.addTransition([0], 1, 8);
    m.addTransition([0], 2, 8);
    m.addTransition([1], 0, 12);
    m.addTransition([1], 3, 4);
    m.addTransition([2], 2, 16);
    m.addTransition([3], 3, 16);
    dump('edge', m);
    walk('edge', m, [], EDGE_DRAWS);
  }
}

/* Scale methods: every scale from MIDI 60, then roots by number and by name
 * over six scales. A root the TypeScript throws on is one InitFromName
 * refuses, so a throw prints as invalid. */
{
  const scaleRows = (label, type, sc) => {
    out.push(`scaleinfo ${label} ${type} pc=${sc.rootPc} len=${sc.length}`);
    const deg = [];
    for (let d = -10; d <= 20; d++) deg.push(sc.degreeToMidi(d));
    out.push(`scaledeg ${label} ${type} ${deg.join(' ')}`);
    const oct = [];
    for (const o of [-1, 0, 3, 9]) for (const d of [-8, -1, 0, 1, 7, 13]) oct.push(sc.degreeToMidi(d, o));
    out.push(`scaleoct ${label} ${type} ${oct.join(' ')}`);
    let bits = '';
    for (let m = -24; m < 144; m++) bits += sc.contains(m) ? 1 : 0;
    out.push(`scalein ${label} ${type} ${bits}`);
    const q = [];
    for (let m = -14; m <= 14; m++) q.push(sc.quantize(m));
    for (let m = 50; m <= 75; m++) q.push(sc.quantize(m));
    out.push(`scaleq ${label} ${type} ${q.join(' ')}`);
    const spans = [[2], [1, 2], [0], [3, -1], [-1]];
    out.push(`scaledegs ${label} ${type}` + spans.map((sp) => ' |' + sc.degrees(...sp).map((v) => ' ' + v).join('')).join(''));
  };
  const index = (name) => (Object.hasOwn(SCALES, name) ? SCALE_NAMES.indexOf(name) : -1);
  out.push(`scalecount ${Object.keys(SCALES).length}`);
  SCALE_NAMES.forEach((name, t) => scaleRows('i:60', t, new Scale(60, name)));
  for (const name of ['major', 'Major', 'minor pentatonic', 'harmonic  minor', '', 'nope', 'chromatic']) {
    out.push(`scalename '${name}' -> ${index(name)}`);
  }
  const ROOTS = ['F#', 'Bb', 'C4', 'Db-1', 'g#7', 'b', 'Cb', 'B#3', 'E##', 'Fbb2', 'c-0', 'H', '', 'C#x', '4C'];
  for (const name of ['major', 'minor pentatonic', 'whole tone', 'chromatic', 'octatonic half-whole', 'blues']) {
    const t = index(name);
    if (t < 0) {
      out.push(`scalename '${name}' -> -1`);
      continue;
    }
    for (const root of [0, 7, 11, 12, 61, 127, -1, -13]) scaleRows(`i:${root}`, t, new Scale(root, name));
    for (const root of ROOTS) {
      let sc;
      try {
        sc = new Scale(root, name);
      } catch {
        out.push(`scaleinfo n:${root} ${t} invalid`);
        continue;
      }
      scaleRows(`n:${root}`, t, sc);
    }
  }
}

/*
 * Tempo maps, the closed form integral, through steps and ramps up and
 * down, a ramp flat enough to take the k = 0 branch and one just past it,
 * edits that overwrite points, and points before beat 0. The last seven
 * cases each try one edit the TypeScript refuses (it throws; the C++
 * returns false). Every real prints as the bits of a double, so the rows
 * are made twice: on V8's Math for the native dumper and on musl's for
 * the WebAssembly one.
 */
const dv = new DataView(new ArrayBuffer(8));
const real = (name, v) => {
  if (Number.isNaN(v)) return ` ${name}=nan`;
  dv.setFloat64(0, v);
  return ` ${name}=x${dv.getBigUint64(0).toString(16).padStart(16, '0')}`;
};
function tempoRows() {
  const rows = [];
  const BAD = [['s', 4, 0], ['s', 4, -10], ['r', 4, NaN], ['s', NaN, 100], ['s', Infinity, 100], ['s', 4, Infinity], ['r', -Infinity, 90]];
  const CASES = [
    ['ramp', 120, [['r', 8, 180]]],
    ['down', 140, [['r', 4, 70], ['s', 6, 90], ['r', 10, 90], ['r', 14, 90.000000008]]],
    ['steps', 100, [['s', 2, 150], ['s', 3.5, 60], ['r', 7, 200], ['r', 9, 50], ['s', 12, 133.3]]],
    ['edit', 120, [['r', 8, 60], ['s', 4, 90], ['r', 8, 240], ['s', 0, 100]]],
    ['before', 120, [['s', -4, 80], ['r', -1, 160], ['r', 6, 100]]],
    ...BAD.map((op, i) => [`bad${i}`, 120, [op]]),
  ];
  for (const [name, bpm, ops] of CASES) {
    const tm = new TempoMap(bpm);
    for (const [kind, beat, to] of ops) {
      let ok = 'ok';
      try {
        if (kind === 's') tm.setBpm(beat, to);
        else tm.rampTo(beat, to);
      } catch {
        ok = 'refused';
      }
      rows.push(`temposet ${name} ${kind}${real('beat', beat)}${real('bpm', to)} -> ${ok}`);
    }
    const full = !name.startsWith('bad');
    for (let q = -12; q <= 64; q += full ? 1 : 19) {
      rows.push(`tempo ${name} ${q}${real('s', tm.beatToSeconds(q * 0.25))}${real('bpm', tm.bpmAt(q * 0.25))}`);
    }
    for (let q = -8; q <= 80; q += full ? 1 : 22) rows.push(`tempoinv ${name} ${q}${real('beat', tm.secondsToBeat(q * 0.125))}`);
  }
  return rows;
}
const tempoAt = out.length;
const tempoV8 = tempoRows();
/* musl's rows only for the WebAssembly dumper: musl.mjs builds with the wasm toolchain, which a native run need not have */
const tempoMusl = WASM ? await withMusl(tempoRows, ['log', 'exp']) : null;
out.push(...tempoV8);

/*
 * MIDI parsing: every status byte, with four data patterns (high bits set
 * in one), at lengths 1 to 4; the empty input; then sequences a stream
 * carries: real-time bytes inside a message, running status (data with no
 * status byte), system exclusive and system common messages, and packets
 * holding more than one message. Neither side keeps running status or
 * filters real-time bytes: each takes one complete message, as Web MIDI
 * delivers them. A row prints every field the JS object carries, in its
 * order, and the C++ prints the fields midi_parse.h maps to them; a
 * refused parse on the C++ side must also leave *out as it was.
 */
{
  const hex2 = (b) => b.toString(16).padStart(2, '0');
  const midiRow = (bytes) => {
    const r = parseMidiMessage(bytes);
    let line = `midi ${bytes.length ? bytes.map(hex2).join(' ') : '-'} ->`;
    if (!r) return out.push(line + ' none');
    const { type, channel, ...rest } = r;
    line += ` ${type} ch=${channel}`;
    for (const [k, v] of Object.entries(rest)) line += ` ${k}=${k === 'bend' ? v.toFixed(13) : v}`;
    out.push(line);
  };
  const DATA = [[60, 100, 5], [188, 255, 18], [0, 0, 0], [127, 127, 127]];
  midiRow([]);
  for (let status = 0; status < 256; status++) {
    for (const d of DATA) for (let len = 1; len <= 4; len++) midiRow([status, ...d].slice(0, len));
  }
  for (const seq of [
    [0x90, 0xf8, 60, 100],
    [0x90, 60, 0xf8, 100],
    [0xb0, 0xfe, 7, 100],
    [0xe0, 0xfa, 0x40],
    [0xf8, 0x90, 60, 100],
    [60, 100],
    [0x40],
    [0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7],
    [0xf0, 0x43, 0x12, 0x90, 0x3c, 0x64, 0xf7],
    [0xf7, 0x90, 60],
    [0xf1, 0x23],
    [0xf2, 0x10, 0x20],
    [0xf3, 0x05],
    [0xf6],
    [0xc5, 3, 4, 5, 6, 7],
    [0x9f, 60, 100, 0x8f, 60, 0],
  ]) {
    midiRow(seq);
  }
}

/* Build the dumper here rather than expecting it to exist. test/parity/build
 * is gitignored, so a fresh clone has nothing in it, and this script used to
 * die with ENOENT on the very command HANDOFF.md documents as a harness.
 * parity.mjs already compiles its own probe this way. */
function buildDumper() {
  const bin = join(HERE, 'build', 'tables');
  mkdirSync(join(HERE, 'build'), { recursive: true });
  /* --wasm: the same dumper compiled to WebAssembly (tools/wasm), compared the same way. */
  if (WASM) {
    const run = loadProgram(buildWasm([join(HERE, 'tables.cpp')], bin + '.wasm'));
    return () => run();
  }
  execFileSync(
    'c++',
    ['-std=c++17', '-O2', '-I', join(PKG, 'src'), join(HERE, 'tables.cpp'), '-o', bin],
    { stdio: ['ignore', 'inherit', 'inherit'] },
  );
  return () => execFileSync(bin);
}

/* Compare. */
const cpp = buildDumper()().toString().trimEnd().split('\n');
/* The WebAssembly dumper's tempo rows against the TypeScript on musl. */
const js = WASM ? [...out.slice(0, tempoAt), ...tempoMusl, ...out.slice(tempoAt + tempoV8.length)] : out;

/* Natively, beatToSeconds and secondsToBeat against the platform's log and exp, in units in the last
 * place. Measured on 2026-12-10 with macOS's libm on arm64: 11 of 1320 values differ, by at most 16
 * ulp (the values near 0 carry the most). The bound leaves room for another platform's libm; the
 * report this prints gives the figure. bpmAt calls no libm and is compared exactly. */
const TEMPO_NATIVE_ULP = 64;
/*
 * Differences measured on 2026-12-10, by group: a tempo case's rows (temposet, tempo, tempoinv)
 * group as tempo:<case>. bellows::TempoMap::Insert (seq/tempomap.h) refuses only a bpm that is not
 * above 0, where the TypeScript's insert also refuses a beat or a bpm that is not finite.
 */
const KNOWN = {
  'tempo:bad3': 'SetBpm(NaN, 100) is accepted: the point sorts first and every beatToSeconds and secondsToBeat after it is NaN',
  'tempo:bad4': 'SetBpm(Infinity, 100) is accepted; the finite queries here do not see it',
  'tempo:bad5': 'SetBpm(4, Infinity) is accepted: bpmAt from beat 4 is Infinity, beatToSeconds stops at 2 s, secondsToBeat from 2 s is Infinity',
  'tempo:bad6': 'RampTo(-Infinity, 90) is accepted: every beatToSeconds and secondsToBeat after it is NaN',
};
const knownKey = (line) => (/^tempo/.test(line) ? 'tempo:' + line.split(' ')[1] : line.split(' ')[0]);

const ulps = (ha, hb) => {
  const a = BigInt('0x' + ha);
  const b = BigInt('0x' + hb);
  if (a >> 63n !== b >> 63n) return Infinity;
  return Number(a > b ? a - b : b - a);
};
const tempoStats = { values: 0, differ: 0, maxUlp: 0, s: 0, beat: 0 };
/* A native tempo row within TEMPO_NATIVE_ULP on its libm values (s, beat) and exact elsewhere. */
function tempoClose(a, b) {
  const ta = a.split(' ');
  const tb = b.split(' ');
  if (!(ta[0] === 'tempo' || ta[0] === 'tempoinv') || ta.length !== tb.length) return false;
  for (let k = 0; k < ta.length; k++) {
    if (ta[k] === tb[k]) continue;
    const x = /^(s|beat)=x([0-9a-f]{16})$/.exec(ta[k]);
    const y = /^(s|beat)=x([0-9a-f]{16})$/.exec(tb[k]);
    if (!x || !y || x[1] !== y[1]) return false;
    const d = ulps(x[2], y[2]);
    tempoStats.differ++;
    tempoStats[x[1]]++;
    tempoStats.maxUlp = Math.max(tempoStats.maxUlp, d);
    if (!(d <= TEMPO_NATIVE_ULP)) return false;
  }
  return true;
}

let mismatches = 0;
const groups = {};
const known = [];
const knownSeen = new Set();
const n = Math.max(cpp.length, js.length);
for (let i = 0; i < n; i++) {
  const a = cpp[i] ?? '<missing in C++>';
  const b = js[i] ?? '<missing in JS>';
  const key = knownKey(b);
  if (/^tempo(inv)? /.test(b)) tempoStats.values += b.split(' ').length - 3;
  if (a === b) continue;
  if (KNOWN[key]) {
    knownSeen.add(key);
    known.push({ i, key, cpp: a, js: b });
    continue;
  }
  if (!WASM && tempoClose(a, b)) continue;
  mismatches++;
  const g = a.split(' ')[0] || 'other';
  (groups[g] ||= []).push({ i, cpp: a, js: b });
}

const total = {};
for (const line of cpp) total[line.split(' ')[0]] = (total[line.split(' ')[0]] || 0) + 1;
const knownIn = (g) => known.filter((k) => k.cpp.split(' ')[0] === g).length;

console.log(`value parity: C++ against TypeScript, exact${WASM ? ', the tempo map on musl' : `, the tempo map's log and exp within ${TEMPO_NATIVE_ULP} ulp`}`);
console.log(`${'group'.padEnd(12)}${'rows'.padStart(6)}${'bad'.padStart(6)}  result`);
for (const g of Object.keys(total)) {
  const bad = (groups[g] || []).length;
  const k = knownIn(g);
  console.log(`${g.padEnd(12)}${String(total[g]).padStart(6)}${String(bad).padStart(6)}  ${bad ? 'FAIL' : 'pass'}${k ? ` (${k} known)` : ''}`);
}
if (mismatches) {
  console.log('\nfirst mismatches:');
  for (const g of Object.keys(groups)) {
    for (const m of groups[g].slice(0, 4)) {
      console.log(`  line ${m.i}\n    C++: ${m.cpp}\n    JS : ${m.js}`);
    }
  }
}
if (Object.keys(KNOWN).length) {
  console.log('\nknown differences (the C++ against the TypeScript, not failing the check):');
  for (const [key, what] of Object.entries(KNOWN)) {
    const rows = known.filter((k) => k.key === key);
    if (!knownSeen.has(key)) {
      console.log(`  ${key}: now agrees, so its KNOWN entry can go`);
      continue;
    }
    console.log(`  ${key}: ${rows.length} rows. ${what}`);
    console.log(`    C++: ${rows[0].cpp}\n    JS : ${rows[0].js}`);
  }
}
if (!WASM) {
  console.log(
    `\ntempo map natively: ${tempoStats.differ} of ${tempoStats.values} reals not bit-identical (beatToSeconds, through log: ${tempoStats.s}; secondsToBeat, through log and exp: ${tempoStats.beat}), largest ${tempoStats.maxUlp} ulp`,
  );
}
console.log(`\n${cpp.length} rows compared, ${mismatches} mismatched${known.length ? `, ${known.length} known` : ''}`);
if (process.argv.includes('--check') && mismatches) process.exit(1);
