/*
 * Value parity for the file parsers: io/wav.h, midifile.h, sf2.h, sfz.h and
 * soundfont.h against src/io/wav.ts, midifile.ts, sf2.ts, sfz.ts and
 * src/engines/soundfont.ts.
 *
 * This script is the single list of cases. It builds the files (from the
 * library's own test fixtures and builders, then every truncation and a
 * seeded set of byte patches of each), the encoder inputs and the SFZ texts,
 * writes them to build/io_corpus.h, dumps what the TypeScript makes of every
 * case, and diffs that line by line against what io.cpp prints from the C++.
 * A failure is compared as well as a success: the C++ must refuse what the
 * TypeScript refuses, with the error the TypeScript's message names.
 *
 * Stored samples print as float bits, reals as the bits of a double (the
 * float build's values widened exactly). A real the TypeScript computes
 * through Math.pow or Math.log10 is tagged m rather than r.
 *
 * The gates:
 *   double, WebAssembly  every line identical. The TypeScript runs inside
 *                        bellows-wasm's withMusl, so pow and log10 are the
 *                        module's own musl on both sides.
 *   double, native       identical, except m values, which may differ
 *                        through Apple's libm by NATIVE_ULPS, and the digest
 *                        of the m values over a whole key and velocity grid.
 *   float                every sample, integer, count, byte and error
 *                        identical; reals within FLOAT_REL relative (or
 *                        FLOAT_ABS) of the TypeScript's double rounded to
 *                        float.
 * Each WebAssembly run also prints how far the double build is from the
 * TypeScript on V8's own Math, for information.
 *
 *   cd packages/bellows && npx vite-node ../bellows-embedded/test/parity/io.mjs
 *     --check          exit non-zero on any failure
 *     --wasm           the harness built as WebAssembly
 *     --asan           native, with AddressSanitizer and UBSan
 *     --real double    one build only
 */

import { execFileSync } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm, loadProgram } from '../../tools/wasm/host.mjs';
import { withMusl } from '../../../bellows-wasm/test/musl.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));
const PKG = join(HERE, '..', '..');
const LIB = join(PKG, '..', 'bellows');
const BUILD = join(HERE, 'build');
const WASM = process.argv.includes('--wasm');
const CHECK = process.argv.includes('--check');
const ASAN = process.argv.includes('--asan');
const realArg = process.argv.indexOf('--real');
const REALS = realArg >= 0 ? [process.argv[realArg + 1]] : ['float', 'double'];
const NATIVE_ULPS = 4;
const FLOAT_REL = 2e-5;
const FLOAT_ABS = 1e-6;

const { decodeWav, encodeWav } = await import(join(LIB, 'src/io/wav.ts'));
const { parseMidi, writeMidi, toScore } = await import(join(LIB, 'src/io/midifile.ts'));
const { SoundFont } = await import(join(LIB, 'src/io/sf2.ts'));
const { parseSfz } = await import(join(LIB, 'src/io/sfz.ts'));
const { samplerBankFromSf2, samplerBankFromSfz } = await import(join(LIB, 'src/engines/soundfont.ts'));
const fx = await import(join(LIB, 'test/soundfont/sf2fixture.ts'));
const { buildStereoSf2 } = await import(join(LIB, 'test/sampler/sf2fixture.ts'));

/* ------------------------------------------------------------------ */
/* Printing                                                            */
/* ------------------------------------------------------------------ */

const F64 = new Float64Array(1);
const U64 = new BigUint64Array(F64.buffer);
const F32 = new Float32Array(1);
const U32 = new Uint32Array(F32.buffer);
const bits64 = (v) => {
  F64[0] = v;
  return U64[0].toString(16).padStart(16, '0');
};
const f32 = (v) => {
  if (Number.isNaN(v)) return ' nan';
  F32[0] = v;
  return ' f' + U32[0].toString(16).padStart(8, '0');
};
const hex = (b) => (b.length ? Buffer.from(b).toString('hex') : '-');
const hex8 = (h) => h.toString(16).padStart(8, '0');
const utf8 = (s) => new TextEncoder().encode(s);
const latin1 = (s) => Uint8Array.from(s, (c) => c.charCodeAt(0) & 0xff);
const FNV0 = 2166136261;
const fnv = (h, s) => {
  for (let i = 0; i < s.length; i++) h = Math.imul(h ^ s.charCodeAt(i), 16777619) >>> 0;
  return h;
};
const fnvBytes = (h, b) => {
  for (let i = 0; i < b.length; i++) h = Math.imul(h ^ b[i], 16777619) >>> 0;
  return h;
};
const fnvFloats = (a, n) => fnvBytes(FNV0, new Uint8Array(a.buffer, a.byteOffset, n * 4));

/* A line with reals in it, printed both as the double build prints it and
 * as the float build would, from the same TypeScript double. */
class Ln {
  constructor(s = '') {
    this.d = s;
    this.f = s;
  }
  s(t) {
    this.d += t;
    this.f += t;
    return this;
  }
  real(tag, v) {
    if (Number.isNaN(v)) return this.s(' nan');
    this.d += ` ${tag}${bits64(v)}`;
    this.f += ` ${tag}${bits64(Math.fround(v))}`;
    return this;
  }
  r(v) {
    return this.real('r', v);
  }
  m(v) {
    return this.real('m', v);
  }
}

function hexLines(out, prefix, bytes) {
  for (let o = 0; o < bytes.length; o += 32) out.push(`${prefix} ${o} ${hex(bytes.subarray(o, o + 32))}`);
}

/* ------------------------------------------------------------------ */
/* Corpus                                                              */
/* ------------------------------------------------------------------ */

const NONE = 0xffffffff;
const blobs = [];
const args = [];
const cases = [];

function blob(bytes) {
  blobs.push(bytes instanceof Uint8Array ? bytes : Uint8Array.from(bytes));
  return blobs.length - 1;
}
function addCase(kind, a, dump) {
  cases.push({ kind, args: args.length, dump });
  for (const v of a) args.push(v >>> 0);
}
function patchArgs(list) {
  const off = args.length;
  for (const [o, v] of list) args.push(o >>> 0, v & 0xff);
  return [off, list.length];
}
function mutate(bytes, trunc, list) {
  const n = trunc === NONE ? bytes.length : Math.min(trunc, bytes.length);
  const out = bytes.slice(0, n);
  for (const [o, v] of list) if (o < n) out[o] = v & 0xff;
  return out;
}
/* exactly the bytes, as their own ArrayBuffer */
const ab = (u8) => u8.slice().buffer;

function prng(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

/* The unchanged file, every truncation, and seeded patches of one to four
 * bytes, half of them inside the hot ranges (the headers that matter). */
function variants(bytes, seed, { random = 100, hot = [[0, 128]], truncate = true, extra = [] } = {}) {
  const out = [{ trunc: NONE, patches: [] }];
  if (truncate) for (let t = 0; t < bytes.length; t++) out.push({ trunc: t, patches: [] });
  for (const p of extra) out.push({ trunc: NONE, patches: p });
  const r = prng(seed);
  const special = [0, 0xff, 0x7f, 0x80, 1];
  for (let k = 0; k < random; k++) {
    const list = [];
    const m = 1 + Math.floor(r() * 4);
    for (let j = 0; j < m; j++) {
      let o;
      if (r() < 0.5) {
        const [a, b] = hot[Math.floor(r() * hot.length)];
        o = a + Math.floor(r() * Math.max(1, Math.min(b, bytes.length) - a));
      } else {
        o = Math.floor(r() * bytes.length);
      }
      list.push([o, r() < 0.3 ? special[Math.floor(r() * special.length)] : Math.floor(r() * 256)]);
    }
    out.push({ trunc: NONE, patches: list });
  }
  return out;
}

/* ------------------------------------------------------------------ */
/* WAV                                                                 */
/* ------------------------------------------------------------------ */

const le16 = (v) => [v & 0xff, (v >> 8) & 0xff];
const le32 = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];
const ascii = (s) => Array.from(s, (c) => c.charCodeAt(0));
const riffChunk = (id, body, size = body.length) => [...ascii(id), ...le32(size), ...body, ...(body.length & 1 ? [0] : [])];
function fmtBody(format, ch, rate, bits, extra = []) {
  const block = ch * (bits >> 3);
  return [...le16(format), ...le16(ch), ...le32(rate), ...le32(rate * block), ...le16(block), ...le16(bits), ...extra];
}
const extensible = (sub, bits) => [...le16(22), ...le16(bits), ...le32(3), ...le16(sub), 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71];
const wavFile = (chunks, riffSize) => {
  const body = [...ascii('WAVE'), ...chunks.flat()];
  return Uint8Array.from([...ascii('RIFF'), ...le32(riffSize ?? body.length), ...body]);
};

function wavError(e) {
  const m = e.message;
  const table = [
    [/buffer too short/, 'too-short'],
    [/not a RIFF\/WAVE/, 'not-riff-wave'],
    [/extensible fmt chunk too short/, 'extensible-too-short'],
    [/fmt chunk too short/, 'fmt-too-short'],
    [/missing fmt/, 'missing-fmt'],
    [/missing data/, 'missing-data'],
    [/no channels/, 'no-channels'],
    [/exceeds maxChannels/, 'too-many-channels'],
    [/invalid sample rate/, 'invalid-sample-rate'],
    [/unsupported PCM bit depth/, 'pcm-depth'],
    [/unsupported float bit depth/, 'float-depth'],
    [/unsupported format code/, 'format'],
    [/unsupported bit depth/, 'bit-depth'],
  ];
  for (const [re, name] of table) if (re.test(m)) return name;
  return 'js:' + m;
}

function dumpWav(id, bytes, maxChannels) {
  let d;
  try {
    d = decodeWav(ab(bytes), { maxChannels });
  } catch (e) {
    return [`wav ${id} err ${wavError(e)}`];
  }
  const frames = d.channels[0].length;
  const out = [`wav ${id} ok ch=${d.channels.length} rate=${d.sampleRate} frames=${frames}`];
  d.channels.forEach((ch, c) => {
    for (let i = 0; i < frames; i += 8) {
      let s = `wav ${id} s ${c} ${i}:`;
      for (let k = i; k < frames && k < i + 8; k++) s += f32(ch[k]);
      out.push(s);
    }
  });
  return out;
}

function wavDecodeCases(bytes, seed, opts = {}, maxChannels = 256) {
  const b = blob(bytes);
  for (const v of variants(bytes, seed, opts)) {
    const [po, pn] = patchArgs(v.patches);
    const input = mutate(bytes, v.trunc, v.patches);
    addCase(1, [b, v.trunc, po, pn, maxChannels], (id) => dumpWav(id, input, maxChannels));
  }
}

function wavEncodeCase(channels, rate, depth) {
  const nch = channels.length;
  const frames = nch ? channels[0].length : 0;
  const planar = new Float32Array(nch * frames);
  channels.forEach((c, i) => planar.set(c, i * frames));
  F64[0] = rate;
  const lo = Number(U64[0] & 0xffffffffn);
  const hi = Number(U64[0] >> 32n);
  addCase(2, [blob(new Uint8Array(planar.buffer)), nch, frames, lo, hi, depth], (id) => {
    let buf;
    try {
      buf = new Uint8Array(encodeWav(channels, rate, { bitDepth: depth }));
    } catch (e) {
      return [`wavenc ${id} err ${wavError(e)}`];
    }
    const out = [`wavenc ${id} ok ${buf.length}`];
    hexLines(out, `wavenc ${id} b`, buf);
    return out;
  });
}

function signal(n, seed, amp = 0.9) {
  const r = prng(seed);
  return Float32Array.from({ length: n }, (_, i) => amp * Math.sin(i * 0.37) + 0.3 * (r() * 2 - 1));
}

function buildWav() {
  /* encodeWav's own output at every depth, odd data sizes for the pad byte */
  wavDecodeCases(new Uint8Array(encodeWav([signal(37, 1)], 44100, { bitDepth: 16 })), 11);
  wavDecodeCases(new Uint8Array(encodeWav([signal(33, 2)], 48000, { bitDepth: 24 })), 12);
  wavDecodeCases(new Uint8Array(encodeWav([signal(20, 3), signal(20, 4), signal(20, 5)], 96000, { bitDepth: 32 })), 13);
  wavDecodeCases(new Uint8Array(encodeWav([signal(25, 6), signal(25, 7)], 22050, { bitDepth: 24 })), 14);

  /* 8 bit, every value, behind an odd-sized unknown chunk */
  const all8 = Array.from({ length: 256 }, (_, i) => i);
  wavDecodeCases(wavFile([riffChunk('LIST', [1, 2, 3]), riffChunk('fmt ', fmtBody(1, 1, 8000, 8)), riffChunk('data', all8)]), 15, { random: 60 });
  /* 32 bit integer edges */
  const i32 = [0, 1, -1, 0x7fffffff, -0x80000000, 0x40000000, 0x7fffff80, 0x7fffffc0, 0x12345678, -0x12345678, 255, 256, 0x7fffff7f];
  wavDecodeCases(wavFile([riffChunk('fmt ', fmtBody(1, 1, 44100, 32)), riffChunk('data', i32.flatMap(le32))]), 16, { random: 40 });
  /* 24 bit edges, stereo */
  const i24 = [0, 1, 0x7fffff, 0x800000, 0xffffff, 0x123456, 0xfedcba, 0x400000];
  wavDecodeCases(wavFile([riffChunk('fmt ', fmtBody(1, 2, 44100, 24)), riffChunk('data', i24.flatMap((v) => [v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff]))]), 17, { random: 40 });
  /* WAVE_FORMAT_EXTENSIBLE around PCM 24 and float 32 */
  wavDecodeCases(wavFile([riffChunk('fmt ', fmtBody(0xfffe, 1, 48000, 24, extensible(1, 24))), riffChunk('data', i24.flatMap((v) => [v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff]))]), 18, { random: 40 });
  const specials = new Float32Array([0, -0, 1, -1, 0.5, 1.5, -2, Infinity, -Infinity, NaN, 1e-45, -1e-45, 1.17549435e-38, 3.4028235e38]);
  wavDecodeCases(wavFile([riffChunk('fmt ', fmtBody(0xfffe, 1, 48000, 32, extensible(3, 32))), riffChunk('data', [...new Uint8Array(specials.buffer)])]), 19, { random: 40 });
  wavDecodeCases(wavFile([riffChunk('fmt ', fmtBody(3, 2, 44100, 32)), riffChunk('data', [...new Uint8Array(specials.buffer)])]), 20, { random: 20 });
  /* data before fmt, a second fmt that wins, a second data that wins, a data size past the end */
  wavDecodeCases(wavFile([riffChunk('data', [1, 2, 3, 4, 5, 6]), riffChunk('fmt ', fmtBody(1, 2, 8000, 8)), riffChunk('fmt ', fmtBody(1, 1, 8000, 16)), riffChunk('data', [9, 8, 7, 6, 5])]), 21, { random: 40 });
  wavDecodeCases(wavFile([riffChunk('fmt ', fmtBody(1, 1, 8000, 16)), [...ascii('data'), ...le32(1000), 1, 2, 3, 4, 5, 6, 7]]), 22, { random: 20 });
  wavDecodeCases(wavFile([riffChunk('fmt ', fmtBody(1, 1, 8000, 16)), riffChunk('data', [1, 2, 3, 4])], 2), 23, { random: 10 });

  /* 16 bit, every value, as written: no variants */
  const all16 = [];
  for (let v = -32768; v < 32768; v++) all16.push(...le16(v));
  wavDecodeCases(wavFile([riffChunk('fmt ', fmtBody(1, 1, 44100, 16)), riffChunk('data', all16)]), 24, { random: 0, truncate: false });

  /* refusals, unchanged */
  const refuse = (chunks, maxCh = 256) => wavDecodeCases(wavFile(chunks), 0, { random: 0, truncate: false }, maxCh);
  const d4 = riffChunk('data', [0, 0, 0, 0]);
  refuse([riffChunk('fmt ', fmtBody(1, 0, 8000, 16)), d4]);
  refuse([riffChunk('fmt ', fmtBody(1, 300, 8000, 16)), d4]);
  refuse([riffChunk('fmt ', fmtBody(1, 3, 8000, 16)), d4], 2);
  refuse([riffChunk('fmt ', fmtBody(1, 1, 8000, 16)), d4], 0);
  refuse([riffChunk('fmt ', fmtBody(1, 256, 8000, 8)), d4]);
  refuse([riffChunk('fmt ', fmtBody(1, 1, 0, 16)), d4]);
  refuse([riffChunk('fmt ', fmtBody(2, 1, 8000, 4)), d4]);
  refuse([riffChunk('fmt ', fmtBody(1, 1, 8000, 12)), d4]);
  refuse([riffChunk('fmt ', fmtBody(3, 1, 8000, 64)), d4]);
  refuse([riffChunk('fmt ', fmtBody(1, 1, 8000, 16).slice(0, 14)), d4]);
  refuse([riffChunk('fmt ', fmtBody(0xfffe, 1, 8000, 16, extensible(1, 16)).slice(0, 30)), d4]);
  refuse([riffChunk('fmt ', fmtBody(0xfffe, 1, 8000, 16, extensible(2, 16))), d4]);
  refuse([d4]);
  refuse([riffChunk('fmt ', fmtBody(1, 1, 8000, 16))]);
  refuse([riffChunk('fmt ', fmtBody(1, 1, 8000, 16)), riffChunk('data', [])]);
  wavDecodeCases(Uint8Array.from([...ascii('RIFX'), 0, 0, 0, 0, ...ascii('WAVE')]), 0, { random: 0, truncate: false });

  /* the encoder */
  const edge = new Float32Array([
    0, -0, 1, -1, 1.0000001, -1.0000001, 2, -3, Infinity, -Infinity, NaN, 0.5, -0.5, 1e-45, -1e-45, 1 / 32767 / 2, -1 / 32767 / 2,
    1.5 / 32767, -1.5 / 32767, 0.5 / 8388607, -0.5 / 8388607, 2.5 / 8388607, -2.5 / 8388607, 0.99999994, -0.99999994, 3e-5, -3e-5,
  ]);
  for (const depth of [16, 24, 32]) {
    wavEncodeCase([edge], 44100, depth);
    wavEncodeCase([signal(301, 30 + depth, 1.4), signal(301, 40 + depth, 0.2)], 48000, depth);
    wavEncodeCase([signal(7, 50 + depth)], 44100.7, depth);
    wavEncodeCase([signal(3, 60 + depth)], 4294967296 + 5, depth);
    wavEncodeCase([signal(2, 61 + depth), signal(2, 62 + depth), signal(2, 63 + depth)], 3e9, depth);
    wavEncodeCase([new Float32Array(0)], 8000, depth);
  }
  const r = prng(99);
  const rnd = Float32Array.from({ length: 2000 }, () => (r() * 2 - 1) * 1.2);
  wavEncodeCase([rnd], 44100, 16);
  wavEncodeCase([rnd], 44100, 24);
  wavEncodeCase([edge], 44100, 8);
  wavEncodeCase([edge], 44100, 0);
  wavEncodeCase([], 44100, 16);
  for (const rate of [0, -1, NaN, Infinity, -Infinity]) wavEncodeCase([edge], rate, 16);
}

/* ------------------------------------------------------------------ */
/* MIDI                                                                */
/* ------------------------------------------------------------------ */

const TYPES = ['noteOn', 'noteOff', 'keyPressure', 'controlChange', 'programChange', 'channelPressure', 'pitchBend', 'tempo', 'timeSignature', 'trackName', 'endOfTrack', 'meta', 'sysex'];

function midiError(e) {
  const m = e.message;
  const table = [
    [/missing MThd/, 'missing-header'],
    [/MThd too short/, 'header-too-short'],
    [/unknown format/, 'unknown-format'],
    [/SMPTE/, 'smpte'],
    [/zero ticks per quarter/, 'zero-division'],
    [/truncated chunk/, 'truncated-chunk'],
    [/expected \d+ tracks, found/, 'track-count'],
    [/exceeds maxEvents/, 'max-events'],
    [/unexpected end of data/, 'unexpected-end'],
    [/truncated VLQ/, 'truncated-vlq'],
    [/VLQ longer than 4 bytes/, 'vlq-too-long'],
    [/invalid data byte/, 'invalid-data-byte'],
    [/no running status/, 'no-running-status'],
    [/unexpected status byte/, 'unexpected-status'],
    [/invalid ticks per quarter/, 'bad-tpq'],
    [/no tracks/, 'no-tracks'],
    [/VLQ out of range/, 'vlq-range'],
  ];
  for (const [re, name] of table) if (re.test(m)) return name;
  return 'js:' + m;
}

/* An event as the C++ Event's plain fields: type ch d1 d2 d3 value bytes. */
function fields(ev) {
  const t = TYPES.indexOf(ev.type);
  const d = ev.data;
  let ch = 0, d1 = 0, d2 = 0, d3 = 0, value = 0, bytes = new Uint8Array(0);
  switch (ev.type) {
    case 'noteOn':
    case 'noteOff':
      [ch, d1, d2] = [ev.channel, d.note, d.velocity];
      break;
    case 'keyPressure':
      [ch, d1, d2] = [ev.channel, d.note, d.value];
      break;
    case 'controlChange':
      [ch, d1, d2] = [ev.channel, d.controller, d.value];
      break;
    case 'programChange':
      [ch, d1] = [ev.channel, d.program];
      break;
    case 'channelPressure':
      [ch, d1] = [ev.channel, d.value];
      break;
    case 'pitchBend':
      [ch, d1, value] = [ev.channel, d.value & 0x7f, d.value];
      break;
    case 'tempo':
      value = d.usPerQuarter;
      break;
    case 'timeSignature':
      [d1, value, d2, d3] = [d.numerator, d.denominator, d.clocksPerClick, d.thirtySecondsPerQuarter];
      break;
    case 'trackName':
      bytes = latin1(d.text);
      break;
    case 'meta':
      [d1, bytes] = [d.metaType, d.bytes];
      break;
    case 'sysex':
      bytes = d.bytes;
      break;
  }
  return `${t} ${ch} ${d1} ${d2} ${d3} ${value} ${hex(bytes)}`;
}

function dumpMidi(tag, id, bytes, vel0, maxEvents, write) {
  let parsed;
  try {
    parsed = parseMidi(ab(bytes), { velocityZeroIsNoteOff: vel0, maxEvents });
  } catch (e) {
    return [`${tag} ${id} err ${midiError(e)}`];
  }
  const total = parsed.tracks.reduce((n, t) => n + t.length, 0);
  const out = [`${tag} ${id} ok fmt=${parsed.format} tpq=${parsed.ticksPerQuarter} tracks=${parsed.tracks.length} events=${total}`];
  parsed.tracks.forEach((t, ti) => t.forEach((ev, i) => out.push(`${tag} ${id} ev ${ti} ${i} ${ev.tick} ${fields(ev)}`)));
  const notes = toScore(parsed);
  out.push(`${tag} ${id} score ${notes.length}`);
  notes.forEach((n, i) => out.push(new Ln(`${tag} ${id} note ${i} ${n.midi} ${n.channel} ${n.track}`).r(n.velocity).r(n.startBeat).r(n.durBeats)));
  if (write) {
    try {
      const w = new Uint8Array(writeMidi(parsed.tracks, parsed.ticksPerQuarter));
      out.push(`${tag} ${id} write ok ${w.length}`);
      hexLines(out, `${tag} ${id} wb`, w);
    } catch (e) {
      out.push(`${tag} ${id} write err ${midiError(e)}`);
    }
  }
  return out;
}

function midiCases(bytes, seed, opts = {}, vel0 = true, maxEvents = 1000000) {
  const b = blob(bytes);
  for (const v of variants(bytes, seed, opts)) {
    const [po, pn] = patchArgs(v.patches);
    const input = mutate(bytes, v.trunc, v.patches);
    addCase(3, [b, v.trunc, po, pn, vel0 ? 1 : 0, maxEvents], (id) => dumpMidi('midi', id, input, vel0, maxEvents, true));
  }
}

const smf = (format, division, tracks, { headerExtra = [], count = tracks.length, chunks = null } = {}) =>
  Uint8Array.from([
    ...ascii('MThd'), 0, 0, 0, 6 + headerExtra.length, 0, format, count >> 8, count & 0xff, division >> 8, division & 0xff, ...headerExtra,
    ...(chunks ?? tracks.map((t) => [...ascii('MTrk'), (t.length >>> 24) & 0xff, (t.length >>> 16) & 0xff, (t.length >>> 8) & 0xff, t.length & 0xff, ...t])).flat(),
  ]);

/* The library test's hand-built format 0 file at 480 tpq, running status. */
const FIXTURE_TRACK = [
  0x00, 0xff, 0x03, 0x04, 0x6c, 0x65, 0x61, 0x64, 0x00, 0xff, 0x51, 0x03, 0x07, 0xa1, 0x20, 0x00, 0xff, 0x58, 0x04, 0x03, 0x03, 0x0c, 0x08,
  0x00, 0x90, 0x3c, 0x64, 0x60, 0x3e, 0x50, 0x60, 0x3c, 0x00, 0x00, 0x3e, 0x00, 0x00, 0xe0, 0x00, 0x40, 0x83, 0x60, 0xff, 0x2f, 0x00,
];

function richTracks() {
  const ev = (tick, type, channel, data) => (channel === null ? { tick, type, data } : { tick, type, channel, data });
  const t0 = [
    ev(0, 'trackName', null, { text: 'conductoré' }),
    ev(0, 'tempo', null, { usPerQuarter: 500000 }),
    ev(0, 'timeSignature', null, { numerator: 7, denominator: 8, clocksPerClick: 24, thirtySecondsPerQuarter: 8 }),
    ev(0, 'meta', null, { metaType: 0x01, bytes: Uint8Array.from(ascii('a text event')) }),
    ev(960, 'tempo', null, { usPerQuarter: 0xffffff }),
    ev(1920, 'meta', null, { metaType: 0x7f, bytes: new Uint8Array(0) }),
    ev(2000, 'endOfTrack', null, {}),
  ];
  const t1 = [
    ev(0, 'programChange', 3, { program: 42 }),
    ev(0, 'controlChange', 3, { controller: 7, value: 100 }),
    ev(10, 'noteOn', 3, { note: 60, velocity: 100 }),
    ev(10, 'noteOn', 3, { note: 60, velocity: 90 }),
    ev(20, 'noteOn', 3, { note: 64, velocity: 1 }),
    ev(30, 'noteOff', 3, { note: 60, velocity: 64 }),
    ev(30, 'pitchBend', 3, { value: 0 }),
    ev(31, 'pitchBend', 3, { value: 16383 }),
    ev(40, 'keyPressure', 3, { note: 64, value: 33 }),
    ev(41, 'channelPressure', 3, { value: 77 }),
    ev(50, 'noteOff', 3, { note: 60, velocity: 0 }),
    ev(60, 'sysex', null, { bytes: Uint8Array.from({ length: 200 }, (_, i) => i & 0x7f) }),
    ev(70, 'noteOn', 9, { note: 36, velocity: 127 }),
    ev(70, 'noteOn', 0, { note: 36, velocity: 127 }),
    ev(5000, 'noteOn', 15, { note: 127, velocity: 50 }),
  ];
  const t2 = [ev(3, 'noteOn', 1, { note: 0, velocity: 1 }), ev(3, 'noteOn', 1, { note: 0, velocity: 2 }), ev(9, 'noteOff', 1, { note: 0, velocity: 0 })];
  return [t0, t1, t2];
}

function midiWriteCase(tracks, tpq, payload = new Uint8Array(0)) {
  const recOff = args.length;
  for (const t of tracks) {
    for (const e of t) {
      const tick = BigInt(e.tick);
      args.push(Number(tick & 0xffffffffn), Number(tick >> 32n), e.type, e.ch ?? 0, e.d1 ?? 0, e.d2 ?? 0, e.d3 ?? 0, (e.value ?? 0) >>> 0, e.off ?? 0, e.len ?? 0);
    }
  }
  const p = blob(payload);
  const sub = (e) => payload.slice(e.off ?? 0, (e.off ?? 0) + (e.len ?? 0));
  const ts = tracks.map((t) =>
    t.map((e) => {
      const { tick } = e;
      const [ch, d1, d2, d3, value] = [e.ch ?? 0, e.d1 ?? 0, e.d2 ?? 0, e.d3 ?? 0, e.value ?? 0];
      switch (TYPES[e.type]) {
        case 'noteOn': return { tick, type: 'noteOn', channel: ch, data: { note: d1, velocity: d2 } };
        case 'noteOff': return { tick, type: 'noteOff', channel: ch, data: { note: d1, velocity: d2 } };
        case 'keyPressure': return { tick, type: 'keyPressure', channel: ch, data: { note: d1, value: d2 } };
        case 'controlChange': return { tick, type: 'controlChange', channel: ch, data: { controller: d1, value: d2 } };
        case 'programChange': return { tick, type: 'programChange', channel: ch, data: { program: d1 } };
        case 'channelPressure': return { tick, type: 'channelPressure', channel: ch, data: { value: d1 } };
        case 'pitchBend': return { tick, type: 'pitchBend', channel: ch, data: { value } };
        case 'tempo': return { tick, type: 'tempo', data: { usPerQuarter: value } };
        case 'timeSignature': return { tick, type: 'timeSignature', data: { numerator: d1, denominator: value, clocksPerClick: d2, thirtySecondsPerQuarter: d3 } };
        case 'trackName': return { tick, type: 'trackName', data: { text: String.fromCharCode(...sub(e)) } };
        case 'endOfTrack': return { tick, type: 'endOfTrack', data: {} };
        case 'meta': return { tick, type: 'meta', data: { metaType: d1, bytes: sub(e) } };
        default: return { tick, type: 'sysex', data: { bytes: sub(e) } };
      }
    }),
  );
  addCase(4, [recOff, p, tpq, tracks.length, ...tracks.map((t) => t.length)], (id) => {
    let w;
    try {
      w = new Uint8Array(writeMidi(ts, tpq));
    } catch (e) {
      return [`midiw ${id} err ${midiError(e)}`];
    }
    const out = [`midiw ${id} ok ${w.length}`];
    hexLines(out, `midiw ${id} b`, w);
    return out.concat(dumpMidi('midiwp', id, w, true, 1000000, false));
  });
}

function buildMidi() {
  const fixture = smf(0, 480, [FIXTURE_TRACK]);
  midiCases(fixture, 101, { random: 150 });
  midiCases(fixture, 0, { random: 0, truncate: false }, false);
  const rich = new Uint8Array(writeMidi(richTracks(), 96));
  midiCases(rich, 102, { random: 250, hot: [[0, 40], [40, rich.length]] });
  midiCases(rich, 0, { random: 0, truncate: false }, false);
  for (const max of [0, 1, 5, 9, 10, 30]) midiCases(fixture, 0, { random: 0, truncate: false }, true, max);

  /* an alien chunk, a long header, format 2 */
  const t = [0x00, 0x90, 0x40, 0x40, 0x10, 0x80, 0x40, 0x00, 0x00, 0xff, 0x2f, 0x00];
  midiCases(smf(2, 96, [], { headerExtra: [9, 9], count: 2, chunks: [[...ascii('XFIH'), 0, 0, 0, 3, 1, 2, 3], [...ascii('MTrk'), 0, 0, 0, t.length, ...t], [...ascii('MTrk'), 0, 0, 0, t.length, ...t]] }), 103, { random: 60 });
  /* format 3, SMPTE, zero division, header too short, more tracks than present, no tracks at all */
  midiCases(smf(3, 96, [t]), 0, { random: 0, truncate: false });
  midiCases(smf(1, 0xe728, [t]), 0, { random: 0, truncate: false });
  midiCases(smf(1, 0, [t]), 0, { random: 0, truncate: false });
  midiCases(Uint8Array.from([...ascii('MThd'), 0, 0, 0, 5, 0, 0, 0, 1, 0, 96, 0, 0, 0, 0]), 0, { random: 0, truncate: false });
  midiCases(smf(1, 96, [t], { count: 3 }), 0, { random: 0, truncate: false });
  midiCases(smf(1, 96, [], { count: 0 }), 0, { random: 0, truncate: false });
  /* running status after a meta event, status 0xf1, a data byte in a channel message, a five byte VLQ,
   * a VLQ cut by the track end, a meta longer than its track, time signatures that are not believed */
  const bad = [
    [0x00, 0x90, 0x40, 0x40, 0x00, 0xff, 0x01, 0x00, 0x00, 0x40, 0x00],
    [0x00, 0xf1, 0x10, 0x00, 0xff, 0x2f, 0x00],
    [0x00, 0x90, 0x40, 0x80],
    [0xff, 0xff, 0xff, 0xff, 0x7f, 0x90, 0x40, 0x40],
    [0x00, 0x90, 0x40, 0x40, 0x81],
    [0x00, 0xff, 0x01, 0x10, 0x41],
    [0x00, 0xff, 0x58, 0x04, 0x04, 0x10, 0x18, 0x08, 0x00, 0xff, 0x58, 0x04, 0x00, 0x02, 0x18, 0x08, 0x00, 0xff, 0x58, 0x04, 0x04, 0x0f, 0x18, 0x08, 0x00, 0xff, 0x58, 0x03, 0x04, 0x02, 0x18, 0x00, 0xff, 0x51, 0x04, 1, 2, 3, 4],
    [0x00, 0xc5, 0x10, 0x05, 0x11, 0x00, 0xd5, 0x7f, 0x00, 0x22, 0x00, 0xf7, 0x02, 0x01, 0x02],
  ];
  bad.forEach((tr, i) => midiCases(smf(0, 96, [tr]), 104 + i, { random: 20 }));
  /* ticks past 2^32 */
  const far = [];
  for (let i = 0; i < 20; i++) far.push(0xff, 0xff, 0xff, 0x7f, 0x90, 0x30 + i, 0x40);
  far.push(0x00, 0xff, 0x2f, 0x00);
  midiCases(smf(0, 1, [far]), 112, { random: 20 });
  /* many events, against maxEvents */
  const spam = [];
  for (let i = 0; i < 4000; i++) spam.push(0x00, 0x90, i & 0x7f, 0x40);
  spam.push(0x00, 0xff, 0x2f, 0x00);
  for (const max of [1000000, 4000, 4001, 100]) midiCases(smf(0, 96, [spam]), 0, { random: 0, truncate: false }, true, max);

  /* the writer on events of its own */
  const E = (tick, type, o = {}) => ({ tick, type, ...o });
  const payload = Uint8Array.from([...ascii('nameÿ\u0080'), 1, 2, 3, ...Array.from({ length: 300 }, (_, i) => i & 0xff)]);
  midiWriteCase([[E(30, 0, { ch: 1, d1: 60, d2: 100 }), E(10, 7, { value: 400000 }), E(10, 3, { ch: 2, d1: 7, d2: 90 }), E(30, 1, { ch: 1, d1: 60 }), E(0, 9, { off: 0, len: 6 })]], 96, payload);
  midiWriteCase([[E(5, 10), E(10, 0, { d1: 1, d2: 2 })], [E(0, 10)], []], 480, payload);
  midiWriteCase([[E(0, 0, { ch: 20, d1: 200, d2: 255 }), E(1, 2, { ch: 15, d1: 128, d2: 129 }), E(2, 4, { d1: 255 }), E(3, 5, { d1: 130 }), E(4, 6, { value: 20000 }), E(5, 6, { value: 0xffffffff }), E(6, 7, { value: 0x1234567 }), E(7, 11, { d1: 0x85, off: 9, len: 0 }), E(8, 12, { off: 9, len: 300 })]], 1, payload);
  const denoms = [1, 2, 3, 5, 6, 11, 12, 23, 24, 45, 46, 0, 65536, 0xffffffff, 0x80000000, 0xb504f333, 0xb504f334, 181, 182];
  midiWriteCase([denoms.map((d, i) => E(i, 8, { d1: 4, value: d, d2: 24, d3: 8 }))], 0x7fff, payload);
  midiWriteCase([[E(0, 0, { d1: 1, d2: 1 })]], 0, payload);
  midiWriteCase([[E(0, 0, { d1: 1, d2: 1 })]], 0x8000, payload);
  midiWriteCase([], 96, payload);
  midiWriteCase([[E(0x10000000, 0, { d1: 1, d2: 1 })]], 96, payload);
  midiWriteCase([[E(0x0fffffff, 0, { d1: 1, d2: 1 }), E(0x0fffffff * 2, 1, { d1: 1 })]], 96, payload);
  const big = [];
  for (let i = 1; i <= 20; i++) big.push(E(0x0fffffff * i, 0, { d1: i, d2: 64 }));
  midiWriteCase([big.reverse()], 96, payload);
  const ties = [];
  const r = prng(7);
  for (let i = 0; i < 300; i++) ties.push(E(Math.floor(r() * 20), Math.floor(r() * 7), { ch: i & 15, d1: i & 0x7f, d2: (i * 7) & 0x7f, value: i * 37 }));
  midiWriteCase([ties, ties.slice(0, 41), ties.slice(100, 300)], 192, payload);
}

/* ------------------------------------------------------------------ */
/* SF2                                                                 */
/* ------------------------------------------------------------------ */

function sf2Error(e) {
  const m = e.message;
  let r;
  if ((r = /^sf2: chunk ([\s\S]{4}) overruns its parent$/.exec(m))) return ['overrun', hex(latin1(r[1]))];
  if ((r = /^sf2: missing pdta (.{4}) chunk$/.exec(m))) return ['missing-pdta-chunk', hex(latin1(r[1]))];
  if ((r = /^sf2: (.{4}) chunk size \d+ is not a positive multiple/.exec(m))) return ['record-size', hex(latin1(r[1]))];
  if ((r = /^sf2: (preset|instrument) bag indices out of range$/.exec(m))) return ['bag-range', hex(latin1(r[1]))];
  if ((r = /^sf2: (preset|instrument) generator indices out of range$/.exec(m))) return ['gen-range', hex(latin1(r[1]))];
  const table = [
    [/^sf2: not a RIFF file$/, 'not-riff'],
    [/^sf2: RIFF form is not sfbk$/, 'not-sfbk'],
    [/^sf2: missing INFO list$/, 'missing-info'],
    [/^sf2: missing pdta list$/, 'missing-pdta'],
    [/^sf2: missing or malformed ifil/, 'bad-ifil'],
    [/^sf2: preset index -?\d+ out of range$/, 'preset-index'],
    [/^sf2: preset references missing instrument/, 'missing-instrument'],
    [/^sf2: zone references missing sample/, 'missing-sample'],
    [/^sf2: sample index -?\d+ out of range$/, 'sample-index'],
    [/^sf2: ROM sample/, 'rom'],
    [/^sf2: file has no smpl chunk$/, 'no-smpl'],
    [/^sf2: sample "[\s\S]*" lies outside the smpl chunk$/, 'outside'],
  ];
  for (const [re, name] of table) if (re.test(m)) return [name, '-'];
  return ['js:' + m, '-'];
}

const KEYS = [0, 1, 20, 21, 40, 59, 60, 61, 62, 80, 100, 126, 127];
const VELS = [0, 1, 26, 27, 50, 64, 100, 101, 126, 127];
const LOOP = { none: 0, loop: 1, loopRelease: 2 };

/* a resolved zone: the exact fields, then the reals */
function zoneParts(z) {
  const s = z.sample;
  const ints =
    ` ${z.sampleIndex} ${hex(latin1(s.name))} ${s.start} ${s.end} ${s.loopStart} ${s.loopEnd} ${s.sampleRate} ${s.originalPitch} ${s.pitchCorrection} ${s.sampleLink} ${s.sampleType}` +
    (z.linkedSampleIndex !== null ? ` L${z.linkedSampleIndex}` : ' L-') +
    ` ${z.keyLo} ${z.keyHi} ${z.velLo} ${z.velHi} ${z.rootKey} ${z.coarseTune} ${z.fineTune} ${z.scaleTuning} ${z.sampleModes} ${z.exclusiveClass} ${z.start} ${z.end} ${z.loopStart} ${z.loopEnd} `;
  const e = z.volEnv;
  const reals = new Ln().m(z.attenuation).r(z.pan).m(e.delay).m(e.attack).m(e.hold).m(e.decay).m(e.sustain).m(e.release).m(z.filterFc).r(z.filterQ);
  return { ints, reals };
}

function dumpSf2(id, bytes, grid) {
  let sf;
  try {
    sf = SoundFont.parse(ab(bytes));
  } catch (e) {
    const [name, tag] = sf2Error(e);
    return [`sf2 ${id} err ${name} ${tag}`];
  }
  const out = [];
  const P = sf.presets.length;
  const S = sf.samples.length;
  out.push(`sf2 ${id} ok ${sf.version.major}.${sf.version.minor} presets=${P} samples=${S} pmods=${sf.presetModulators.length} imods=${sf.instrumentModulators.length} ${hex(latin1(sf.name))}`);
  for (const p of sf.presets) out.push(`sf2 ${id} preset ${p.index} ${p.bank} ${p.program} ${hex(latin1(p.name))} get=${sf.getPreset(p.bank, p.program).index}`);
  sf.samples.forEach((s, i) => out.push(`sf2 ${id} sample ${i} ${s.start} ${s.end} ${s.loopStart} ${s.loopEnd} ${s.sampleRate} ${s.originalPitch} ${s.pitchCorrection} ${s.sampleLink} ${s.sampleType} ${hex(latin1(s.name))}`));
  sf.presetModulators.forEach((m, i) => out.push(`sf2 ${id} pmod ${i} ${m.srcOper} ${m.destOper} ${m.amount} ${m.amtSrcOper} ${m.transOper}`));
  sf.instrumentModulators.forEach((m, i) => out.push(`sf2 ${id} imod ${i} ${m.srcOper} ${m.destOper} ${m.amount} ${m.amtSrcOper} ${m.transOper}`));

  const presets = Math.min(P, 4);
  for (let p = 0; p <= presets; p++) {
    const index = p === presets ? P : p;
    const keys = p === presets ? 1 : 13;
    for (let ki = 0; ki < keys; ki++) {
      for (const vel of VELS) {
        let zs;
        try {
          zs = sf.zonesFor(index, KEYS[ki], vel);
        } catch (e) {
          out.push(`sf2 ${id} zones ${index} ${KEYS[ki]} ${vel} err ${sf2Error(e)[0]}`);
          continue;
        }
        out.push(`sf2 ${id} zones ${index} ${KEYS[ki]} ${vel} n=${zs.length}`);
        for (const z of zs) {
          const { ints, reals } = zoneParts(z);
          const ln = new Ln(`sf2 ${id} z${ints}|`);
          ln.d += reals.d;
          ln.f += reals.f;
          out.push(ln);
        }
      }
    }
  }
  for (let p = 0; grid && p < presets; p++) {
    let hi = FNV0, hd = FNV0, hf = FNV0;
    for (let key = 0; key < 128; key++) {
      for (let vel = 0; vel < 128; vel++) {
        let zs;
        try {
          zs = sf.zonesFor(p, key, vel);
        } catch (e) {
          hi = fnv(hi, `${key} ${vel} ${sf2Error(e)[0]} 0`);
          continue;
        }
        hi = fnv(hi, `${key} ${vel} ok ${zs.length}`);
        for (const z of zs) {
          const { ints, reals } = zoneParts(z);
          hi = fnv(hi, ints);
          hd = fnv(hd, reals.d);
          hf = fnv(hf, reals.f);
        }
      }
    }
    out.push(`sf2 ${id} grid ${p} ${hex8(hi)}`);
    out.push({ d: `sf2 ${id} gridm ${p} ${hex8(hd)}`, f: `sf2 ${id} gridm ${p} ${hex8(hf)}` });
  }

  for (let i = 0; i <= S; i++) {
    let d;
    try {
      d = sf.sampleData(i);
    } catch (e) {
      out.push(`sf2 ${id} data ${i} err ${sf2Error(e)[0]}`);
      continue;
    }
    out.push(`sf2 ${id} data ${i} n=${d.length} ok`);
    for (let k = 0; k < d.length && k < 4096; k += 8) {
      let s = `sf2 ${id} d ${i} ${k}:`;
      for (let j = k; j < d.length && j < k + 8; j++) s += f32(d[j]);
      out.push(s);
    }
  }

  const where = (a) => {
    for (const [idx, full] of sf.sampleCache) if (full.buffer === a.buffer) return ` ${idx}:${(a.byteOffset - full.byteOffset) / 4}`;
    return ' ?';
  };
  for (let i = 0; i <= presets; i++) {
    const [bank, program] = i < presets ? [sf.presets[i].bank, sf.presets[i].program] : [70000, 70000];
    let b;
    try {
      b = samplerBankFromSf2(sf, bank, program);
    } catch (e) {
      out.push(/^soundfont: no preset/.test(e.message) ? `sf2 ${id} bank ${bank} ${program} err 1 ok` : `sf2 ${id} bank ${bank} ${program} err 2 ${sf2Error(e)[0]}`);
      continue;
    }
    out.push(`sf2 ${id} bank ${bank} ${program} n=${b.zones.length}`);
    b.zones.forEach((z, k) => {
      const frames = z.dataR ? Math.min(z.data.length, z.dataR.length) : z.data.length;
      const loc = (a) => (!a ? ' -' : frames === 0 ? ' empty' : where(a));
      const ln = new Ln(`sf2 ${id} bz ${k}${loc(z.data)}${loc(z.dataR)} ${frames} ${hex8(fnvFloats(z.data, frames))} ${hex8(z.dataR ? fnvFloats(z.dataR, frames) : 0)}`);
      ln.r(z.sampleRate).r(z.rootKey).r(z.fineTune).r(z.keyLo).r(z.keyHi).r(z.velLo).r(z.velHi);
      ln.s(` ${z.loopStart !== undefined ? 1 : 0} ${z.loopEnd !== undefined ? 1 : 0}`);
      if (z.loopStart !== undefined) ln.r(z.loopStart);
      if (z.loopEnd !== undefined) ln.r(z.loopEnd);
      ln.s(` lm${LOOP[z.loopMode]}`).m(z.gainDb).r(z.pan).s(` e${z.env ? 1 : 0}`);
      if (z.env) ln.m(z.env.attack).m(z.env.hold).m(z.env.decay).m(z.env.sustain).m(z.env.release);
      out.push(ln);
    });
  }
  return out;
}

function sf2Cases(bytes, seed, opts = {}, grid = false) {
  const b = blob(bytes);
  const at = Buffer.from(bytes).indexOf('pdta');
  const hot = [[0, 64], [Math.max(0, at - 8), bytes.length]];
  variants(bytes, seed, { hot, ...opts }).forEach((v, k) => {
    const [po, pn] = patchArgs(v.patches);
    const input = mutate(bytes, v.trunc, v.patches);
    const g = grid && k === 0;
    addCase(5, [b, v.trunc, po, pn, g ? 1 : 0], (id) => dumpSf2(id, input, g));
  });
}

/* Every generator the resolver reads, clamps and sentinels included, over
 * five presets: key and velocity splits, a stereo pair, a duplicate bank and
 * program, a missing instrument and a missing sample. */
function buildRichSf2() {
  const { gen, bag, rangeAmt, phdrRec, instRec, shdrRec, samples16, sineSamples, chunk, list, riff, infoList, u16 } = fx;
  const pgen = [];
  const pbag = [];
  const pz = (gens) => {
    pbag.push(...bag(pgen.length / 4, 0));
    for (const g of gens) pgen.push(...g);
  };
  /* P0: a global zone, three local zones, a stray zone with no instrument, generators past the terminal */
  pz([gen(48, 50), gen(17, -100), gen(52, 3)]);
  pz([gen(43, rangeAmt(0, 63)), gen(51, 1), gen(41, 0), gen(48, 999)]);
  pz([gen(43, rangeAmt(64, 127)), gen(44, rangeAmt(0, 90)), gen(41, 1)]);
  pz([gen(17, 600)]);
  pz([gen(44, rangeAmt(91, 127)), gen(51, -3), gen(52, 120), gen(34, 2400), gen(37, 300), gen(8, -2000), gen(9, 100), gen(56, -40), gen(41, 1)]);
  const p1 = pbag.length / 4;
  pz([gen(41, 2)]);
  const p2 = pbag.length / 4;
  pz([gen(41, 9)]);
  const p3 = pbag.length / 4;
  pz([gen(43, rangeAmt(30, 31)), gen(41, 3)]);
  const p4 = pbag.length / 4;
  pz([gen(41, 0)]);
  const pend = pbag.length / 4;
  pbag.push(...bag(pgen.length / 4, 0));
  pgen.push(...gen(0, 0));
  const phdr = [...phdrRec('Rich', 0, 0, 0), ...phdrRec('Stereo', 0, 128, p1), ...phdrRec('Dup', 0, 0, p2), ...phdrRec('NoSample', 5, 1, p3), ...phdrRec('Plain', 1, 0, p4), ...phdrRec('EOP', 0, 0, pend)];

  const igen = [];
  const ibag = [];
  const iz = (gens) => {
    ibag.push(...bag(igen.length / 4, 0));
    for (const g of gens) igen.push(...g);
  };
  iz([gen(54, 3), gen(57, 7), gen(8, 9000), gen(9, 300), gen(38, -1200)]);
  iz([gen(43, rangeAmt(0, 40)), gen(0, 4), gen(1, -4), gen(2, 3), gen(3, -3), gen(58, 200), gen(56, 50), gen(53, 0)]);
  iz([gen(43, rangeAmt(41, 127)), gen(37, 2000), gen(34, 8000), gen(36, -32768), gen(35, 32767), gen(38, -12000), gen(33, -32767), gen(53, 1), gen(17, 0)]);
  const i1 = ibag.length / 4;
  iz([gen(44, rangeAmt(0, 63)), gen(53, 1)]);
  iz([gen(44, rangeAmt(64, 127)), gen(54, 1), gen(4, 1), gen(48, 1500), gen(53, 0)]);
  iz([gen(44, rangeAmt(10, 20)), gen(54, 1), gen(12, -1), gen(45, 1), gen(50, -1), gen(58, 64), gen(53, 0)]);
  const i2 = ibag.length / 4;
  iz([gen(53, 2)]);
  iz([gen(53, 3)]);
  iz([gen(53, 6)]);
  const i3 = ibag.length / 4;
  iz([gen(53, 50)]);
  const iend = ibag.length / 4;
  ibag.push(...bag(igen.length / 4, 0));
  igen.push(...gen(0, 0));
  const inst = [...instRec('Split', 0), ...instRec('Layers', i1), ...instRec('Pair', i2), ...instRec('Broken', i3), ...instRec('EOI', iend)];

  const sine = sineSamples(64);
  const saw = Array.from({ length: 96 }, (_, i) => -30000 + i * 625);
  const left = sineSamples(64, 20000);
  const right = sineSamples(66, 10000);
  const smpl = samples16([...sine, ...saw, ...left, ...right, ...new Array(46).fill(0)]);
  const shdr = [
    ...shdrRec('Sine', 0, 64, 8, 56, 44100, 69, -5, 0, 1),
    ...shdrRec('Saw', 64, 160, 70, 150, 22050, 255, 10, 0, 1),
    ...shdrRec('L', 160, 224, 170, 220, 48000, 60, 0, 3, 4),
    ...shdrRec('R', 224, 290, 234, 286, 48000, 60, 0, 2, 2),
    ...shdrRec('Rom', 0, 10, 0, 0, 44100, 60, 0, 0, 0x8001),
    ...shdrRec('Out', 0, 100000, 0, 0, 44100, 60, 0, 0, 1),
    ...shdrRec('Linked', 290, 336, 300, 330, 44100, 60, 0, 99, 8),
    ...shdrRec('EOS', 0, 0, 0, 0, 0, 0, 0, 0, 0),
  ];
  const sm24 = Array.from({ length: 200 }, (_, i) => (i * 37) & 0xff);
  const mod = (a, b, c, d, e) => [...u16(a), ...u16(b), ...u16(c & 0xffff), ...u16(d), ...u16(e)];
  return riff('sfbk', [
    ...infoList('Rich bank, odd'),
    ...list('sdta', [...chunk('smpl', smpl), ...chunk('sm24', sm24)]),
    ...list('pdta', [
      ...chunk('phdr', phdr),
      ...chunk('pbag', pbag),
      ...chunk('pmod', [...mod(0x0502, 48, -960, 0, 0), ...mod(1, 2, 3, 4, 5), ...new Array(10).fill(0)]),
      ...chunk('pgen', pgen),
      ...chunk('inst', inst),
      ...chunk('ibag', ibag),
      ...chunk('imod', [...mod(0xffff, 0xffff, 0x8000, 0xffff, 0xffff), ...new Array(10).fill(0)]),
      ...chunk('igen', igen),
      ...chunk('shdr', shdr),
    ]),
  ]);
}

/* RIFF shapes around a valid pdta: a later list of a type replaces an
 * earlier one, the first chunk of an id in a list is the one used. */
function riffShapes() {
  const { chunk, list, riff, infoList, ascii: fa, u16 } = fx;
  const base = new Uint8Array(fx.buildTestSf2());
  const pdtaAt = Buffer.from(base).indexOf('pdta') - 8;
  const sdtaAt = Buffer.from(base).indexOf('sdta') - 8;
  const pdtaList = [...base.subarray(pdtaAt)];
  const sdtaList = [...base.subarray(sdtaAt, pdtaAt)];
  const out = [];
  out.push(riff('sfbk', [...infoList('First'), ...sdtaList, ...pdtaList, ...list('INFO', chunk('ifil', [...u16(3)]))]));
  out.push(riff('sfbk', [...list('INFO', [...chunk('INAM', fa('no nul')), ...chunk('ifil', [...u16(2), ...u16(1)]), ...chunk('ifil', [1, 2, 3])]), ...chunk('JUNK', [1, 2, 3]), ...chunk('LIST', [1, 2]), ...sdtaList, ...pdtaList]));
  out.push(riff('sfbk', [...infoList('NoSdta'), ...pdtaList]));
  out.push(riff('sfbk', [...infoList('TwoPdta'), ...sdtaList, ...list('pdta', chunk('phdr', [1, 2, 3])), ...pdtaList]));
  out.push(riff('sfbk', [...infoList('NoInfo').slice(0, 0), ...sdtaList, ...pdtaList]));
  out.push(riff('sfbk', [...infoList('NoPdta'), ...sdtaList]));
  out.push(riff('sfbk', [...infoList('BadIfil', 2, 4).map((b, i) => (i === 8 + 4 + 4 ? 6 : b)), ...pdtaList]));
  const bigSize = new Uint8Array(fx.buildTestSf2());
  bigSize[4] = 0xff;
  bigSize[5] = 0xff;
  out.push(bigSize);
  const smallSize = new Uint8Array(fx.buildTestSf2());
  smallSize.set(le32(pdtaAt - 4), 4);
  out.push(smallSize);
  out.push(Uint8Array.from([...fa('RIFF'), 4, 0, 0, 0, ...fa('sfbX')]));
  /* record sizes: a phdr one byte long, an shdr two bytes short of a record, a pbag of nothing */
  const pdtaBody = [...base.subarray(pdtaAt + 12)];
  const swapChunk = (id, body) => {
    const chunks = [];
    for (let o = 0; o + 8 <= pdtaBody.length; ) {
      const cid = String.fromCharCode(...pdtaBody.slice(o, o + 4));
      const size = pdtaBody[o + 4] | (pdtaBody[o + 5] << 8);
      chunks.push(cid === id ? chunk(id, body(pdtaBody.slice(o + 8, o + 8 + size))) : pdtaBody.slice(o, o + 8 + size + (size & 1)));
      o += 8 + size + (size & 1);
    }
    return riff('sfbk', [...infoList('Sizes'), ...sdtaList, ...list('pdta', chunks.flat())]);
  };
  out.push(swapChunk('phdr', (b) => [...b, 0]));
  out.push(swapChunk('shdr', (b) => b.slice(0, b.length - 2)));
  out.push(swapChunk('pbag', () => []));
  out.push(swapChunk('imod', (b) => [...b, ...b.slice(0, 10)]));
  return out.map((b) => new Uint8Array(b));
}

function buildSf2() {
  const { buildTestSf2, buildSimpleSf2, shdrRec, samples16, sineSamples } = fx;
  sf2Cases(new Uint8Array(buildTestSf2()), 201, { random: 150 }, true);
  sf2Cases(new Uint8Array(buildStereoSf2()), 202, { random: 100 }, true);
  sf2Cases(new Uint8Array(buildRichSf2()), 203, { random: 300 }, true);
  const s16 = samples16(sineSamples(48));
  const simple = (shdrs, sm24) => new Uint8Array(buildSimpleSf2({ shdrs, smpl: s16, sm24 }));
  sf2Cases(simple([shdrRec('A', 0, 48, 4, 40, 32000, 60, 0, 0, 1)], Array.from({ length: 48 }, (_, i) => (i * 11) & 0xff)), 204, { random: 60 }, true);
  sf2Cases(simple([shdrRec('A', 0, 48, 4, 40, 32000, 60, 0, 0, 1)], Array.from({ length: 47 }, (_, i) => i)), 0, { random: 0, truncate: false }, true);
  sf2Cases(simple([shdrRec('Rom', 0, 48, 4, 40, 32000, 60, 0, 0, 0x8001)]), 0, { random: 0, truncate: false }, true);
  sf2Cases(simple([shdrRec('Big', 0, 49, 4, 40, 32000, 60, 0, 0, 1)]), 0, { random: 0, truncate: false }, true);
  sf2Cases(simple([shdrRec('Back', 40, 8, 4, 40, 32000, 60, 0, 0, 1)]), 0, { random: 0, truncate: false }, true);
  sf2Cases(simple([shdrRec('Loop', 0, 48, 0, 48, 32000, 60, 0, 0, 1)]), 0, { random: 0, truncate: false }, true);
  for (const b of riffShapes()) sf2Cases(b, 0, { random: 0, truncate: false }, true);
}

/* ------------------------------------------------------------------ */
/* SFZ                                                                 */
/* ------------------------------------------------------------------ */

/* The library tests' fixtures. */
const SALAMANDER = `
// Salamander style snippet
<control>
default_path=48khz24bit\\
<global>
ampeg_release=0.6
<group> lovel=1 hivel=26 amp_veltrack=73
<region> sample=A0v1.wav lokey=21 hikey=22 pitch_keycenter=21 tune=10
<region> sample=C1v1.wav lokey=23 hikey=25 pitch_keycenter=24
<group> lovel=27 hivel=34 amp_veltrack=73
<region> sample=A0v2.wav lokey=21 hikey=22 pitch_keycenter=21
`;
const VSCO = `
<global>
ampeg_attack=0.05 ampeg_release=1.2
<group>
seq_length=2
<region> seq_position=1 sample=Violins_sus_C4_rr1.wav lokey=58 hikey=62 pitch_keycenter=c4 loop_mode=loop_continuous loop_start=9000 loop_end=41000
<region> seq_position=2 sample=Violins_sus_C4_rr2.wav lokey=58 hikey=62 pitch_keycenter=c4 loop_mode=loop_continuous loop_start=8820 loop_end=40120
<group>
<region> lorand=0 hirand=0.5 sample=Cello_stac_C2_a.wav key=c2
<region> lorand=0.5 hirand=1 sample=Cello_stac_C2_b.wav key=c2
`;
const HIERARCHY = `
<global> volume=-6 pan=0 tune=0
<master> pan=-30
<group> tune=5 volume=-3
<region> sample=a.wav
<region> sample=b.wav volume=0
<master>
<region> sample=c.wav
`;

function defineChain(n) {
  const lines = ['#define $A0 x'];
  for (let i = 1; i <= n; i++) lines.push(`#define $A${i} $A${i - 1}$A${i - 1}`);
  return lines.join('\n') + '\n';
}

function sfzError(e) {
  const m = e.message;
  const u = (s) => hex(utf8(s));
  let r;
  if ((r = /^include-failed:([\s\S]*)$/.exec(m))) return `include-failed - ${u(r[1])}`;
  if ((r = /^sfz: #include "([\s\S]*)" but no resolver was provided$/.exec(m))) return `no-resolver - ${u(r[1])}`;
  if ((r = /^sfz: #define expansion of (\$\w+) exceeds \d+ characters$/.exec(m))) return `expansion ${u(r[1])} -`;
  if ((r = /^sfz: invalid note value "([\s\S]*)" for ([a-z0-9_$]+)$/.exec(m))) return `note ${u(r[2])} ${u(r[1])}`;
  if ((r = /^sfz: invalid numeric value "([\s\S]*)" for ([a-z0-9_$]+)$/.exec(m))) return `number ${u(r[2])} ${u(r[1])}`;
  if ((r = /^sfz: unknown loop_mode "([\s\S]*)"$/.exec(m))) return `loop-mode - ${u(r[1])}`;
  const table = [
    [/^sfz: #include nesting too deep$/, 'nesting'],
    [/^sfz: total input exceeds/, 'total-input'],
    [/^sfz: more than \d+ #include directives$/, 'includes'],
    [/^sfz: more than \d+ #define directives$/, 'defines'],
    [/^sfz: #define expansion totals more than/, 'expansion-total'],
  ];
  for (const [re, name] of table) if (re.test(m)) return `${name} - -`;
  return 'js:' + m;
}

const SFZ_LOOP = { no_loop: 1, one_shot: 2, loop_continuous: 3, loop_sustain: 4 };
const OPTS = ['maxIncludeDepth', 'maxExpandedLength', 'maxTotalExpanded', 'maxDefines', 'maxIncludes', 'maxTotalInput'];

function regionLine(r) {
  const p = utf8(r.sample);
  const ln = new Ln(` ${hex8(fnvBytes(FNV0, p))} ${p.length}`);
  ln.r(r.lokey).r(r.hikey).r(r.pitchKeycenter).r(r.lovel).r(r.hivel);
  ln.s(` lm${r.loopMode === null ? 0 : SFZ_LOOP[r.loopMode]} ${r.loopStart !== null ? 1 : 0} ${r.loopEnd !== null ? 1 : 0}`);
  if (r.loopStart !== null) ln.r(r.loopStart);
  if (r.loopEnd !== null) ln.r(r.loopEnd);
  ln.r(r.offset).r(r.tune).r(r.transpose).r(r.volume).r(r.pan).r(r.ampVeltrack);
  const e = r.ampeg;
  ln.r(e.delay).r(e.attack).r(e.hold).r(e.decay).r(e.sustain).r(e.release);
  ln.r(r.seqLength).r(r.seqPosition).r(r.lorand).r(r.hirand).r(r.group).r(r.offBy);
  for (const sw of [r.swLokey, r.swHikey, r.swLast, r.swDown, r.swUp, r.swDefault]) {
    if (sw === null) ln.s(' -');
    else ln.r(sw);
  }
  const keys = Object.keys(r.other).sort();
  ln.s(` o${keys.length}`);
  if (keys.length > 1024) ln.s(' big');
  else for (const k of keys) ln.s(` ${hex(latin1(k))}=${hex(utf8(r.other[k]).subarray(0, 512))}`);
  return ln;
}

async function dumpSfz(id, main, includes, opts, resolver, bridge) {
  let calls = 0;
  const o = { ...opts };
  if (resolver) {
    o.resolveInclude = (path) => {
      calls++;
      if (includes.has(path)) return includes.get(path);
      throw new Error('include-failed:' + path);
    };
  }
  let regions;
  try {
    ({ regions } = await parseSfz(main, o));
  } catch (e) {
    return [`sfz ${id} err ${sfzError(e)} calls=${calls}`];
  }
  const out = [`sfz ${id} ok regions=${regions.length} calls=${calls}`];
  let hd = FNV0, hf = FNV0;
  regions.forEach((r, i) => {
    const ln = regionLine(r);
    if (i < 300) {
      const row = new Ln(`sfz ${id} r ${i}`);
      row.d += ln.d;
      row.f += ln.f;
      out.push(row);
    }
    hd = fnv(hd, ln.d);
    hf = fnv(hf, ln.f);
  });
  out.push({ d: `sfz ${id} all ${hex8(hd)}`, f: `sfz ${id} all ${hex8(hf)}` });
  if (!bridge) return out;

  const loads = [];
  let loadCalls = 0;
  const loader = (path) => {
    loadCalls++;
    const h = fnvBytes(FNV0, utf8(path));
    if (path.startsWith('!')) throw new Error('loader');
    const data = new Float32Array(40 + (h % 64));
    loads.push(data);
    return { data, sampleRate: h & 1 ? 44100 : 48000 };
  };
  let bank;
  try {
    bank = await samplerBankFromSfz(regions, loader);
  } catch {
    out.push(`sfz ${id} bank err 3 at=${regions.findIndex((r) => r.sample.startsWith('!'))} loads=${loadCalls}`);
    return out;
  }
  out.push(`sfz ${id} bank n=${bank.zones.length} loads=${loadCalls}`);
  bank.zones.slice(0, 300).forEach((z, i) => {
    const which = loads.findIndex((d) => d.buffer === z.data.buffer);
    const ln = new Ln(`sfz ${id} bz ${i} ${which}:${which >= 0 ? z.data.byteOffset / 4 : 0} ${z.data.length}`);
    ln.r(z.sampleRate).r(z.rootKey).r(z.fineTune).r(z.keyLo).r(z.keyHi).r(z.velLo).r(z.velHi);
    ln.s(` ${z.loopStart !== undefined ? 1 : 0} ${z.loopEnd !== undefined ? 1 : 0}`);
    if (z.loopStart !== undefined) ln.r(z.loopStart);
    if (z.loopEnd !== undefined) ln.r(z.loopEnd);
    ln.s(` lm${LOOP[z.loopMode]}`).r(z.gainDb).r(z.pan).s(` e${z.env ? 1 : 0}`);
    if (z.env) ln.r(z.env.attack).r(z.env.hold).r(z.env.decay).r(z.env.sustain).r(z.env.release);
    ln.s(` rr${z.roundRobinGroup !== undefined ? 1 : 0}`);
    if (z.roundRobinGroup !== undefined) ln.r(z.roundRobinGroup).r(z.seqPosition);
    out.push(ln);
  });
  return out;
}

/* A text is segments repeated: [string or bytes, count]. Both sides build the
 * same bytes and the TypeScript reads them as file.text() would. */
function textSpec(segs) {
  const list = (typeof segs === 'string' ? [[segs, 1]] : segs).map(([s, n]) => [typeof s === 'string' ? utf8(s) : s, n ?? 1]);
  const a = [list.length];
  const parts = [];
  for (const [b, n] of list) {
    a.push(blob(b), n);
    for (let i = 0; i < n; i++) parts.push(b);
  }
  const all = new Uint8Array(parts.reduce((k, p) => k + p.length, 0));
  let o = 0;
  for (const p of parts) {
    all.set(p, o);
    o += p.length;
  }
  return { a, text: new TextDecoder().decode(all) };
}

function sfzCase(main, { includes = {}, opts = {}, resolver = Object.keys(includes).length > 0, bridge = true } = {}) {
  const m = textSpec(main);
  const a = [...m.a, Object.keys(includes).length];
  const map = new Map();
  for (const [path, segs] of Object.entries(includes)) {
    const t = textSpec(segs);
    a.push(blob(utf8(path)), ...t.a);
    map.set(path, t.text);
  }
  for (const k of OPTS) a.push(opts[k] ?? NONE);
  a.push(resolver ? 1 : 0, bridge ? 1 : 0);
  addCase(6, a, (id) => dumpSfz(id, m.text, map, opts, resolver, bridge));
}

function buildSfz() {
  for (const t of [SALAMANDER, VSCO, HIERARCHY]) sfzCase(t);

  /* note values */
  sfzCase(`<region> sample=n1.wav key=c4
<region> sample=n2.wav key=C#4 lokey=eb-1 hikey=Bb3
<region> sample=n3.wav pitch_keycenter=b#9 lokey=cb0 hikey=-5
<region> sample=n4.wav key=007 hikey=-0
<region> sample=n5.wav key=99999999999999999999 lokey=c99999999999999999999 hikey=bb-12
<region> sample=n6.wav sw_lokey=c1 sw_hikey=d1 sw_last=e1 sw_down=f#1 sw_up=G1 sw_default=a-1
<region> sample=n7.wav KEY=B4 LoKey=g9
`);
  for (const v of ['c', 'h4', 'c4.5', '', '4e2', '+5', 'c 4', 'cbb4', 'c#', '#4', 'c-', '0x10', '1.0']) sfzCase(`<region> sample=x.wav key=${v}\n`);
  sfzCase('<region> sample=x.wav sw_last=q1\n');
  /* numbers as Number() reads them */
  sfzCase(`<region> sample=x.wav volume=1e3 pan=.5 tune=5. transpose=+3 offset=0x1F lovel=0X1f hivel=0o17 group=0b101 off_by=0B11
<region> sample=y.wav lorand=1e-400 hirand=-0 amp_veltrack=3.14159265358979323846264338327950288 ampeg_delay=123456789012345678901234567890
<region> sample=z.wav ampeg_attack=1e-7 ampeg_hold=4.9e-324 ampeg_decay=2.2250738585072011e-308 ampeg_sustain=1.7976931348623157e308 ampeg_release=0x123456789abcdef0123456789
<region> sample=w.wav seq_length=0.1 seq_position=9007199254740993 loop_start=0.30000000000000004 loop_end=1E22 tune=1.e5 transpose=.5e-3 pan=00012 volume=-.0
<region> sample=v.wav volume=0o7777777777777777777777777 pan=0b${'1011'.repeat(20)} tune=${'7'.repeat(140)}.5e-120 transpose=0.${'0'.repeat(150)}1e160
<region> sample=u.wav volume=9007199254740992.5 pan=2.4703282292062328e-324 tune=2.4703282292062327e-324 transpose=1.00000000000000011102230246251565404236316680908203125
`);
  for (const v of ['', 'Infinity', '-Infinity', '1e400', '0x', '-0x1', '+0x1', '1_0', 'abc', '1e', '.', '0x1g', '0b2', '0o8', '1.7976931348623159e308', 'NaN', '1 2', 'infinity', '--1', '1e+', '0x-1']) {
    sfzCase(`<region> sample=x.wav volume=${v}\n`);
  }
  /* loop modes */
  sfzCase(`<region> sample=a.wav loop_mode=one_shot
<region> sample=b.wav loopmode=loop_sustain loopstart=10 loopend=20
<region> sample=c.wav loop_mode=no_loop loop_start=1 loop_end=2
<region> sample=d.wav loop_start=5 loop_end=30
<region> sample=e.wav loop_mode=loop_continuous offset=3.7
`);
  sfzCase('<region> sample=a.wav loop_mode=LOOP_CONTINUOUS\n');
  sfzCase('<region> sample=a.wav loopmode=loop\n');
  /* opcodes the parser keeps verbatim */
  sfzCase(`<global> zebra=1 Alpha=2
<region> sample=u.wav Volume=3 VOLUME=4 foo=bar FOO=baz 123=abc $x=1 __proto__=p constructor=c toString=t hasOwnProperty=h 10=ten 2=two zz=
<region> sample=v.wav alpha=override
`);
  /* default_path */
  sfzCase(`<control> default_path=a\\b\\
<region> sample=c\\d.wav
<region> default_path=e/ sample=f.wav
<region> sample=g.wav
<global> default_path=h\\
<region> sample=i.wav
<curve> default_path=from_curve/
<region> sample=j.wav
`);
  /* headers */
  sfzCase(`volume=-1
< Region > sample=h1.wav
<REGION>sample=h2.wav<region>sample=h3.wav
<curve> sample=no.wav
<effect> volume=99
<region> sample=h4.wav
<foo> volume=3
<region> sample=h5.wav
<control> volume=9 pan=9
<region> sample=h6.wav
<region sample=unclosed.wav
<group>sample=g.wav <region> <region>key=60
<master> <region>
<region> sample=My Piano C4.wav lokey=60 hikey=61
<region> sample=x.wav <region>
<region>sample=y.wav<>lokey=3<unknown header>hikey=4
`);
  /* comments */
  sfzCase(`// a whole line
<region> sample=a.wav // the rest lokey=5
<region> sample=a/b.wav lokey=6 /hikey=7
#include "a//b.sfz"
<region> sample=c.wav//x
`, { includes: { 'a//b.sfz': '<region> sample=never.wav\n' } });
  /* line endings and JavaScript's whitespace */
  sfzCase('<region> sample=cr1.wav\r<region> sample=cr2.wav lokey=2\r\r<region> sample=cr3.wav\r\n<region> sample=lf.wav\n\r<region> sample=last.wav');
  sfzCase('﻿<region> sample=bom.wav\n﻿<region> sample=bom2.wav﻿ lokey=﻿3﻿\n');
  sfzCase('<region> sample=a.wav lokey=5 hikey=9\n<region> sample= nb sp.wav  tune=　1　\n<region>\tsample=\ttab.wav\t\tvolume=\t-2\t\n');
  sfzCase('<region> sample=  x .wav   pan= 5\n<region> sample=\u0085nel.wav\u0085\n<region> sample=᠎mvs.wav᠎\n');
  sfzCase('<region> sample=\u{1F3B9}pianoé.wav lokey=1\n<region> sample=中文.wav\n');
  sfzCase(' \t\n\r\n   \n');
  sfzCase('');
  /* includes */
  sfzCase('#include "inc/a.sfz"\n<region> sample=$S key=$K\n', { includes: { 'inc/a.sfz': '#define $S from_include.wav\r\n#define $K d#2\r\n<group> volume=-3\r\n' } });
  sfzCase('  #include  "x y.sfz"   \n\t#include\t"é.sfz"\n#include "x y.sfz" trailing\n', { includes: { 'x y.sfz': '﻿<region> sample=space.wav\n', 'é.sfz': '<region> sample=accent.wav\r' } });
  const chain = (n) => {
    const inc = {};
    for (let i = 1; i <= n; i++) inc[`c${i}.sfz`] = i < n ? `<region> sample=c${i}.wav\n#include "c${i + 1}.sfz"\n` : `<region> sample=c${i}.wav\n`;
    return inc;
  };
  sfzCase('#include "c1.sfz"\n', { includes: chain(16) });
  sfzCase('#include "c1.sfz"\n', { includes: chain(17) });
  sfzCase('#include "c1.sfz"\n', { includes: chain(5), opts: { maxIncludeDepth: 3 } });
  sfzCase('#include "missing.sfz"\n<region> sample=a.wav\n', { includes: { 'other.sfz': '' } });
  sfzCase('<region> sample=a.wav\n#include "x.sfz"\n', { resolver: false });
  const four = '#include "e.sfz"\n'.repeat(4);
  sfzCase(four, { includes: { 'e.sfz': '<region> sample=e.wav\n' }, opts: { maxIncludes: 3 } });
  sfzCase(four, { includes: { 'e.sfz': '<region> sample=e.wav\n' }, opts: { maxIncludes: 4 } });
  const breadth = {};
  for (let i = 0; i < 12; i++) breadth[`b${i}.sfz`] = i < 11 ? `#include "b${i + 1}.sfz"\n#include "b${i + 1}.sfz"\n` : '<region> sample=leaf.wav\n';
  sfzCase('#include "b0.sfz"\n', { includes: breadth });
  sfzCase('#include "b6.sfz"\n', { includes: breadth });
  sfzCase('<region> sample=t.wav\n#include "big.sfz"\n', { includes: { 'big.sfz': [['<region> sample=t.wav\n', 10]] }, opts: { maxTotalInput: 200 } });
  sfzCase('<region> sample=t.wav\n#include "big.sfz"\n', { includes: { 'big.sfz': [['<region> sample=t.wav\n', 10]] }, opts: { maxTotalInput: 250 } });
  sfzCase([['\u{1F3B9}', 50]], { opts: { maxTotalInput: 99 } });
  sfzCase([['\u{1F3B9}', 50]], { opts: { maxTotalInput: 100 } });
  /* defines */
  sfzCase('#define $NOTE 60\n#define $NOTE2 62\n<region> sample=a.wav key=$NOTE2 lokey=$NOTE\n');
  sfzCase('#define $A 1\n#define $AB 2\n#define $A 333\n<region> sample=$AB$A.wav\n#define $X 7\n#define $Y 8\n<region> sample=$X$Y$XY.wav\n');
  sfzCase('#define $A x$B\n#define $B y\n<region> sample=$A.wav\n#define $C $A$B\n<region> sample=$C.wav\n');
  sfzCase('#define $ x\n#define $A\n#define $A b c\n#define  $A\tb  \n<region> sample=$A.wav\n#define $Z $$Z\n<region> sample=$Z.wav\n');
  sfzCase('#define $V \u{1F3B9}\u{1F3B9}\n<region> sample=$V$V$V.wav\n', { opts: { maxExpandedLength: 37 } });
  sfzCase('#define $V \u{1F3B9}\u{1F3B9}\n<region> sample=$V$V$V.wav\n', { opts: { maxExpandedLength: 36 } });
  sfzCase(defineChain(9), { opts: { maxExpandedLength: 600 } });
  sfzCase(defineChain(10), { opts: { maxExpandedLength: 600 } });
  sfzCase(defineChain(28));
  sfzCase('#define $A 1\n#define $B 2\n#define $A 3\n#define $C 4\n', { opts: { maxDefines: 2 } });
  sfzCase('#define $A 1\n#define $B 2\n#define $A 3\n', { opts: { maxDefines: 2 } });
  sfzCase([['#define $V abcdefghij\n', 1], ['<region> sample=$V$V.wav\n', 10]], { opts: { maxTotalExpanded: 370 } });
  sfzCase([['#define $V abcdefghij\n', 1], ['<region> sample=$V$V.wav\n', 11]], { opts: { maxTotalExpanded: 370 } });
  sfzCase([['#define $V abcdefghij\n', 1], ['<region> sample=$V$V.wav $W\n', 11]], { opts: { maxTotalExpanded: 400 } });
  sfzCase([['#define $V v\n', 1], ['<region> sample=a$V.wav\n', 3000]], { opts: { maxTotalExpanded: 1 } });
  /* regions without a sample */
  sfzCase('<region> lokey=1\n<region> sample=\n<group> sample=g.wav\n<region> lokey=3\n<region> sample=  \n');
  /* error order: key is read first, then the merged map in order */
  sfzCase('<global> lokey=zz\n<region> sample=a.wav key=qq\n');
  sfzCase('<global> volume=bad\n<region> sample=a.wav pan=bad2\n');
  sfzCase('<global> zz=1 volume=bad\n<group> pan=bad2 volume=2\n<region> sample=a.wav\n');
  /* size */
  sfzCase([['<region> sample=s.wav lokey=1 hikey=2 volume=-3.5\n', 20000]], { opts: { maxTotalExpanded: 1 } });
  sfzCase([['<region> sample=s.wav\n', 100]], { opts: { maxTotalInput: 1000 } });
  sfzCase([['<', 5000]]);
  sfzCase([['x', 5000]]);
  sfzCase([['<a', 3000], ['>', 1]]);
  sfzCase([['<region> sample=', 1], ['a', 3000], ['=b', 1]]);
  /* the bridge */
  sfzCase(`<region> sample=o1.wav offset=10 loop_start=20 loop_end=30
<region> sample=o1.wav offset=-5 loop_mode=one_shot loop_start=1 loop_end=9
<region> sample=o2.wav offset=1000 loop_mode=loop_sustain loop_start=3 loop_end=4
<region> sample=o2.wav offset=3.7 loop_start=6
<group> seq_length=3
<region> sample=r1.wav lokey=1 hikey=2 seq_position=1
<region> sample=r2.wav lokey=1 hikey=2 seq_position=2
<region> sample=r3.wav lokey=1 hikey=3 seq_position=1
<region> sample=r1.wav lokey=1 hikey=2 seq_position=3
<group> seq_length=1
<region> sample=r9.wav ampeg_sustain=150 pan=150 transpose=2 tune=-7
<region> sample=r9.wav ampeg_sustain=-10 pan=-250 ampeg_attack=0.25
<region> sample=r9.wav ampeg_delay=0.1
<control> default_path=d\\
<region> sample=r9.wav
<control> default_path=
<region> sample=d/r9.wav
`);
  sfzCase('<region> sample=ok.wav\n<region> sample=!bad.wav\n<region> sample=later.wav\n');

  /* seeded edits of the fixtures */
  const alphabet = '<>=/\\#"$ \t\r\nabcAZ09_.-';
  const seeds = [SALAMANDER, VSCO, HIERARCHY, '#define $K 60\n<region> sample=k.wav key=$K loop_mode=one_shot\n#include "i.sfz"\n'];
  const r = prng(301);
  for (let k = 0; k < 400; k++) {
    let t = seeds[k % seeds.length];
    const edits = 1 + Math.floor(r() * 5);
    for (let j = 0; j < edits; j++) {
      const at = Math.floor(r() * (t.length + 1));
      const c = alphabet[Math.floor(r() * alphabet.length)];
      const op = r();
      t = op < 0.4 ? t.slice(0, at) + c + t.slice(at) : op < 0.7 ? t.slice(0, at) + t.slice(at + 1) : t.slice(0, at) + c + t.slice(at + 1);
    }
    sfzCase(t, { includes: { 'i.sfz': '<region> sample=inc.wav\n' }, resolver: k % 3 !== 0 });
  }
}

/* ------------------------------------------------------------------ */
/* Run                                                                 */
/* ------------------------------------------------------------------ */

buildWav();
buildMidi();
buildSf2();
buildSfz();

mkdirSync(BUILD, { recursive: true });
{
  const lit = (b) => {
    let s = '';
    for (let o = 0; o < b.length; o += 64) {
      s += '\n  "';
      for (let i = o; i < b.length && i < o + 64; i++) s += '\\x' + b[i].toString(16).padStart(2, '0');
      s += '"';
    }
    return s || '""';
  };
  let h = '/* Generated by io.mjs: the parser parity corpus. */\n#pragma once\n#include <stdint.h>\n';
  h += 'struct Blob {\n  const uint8_t* p;\n  uint32_t n;\n};\nstruct Case {\n  uint32_t kind, args;\n};\n';
  blobs.forEach((b, i) => (h += `static const char kB${i}[] = ${lit(b)};\n`));
  h += `static const Blob kBlobs[] = {\n${blobs.map((b, i) => `  {reinterpret_cast<const uint8_t*>(kB${i}), ${b.length}u}`).join(',\n')}};\n`;
  h += `static const uint32_t kArgs[] = {${args.map((v) => v + 'u').join(',')}};\n`;
  h += `static const Case kCases[] = {${cases.map((c) => `{${c.kind}u, ${c.args}u}`).join(',')}};\n`;
  writeFileSync(join(BUILD, 'io_corpus.h'), h);
}

async function dumpAll() {
  const lines = [];
  for (let i = 0; i < cases.length; i++) for (const l of await cases[i].dump(i)) lines.push(l);
  return lines;
}

const t0 = Date.now();
const ref = WASM ? await withMusl(dumpAll) : await dumpAll();
const v8 = WASM ? await dumpAll() : null;
const jsMs = Date.now() - t0;

function runCpp(real) {
  if (WASM) {
    const run = loadProgram(buildWasm([join(HERE, 'io.cpp')], join(BUILD, `io_${real}.wasm`), { defines: [`BELLOWS_REAL=${real}`], include: [join(PKG, 'src'), BUILD] }));
    let text = '';
    for (let from = 0; from < cases.length; from += 150) text += run([String(from), String(Math.min(cases.length, from + 150))]).toString();
    return text;
  }
  const bin = join(BUILD, `io_${real}${ASAN ? '_asan' : ''}`);
  const flags = ASAN ? ['-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer'] : ['-O2'];
  execFileSync('c++', ['-std=c++17', ...flags, '-ffp-contract=off', '-Wall', '-Wextra', `-DBELLOWS_REAL=${real}`, '-I', join(PKG, 'src'), '-I', BUILD, join(HERE, 'io.cpp'), '-o', bin], { stdio: 'inherit' });
  return execFileSync(bin, [], { maxBuffer: 1 << 30 }).toString();
}

const REAL_TOKEN = /^([rm])([0-9a-f]{16})$/;
const asDouble = (h) => {
  U64[0] = BigInt('0x' + h);
  return F64[0];
};
const ulps = (a, b) => {
  F64[0] = a;
  const x = U64[0];
  F64[0] = b;
  const y = U64[0];
  return Number(x > y ? x - y : y - x);
};

/* Why a C++ line fails against the TypeScript's, or '' if it passes the gate. */
function compareLine(c, js, real, stats) {
  if (c === js) return '';
  if (WASM && real === 'double') return 'differs';
  if (/^sf2 \d+ gridm /.test(js)) {
    stats.digests++;
    return '';
  }
  const a = c.split(' ');
  const b = js.split(' ');
  if (a.length !== b.length) return 'shape';
  for (let i = 0; i < a.length; i++) {
    if (a[i] === b[i]) continue;
    const x = REAL_TOKEN.exec(a[i]);
    const y = REAL_TOKEN.exec(b[i]);
    if (!x || !y || x[1] !== y[1]) return `token ${i}`;
    const u = asDouble(x[2]);
    const v = asDouble(y[2]);
    if (real === 'float') {
      const rel = Math.abs(u - v) / Math.abs(v);
      stats.floatRel = Math.max(stats.floatRel, Number.isFinite(rel) ? rel : 0);
      if (!(rel <= FLOAT_REL) && !(Math.abs(u - v) <= FLOAT_ABS)) return `float token ${i}`;
      stats.tokens++;
    } else {
      if (y[1] !== 'm') return `exact token ${i}`;
      const d = ulps(u, v);
      stats.maxUlp = Math.max(stats.maxUlp, d);
      if (d > NATIVE_ULPS) return `libm token ${i}`;
      stats.tokens++;
    }
  }
  return '';
}

console.log(`value parity, file parsers: C++${WASM ? ' (WebAssembly)' : ASAN ? ' (AddressSanitizer, UBSan)' : ''} against the TypeScript`);
console.log(`${cases.length} cases, ${blobs.length} files and texts, TypeScript dump ${ref.length} lines in ${jsMs} ms${WASM ? ' (twice: on musl, and on V8)' : ''}`);
let failed = false;
for (const real of REALS) {
  const t1 = Date.now();
  const cpp = runCpp(real).split('\n');
  if (cpp[cpp.length - 1] === '') cpp.pop();
  const pick = (l) => (typeof l === 'string' ? l : real === 'float' ? l.f : l.d);
  const stats = { floatRel: 0, maxUlp: 0, tokens: 0, digests: 0 };
  const groups = {};
  const bad = [];
  let v8Diff = 0;
  const n = Math.max(cpp.length, ref.length);
  for (let i = 0; i < n; i++) {
    const js = i < ref.length ? pick(ref[i]) : '<missing>';
    const c = cpp[i] ?? '<missing>';
    const g = js.split(' ')[0];
    groups[g] ||= { rows: 0, exact: 0, bad: 0 };
    groups[g].rows++;
    if (c === js) groups[g].exact++;
    const why = compareLine(c, js, real, stats);
    if (why) {
      groups[g].bad++;
      bad.push({ i, why, cpp: c, js });
    }
    if (v8 && real === 'double' && i < v8.length && c !== pick(v8[i])) v8Diff++;
  }
  const gate =
    real === 'float'
      ? `reals within ${FLOAT_REL} relative or ${FLOAT_ABS} absolute, all else identical`
      : WASM
        ? 'every line identical (TypeScript on musl libm)'
        : `identical; m values within ${NATIVE_ULPS} ulp`;
  console.log(`\n${real} build (${Date.now() - t1} ms), gate: ${gate}`);
  console.log(`${'group'.padEnd(8)}${'lines'.padStart(9)}${'exact'.padStart(9)}${'bad'.padStart(6)}  result`);
  for (const [g, s] of Object.entries(groups)) {
    console.log(`${g.padEnd(8)}${String(s.rows).padStart(9)}${String(s.exact).padStart(9)}${String(s.bad).padStart(6)}  ${s.bad ? 'FAIL' : 'pass'}`);
  }
  const exact = Object.values(groups).reduce((k, s) => k + s.exact, 0);
  console.log(`${n} lines, ${exact} bit-identical, ${bad.length} failing`);
  if (real === 'float') console.log(`reals not bit-identical: ${stats.tokens}, largest relative difference ${stats.floatRel.toExponential(2)}`);
  if (real === 'double' && !WASM) console.log(`m values not bit-identical: ${stats.tokens}, largest ${stats.maxUlp} ulp`);
  if (stats.digests) console.log(`grid digests of m values that differ (not gated in this build): ${stats.digests}`);
  if (v8 && real === 'double') console.log(`for information, against the TypeScript on V8's own Math: ${v8Diff} of ${n} lines differ`);
  for (const m of bad.slice(0, 8)) console.log(`  line ${m.i} (${m.why})\n    C++: ${m.cpp.slice(0, 300)}\n    JS : ${m.js.slice(0, 300)}`);
  if (bad.length) failed = true;
}
if (CHECK && failed) process.exit(1);
