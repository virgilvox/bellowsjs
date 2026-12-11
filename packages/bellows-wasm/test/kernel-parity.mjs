/*
 * The module's kernel (src/kernel.cpp and src/kernel.js) against the TypeScript KernelEngine, on
 * whole scores.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/kernel-parity.mjs [--report] [--only=name]
 *
 * Two kinds of row.
 *
 * Exact rows play only units the module does not carry: copies of the TypeScript defs under new
 * ids (a different def object, so the module's kernel plays them in JavaScript), tier 3 defOps,
 * and sample banks. Every sample those units make is the TypeScript's own, so whatever the module
 * does around them (the event queue and its block splitting, voice allocation and stealing,
 * param ramps, gains and pans and their glides, sends, buses, chains, the master, panic,
 * channels replaced and removed) is compared bit for bit, apart from the units.
 *
 * Native rows play the units the module carries, under their TypeScript ids, and are gated
 * like test/parity.mjs: every sample identical at 44.1, 48 and 96 kHz, with the RMS of the
 * difference over the RMS of the TypeScript render printed as the figure. A row whose units reach
 * a transcendental whose last bit V8 and musl differ on is gated twice, as there: with V8's Math
 * at the figure measured, and with the Math functions it names swapped for the module's libm
 * (test/musl.mjs), at identity.
 *
 * Every render by the module's kernel must be the module's kernel, not KernelEngine standing in
 * for it, and in a native row every unit the module carries must be its own: a TypeScript unit
 * made from a builtin def, or a bank engine from resolveBankEngine, during such a render fails the
 * row (but for the seeds row, whose odd seeds play in JavaScript by design and must).
 *
 * The direct inputs and outputs (KernelIO) are an exact row of their own, driven block by block,
 * since renderOffline passes no io: every direct output array and the master, bit for bit, with
 * the io's shape changing between blocks.
 *
 * The intern rows send internParam messages, as the facade does when it names a param for the
 * first time (Bellows.paramIndex), and play Param and ParamRamp events by the indices they bind,
 * on indices fresh to each render, since both kernels share this realm's name table. The orders the
 * facade never sends (an event queued before its index is bound, an index bound again under a
 * queued event) are gated too (INTERN_EDGES): both kernels read the name when the event plays.
 *
 * Then the path: the plugin's worklet script, run in a worklet scope on this thread, must give
 * what register() and renderOffline gave, bit for bit. Last, above the module's top rate its
 * kernel must decline and the render be KernelEngine's.
 *
 * Everything comes from one copy of bellowsjs (the built dist the plugin imports), because the
 * registry, the builtin defs and the interned param names are that copy's.
 */

import {
  EventKind,
  bankEngineResolver,
  getEffect,
  getEngine,
  internParam,
  registerBuiltins,
  registerEffect,
  registerEngine,
  renderOffline,
} from 'bellowsjs';
import { renderWorkletInProcess } from '../../bellows/src/kernel/offline-context.ts';
import { KERNEL_NAME, bellowsWasm, engineIds, effectIds } from '../dist/index.js';
import { withMusl } from './musl.mjs';

const REPORT = process.argv.includes('--report');
const EXACT = process.argv.includes('--exact');
const ONLY = (process.argv.find((a) => a.startsWith('--only=')) ?? '').slice(7).split(',').filter(Boolean);

registerBuiltins();
const plugin = bellowsWasm({ kernel: true });
plugin.register();

/* TypeScript units made since the last take(): voices and effects from the builtin defs (not the
 * js- copies, which call with themselves as this), and bank engines resolved. */
const tsMade = { n: 0 };
const takeMade = () => {
  const n = tsMade.n;
  tsMade.n = 0;
  return n;
};
for (const id of engineIds) {
  let def;
  try {
    def = getEngine(id);
  } catch {
    continue;
  }
  const createVoice = def.createVoice;
  def.createVoice = function (...args) {
    if (this === def) tsMade.n++;
    return createVoice.apply(this, args);
  };
}
for (const id of effectIds) {
  const def = getEffect(id);
  const create = def.create;
  def.create = function (...args) {
    if (this === def) tsMade.n++;
    return create.apply(this, args);
  };
}
const isModuleKernel = (k) => k?.constructor?.name === 'WasmKernel';

/* JavaScript copies of builtins under new ids: the module's kernel plays these as foreign units. */
const jsEngine = (id) => {
  const def = { ...getEngine(id), id: 'js-' + id };
  registerEngine(def);
  return def.id;
};
const jsEffect = (id) => {
  const def = { ...getEffect(id), id: 'js-' + id };
  registerEffect(def);
  return def.id;
};

const P = {
  cutoff: internParam('cutoff'),
  resonance: internParam('resonance'),
  decay: internParam('decay'),
  damp: internParam('damp'),
  nothing: internParam('noSuchParam'),
};

const N = (time, target, a, b, c = 0.8) => ({ time, kind: EventKind.NoteOn, target, a, b, c });
const O = (time, target, a) => ({ time, kind: EventKind.NoteOff, target, a, b: 0, c: 0 });
const PR = (time, target, param, value) => ({ time, kind: EventKind.Param, target, a: param, b: value, c: 0 });
const RMP = (time, target, param, value, seconds) => ({ time, kind: EventKind.ParamRamp, target, a: param, b: value, c: seconds });
const ALL = (time, target) => ({ time, kind: EventKind.AllNotesOff, target, a: 0, b: 0, c: 0 });

/* messages applied at the first block at or after their time */
function timed(list) {
  const done = new Set();
  return (engine, t) => {
    list.forEach(([at, msg], i) => {
      if (!done.has(i) && t + 1e-9 >= at) {
        engine.apply(msg);
        done.add(i);
      }
    });
  };
}

function sine(n, hz, sr, amp = 0.5) {
  const d = new Float32Array(n);
  for (let i = 0; i < n; i++) d[i] = amp * Math.sin((2 * Math.PI * hz * i) / sr) * (1 - i / n);
  return d;
}

const TIER3_ENGINE = `{
  id: 'tier3-sine', label: 'tier 3 sine', params: [{ name: 'level', default: 0.3, min: 0, max: 1 }],
  createVoice(sr, params) {
    let ph = 0, inc = 0, amp = 0, on = false, env = 0;
    return {
      noteOn(f, v) { inc = f / sr; amp = v * (params.level ?? 0.3); on = true; env = 1; },
      noteOff() { on = false; },
      get active() { return on || env > 1e-4; },
      setParam(n, v) { if (n === 'level') params.level = v; },
      process(l, r, from, to) {
        for (let i = from; i < to; i++) {
          if (!on) env *= 0.999;
          const s = Math.sin(2 * Math.PI * ph) * amp * env;
          ph += inc; if (ph >= 1) ph -= 1;
          l[i] += s; r[i] += s * 0.5;
        }
      },
    };
  },
}`;
const TIER3_EFFECT = `{
  id: 'tier3-crush', label: 'tier 3 crush', params: [{ name: 'steps', default: 16, min: 2, max: 64 }],
  create(sr, params) {
    let steps = params.steps ?? 16;
    return {
      setParam(n, v) { if (n === 'steps') steps = v; },
      reset() {},
      process(l, r, from, to) { for (let i = from; i < to; i++) { l[i] = Math.round(l[i] * steps) / steps; r[i] = Math.round(r[i] * steps) / steps; } },
    };
  },
}`;

/* ---------------- exact rows ---------------- */

function exactRows() {
  const va = jsEngine('va');
  const fm = jsEngine('fm');
  const pluck = jsEngine('pluck');
  const kick = jsEngine('kick');
  const plate = jsEffect('plate');
  const delay = jsEffect('delay');
  const comp = jsEffect('compressor');
  const sat = jsEffect('saturator');
  const chorus = jsEffect('chorus');
  const rows = {};

  rows.mix = {
    seconds: 1.2,
    score: [
      { type: 'createChannel', id: 0, engineId: va, params: { cutoff: 900, resonance: 0.4 }, seed: 'k0' },
      { type: 'createChannel', id: 1, engineId: fm, params: {}, seed: 'k1' },
      { type: 'createChannel', id: 2, engineId: kick, params: {}, seed: 'k2' },
      { type: 'createChannel', id: 3, engineId: pluck, params: { damp: 0.4 }, seed: 'k3' },
      { type: 'channelGain', id: 0, gain: 0.7 },
      { type: 'channelGain', id: 1, gain: 0.5 },
      { type: 'channelPan', id: 1, pan: 0.4 },
      { type: 'channelPan', id: 3, pan: -2 },
      { type: 'createBus', id: 1, chain: [{ effectId: plate, params: { decay: 0.6, mix: 1 } }], returnLevel: 0.35 },
      { type: 'createBus', id: 2, chain: [{ effectId: delay, params: { timeL: 0.1, timeR: 0.15, mix: 1 } }], returnLevel: 0.3 },
      { type: 'send', channelId: 1, busId: 1, level: 0.5 },
      { type: 'send', channelId: 3, busId: 1, level: 0.6 },
      { type: 'send', channelId: 3, busId: 2, level: 0.4 },
      { type: 'send', channelId: 0, busId: 9, level: 0.4 },
      { type: 'channelFx', id: 0, chain: [{ effectId: sat, params: { drive: 2 } }, { effectId: chorus, params: {} }] },
      { type: 'masterFx', chain: [{ effectId: comp, params: { threshold: -14, ratio: 3 } }] },
      { type: 'masterGain', gain: 0.9 },
      {
        type: 'events',
        events: [
          N(0.02, 0, 1, 110, 0.9),
          O(0.5, 0, 1),
          N(0.25, 1, 2, 440, 0.7),
          O(0.6, 1, 2),
          N(0.02, 2, 3, 55, 1),
          O(0.1, 2, 3),
          N(0.75, 3, 4, 330),
          O(1.1, 3, 4),
          N(0.75, 3, 5, 392),
          O(0.9, 3, 5),
        ],
      },
    ],
    // gains, pans, sends and parameters moved after the first block, so they glide
    timed: [
      [0.3, { type: 'channelGain', id: 0, gain: 0.2 }],
      [0.35, { type: 'channelPan', id: 0, pan: -0.8 }],
      [0.4, { type: 'send', channelId: 1, busId: 1, level: 0.1 }],
      [0.45, { type: 'masterGain', gain: 0.6 }],
      [0.5, { type: 'fxParam', channelId: 0, fxIndex: 0, name: 'drive', value: 5 }],
      [0.55, { type: 'busFxParam', busId: 1, fxIndex: 0, name: 'decay', value: 0.9 }],
      [0.6, { type: 'masterFxParam', fxIndex: 0, name: 'threshold', value: -24 }],
      [0.62, { type: 'fxParam', channelId: 0, fxIndex: 7, name: 'drive', value: 5 }],
      [0.65, { type: 'channelParam', id: 3, name: 'damp', value: 0.7 }],
      [0.7, { type: 'masterGain', gain: NaN }],
      // a send to a bus that does not exist yet glides only once the bus does
      [0.3, { type: 'send', channelId: 0, busId: 9, level: 0.9 }],
      [0.8, { type: 'createBus', id: 9, chain: [], returnLevel: 0.8 }],
    ],
  };

  rows.ramps = {
    seconds: 1.4,
    score: [
      { type: 'createChannel', id: 0, engineId: va, params: { cutoff: 600 }, seed: 'r0' },
      { type: 'createChannel', id: 1, engineId: va, params: {}, seed: 'r1' },
      {
        type: 'events',
        events: [
          N(0.0, 0, 1, 220),
          N(0.0, 1, 2, 330),
          RMP(0.05, 0, P.cutoff, 4000, 0.5),
          // retargets the first, from wherever it got to
          RMP(0.2, 0, P.cutoff, 300, 0.3),
          // shorter than a block
          RMP(0.1, 1, P.resonance, 0.8, 0.001),
          // no current value in the record: lands at once
          RMP(0.12, 1, P.cutoff, 2000, 0.2),
          // zero, infinite and absurd durations: all land at once
          RMP(0.3, 1, P.resonance, 0.2, 0),
          RMP(0.32, 1, P.resonance, 0.5, Infinity),
          RMP(0.34, 1, P.resonance, 0.3, 1e308),
          // a set cancels a ramp in flight
          RMP(0.6, 0, P.cutoff, 5000, 0.5),
          PR(0.8, 0, P.cutoff, 700),
          // a name no engine has
          RMP(0.6, 1, P.nothing, 1, 0.2),
          O(1.2, 0, 1),
          O(1.2, 1, 2),
        ],
      },
    ],
    timed: [[0.9, { type: 'channelParam', id: 1, name: 'resonance', value: 0.6 }]],
  };

  rows.steal = {
    seconds: 1.0,
    score: [
      { type: 'createChannel', id: 0, engineId: pluck, params: {}, seed: 's0', polyphony: 2 },
      { type: 'createChannel', id: 1, engineId: va, params: {}, seed: 's1', polyphony: 0 },
      {
        type: 'events',
        events: [
          N(0.0, 0, 1, 220),
          N(0.05, 0, 2, 247),
          N(0.1, 0, 3, 262),
          O(0.12, 0, 1),
          N(0.15, 0, 4, 294),
          O(0.2, 0, 99),
          N(0.25, 0, 5, 330),
          N(0.25, 0, 6, 349),
          N(0.25, 0, 7, 392),
          ALL(0.5, 0),
          N(0.6, 0, 8, 440),
          N(0.6, 1, 9, 440),
          // same time as the one before it: applied in the order given
          N(0.7, 0, 10, 494),
          O(0.7, 0, 10),
          // in the past by the time it lands
          N(-1, 0, 11, 523),
          // exactly on a block boundary
          N(256 / 44100, 0, 12, 587),
        ],
      },
    ],
  };

  rows.lifecycle = {
    seconds: 1.2,
    score: [
      { type: 'createChannel', id: 5, engineId: va, params: { cutoff: 1200 }, seed: 'l5' },
      { type: 'createChannel', id: 6, engineId: fm, params: {}, seed: 'l6' },
      { type: 'createChannel', id: 7, engineId: pluck, params: {}, seed: 'l7' },
      { type: 'channelGain', id: 6, gain: 0.4 },
      { type: 'createBus', id: 3, chain: [{ effectId: plate, params: { mix: 1 } }], returnLevel: 0.5 },
      { type: 'send', channelId: 6, busId: 3, level: 0.7 },
      { type: 'events', events: [N(0, 5, 1, 220), N(0, 6, 2, 440), N(0, 7, 3, 330), RMP(0.1, 5, P.cutoff, 300, 0.8)] },
    ],
    timed: [
      // replaced in place: keeps its slot in the mix order, and its ramp
      [0.2, { type: 'createChannel', id: 6, engineId: pluck, params: {}, seed: 'l6b' }],
      [0.2, { type: 'events', events: [N(0.21, 6, 4, 523)] }],
      // removed with a ramp running, then made again at the end of the order
      [0.3, { type: 'removeChannel', id: 5 }],
      [0.35, { type: 'createChannel', id: 5, engineId: va, params: {}, seed: 'l5b' }],
      [0.35, { type: 'events', events: [N(0.36, 5, 5, 262), N(0.9, 7, 6, 196)] }],
      // a bus replaced while it rings
      [0.5, { type: 'createBus', id: 3, chain: [{ effectId: delay, params: { mix: 1 } }], returnLevel: 0.4 }],
      [0.6, { type: 'panic' }],
      [0.7, { type: 'events', events: [N(0.72, 6, 7, 440), O(0.9, 6, 7)] }],
    ],
  };

  rows.tier3 = {
    seconds: 0.8,
    score: [
      { type: 'defOp', kind: 'engine', code: TIER3_ENGINE },
      { type: 'defOp', kind: 'effect', code: TIER3_EFFECT },
      { type: 'createChannel', id: 0, engineId: 'tier3-sine', params: { level: 0.5 }, seed: 't0' },
      { type: 'channelFx', id: 0, chain: [{ effectId: 'tier3-crush', params: { steps: 8 } }] },
      { type: 'events', events: [N(0, 0, 1, 220), N(0.1, 0, 2, 330), O(0.4, 0, 1), O(0.5, 0, 2)] },
    ],
    timed: [[0.2, { type: 'fxParam', channelId: 0, fxIndex: 0, name: 'steps', value: 3 }]],
  };

  /* a param the record holds as NaN is still an entry: a ramp on it claims a slot (audit) */
  rows.nanparam = {
    seconds: 0.6,
    score: [
      { type: 'createChannel', id: 0, engineId: va, params: { cutoff: NaN }, seed: 'n0' },
      { type: 'events', events: [N(0, 0, 1, 220), RMP(0.05, 0, P.cutoff, 3000, 0.3), O(0.5, 0, 1)] },
    ],
  };

  /* ids are whatever numbers the TypeScript Map keys on, fractions included (audit) */
  rows.ids = {
    seconds: 0.6,
    score: [
      { type: 'createChannel', id: 1, engineId: va, params: {}, seed: 'i1' },
      { type: 'createChannel', id: 1.5, engineId: pluck, params: {}, seed: 'i15' },
      { type: 'removeChannel', id: 2.5 },
      { type: 'channelGain', id: 1.5, gain: 0.4 },
      { type: 'events', events: [N(0, 1, 1, 220), N(0.1, 1.5, 2, 330), O(0.4, 1, 1)] },
    ],
    timed: [[0.2, { type: 'removeChannel', id: 1.5 }]],
  };

  /* more than 256 events, so the drained queue is compacted mid-render */
  const many = [];
  for (let i = 0; i < 600; i++) {
    const t = i * 0.0011;
    many.push(N(t, 0, i + 1, 200 + (i % 12) * 20, 0.3), O(t + 0.004, 0, i + 1));
  }
  rows.queue = {
    seconds: 0.8,
    score: [{ type: 'createChannel', id: 0, engineId: kick, params: {}, seed: 'q0' }, { type: 'events', events: many }],
  };

  rows.intern = internRow(va, pluck);
  return rows;
}

/*
 * internParam, as the facade sends it: Bellows.paramIndex binds a name to an index the first time
 * a param is named and posts the binding before any event that uses it. Bound in the setup and
 * mid-render; a name no engine has; an index never bound; one name at two indices; Param and
 * ParamRamp events on each. The indices are fresh for every render (build), because both kernels
 * mirror into this realm's one table and a binding the first render left would answer the
 * second's events before its own message arrived.
 */
let internBase = 1 << 20;
function internRow(engine, pluck) {
  return {
    seconds: 1.0,
    build() {
      const b = (internBase += 64);
      const I = (name, k) => ({ type: 'internParam', name, index: b + k });
      return {
        score: [
          { type: 'createChannel', id: 0, engineId: engine, params: { cutoff: 900 }, seed: 'in0' },
          { type: 'createChannel', id: 1, engineId: pluck, params: {}, seed: 'in1' },
          I('cutoff', 0),
          I('resonance', 1),
          I('noSuchParamAtAll', 2),
          I('damp', 3),
          {
            type: 'events',
            events: [
              N(0, 0, 1, 220),
              N(0.02, 0, 2, 277),
              N(0.05, 1, 3, 330),
              PR(0.1, 0, b + 0, 2400),
              RMP(0.15, 0, b + 1, 0.8, 0.2),
              PR(0.2, 0, b + 2, 5),
              PR(0.22, 1, b + 3, 0.8),
              // an index nothing bound: no name, so nothing moves
              PR(0.25, 0, b + 9, 100),
              RMP(0.27, 0, b + 9, 100, 0.1),
              N(0.3, 1, 4, 392),
              O(0.8, 0, 1),
              O(0.8, 0, 2),
            ],
          },
        ],
        timed: [
          // bound mid-render, then used by events sent after it
          [0.35, I('cutoff', 4)],
          [0.35, { type: 'events', events: [RMP(0.4, 0, b + 4, 300, 0.25)] }],
          // a second index for a name already bound: both resolve to it
          [0.5, I('resonance', 5)],
          [0.5, { type: 'events', events: [PR(0.55, 0, b + 5, 0.2), PR(0.6, 0, b + 1, 0.6), PR(0.62, 1, b + 3, 0.3), N(0.65, 1, 5, 440)] }],
        ],
      };
    },
  };
}

/*
 * internParam orders the facade never sends: an event queued before its index is bound, and an
 * index bound again to another name between an event's queueing and its time. KernelEngine reads
 * the name when the event plays (engine.ts, paramNameOf). Until 2026-12-10 the module's glue read
 * it when the event was pushed and these parted from the event's time (the descriptions below are
 * what differed); now each index has a name id of its own that is rebound with it (src/kernel.js,
 * indexId), and the rows are gated.
 */
const INTERN_EDGES = {
  'late param': 'a Param event queued at 0.1 s for 0.3 s, its index bound at 0.2 s: KernelEngine sets cutoff, the module drops it',
  'late ramp': 'the same with a ParamRamp',
  rebind: 'an index bound to cutoff when the event is queued and to resonance when it plays: KernelEngine sets resonance, the module cutoff',
  'rebind ramp': 'a ramp running on an index when it is bound to another name: KernelEngine follows the new name each block, the module the old',
};
function internEdgeRow(kind, engine) {
  return {
    seconds: 0.8,
    build() {
      const b = (internBase += 64);
      const I = (name) => ({ type: 'internParam', name, index: b });
      const ev = (...events) => ({ type: 'events', events });
      const timedFor = {
        'late param': [[0.1, ev(PR(0.3, 0, b, 3000))], [0.2, I('cutoff')]],
        'late ramp': [[0.1, ev(RMP(0.3, 0, b, 3000, 0.2))], [0.2, I('cutoff')]],
        rebind: [[0.05, I('cutoff')], [0.1, ev(PR(0.3, 0, b, 0.9))], [0.2, I('resonance')]],
        'rebind ramp': [[0.05, I('cutoff')], [0.1, ev(RMP(0.15, 0, b, 300, 0.4))], [0.25, I('resonance')]],
      };
      return {
        score: [{ type: 'createChannel', id: 0, engineId: engine, params: { cutoff: 900 }, seed: 'edge' }, ev(N(0, 0, 1, 220))],
        timed: timedFor[kind],
      };
    },
  };
}

/* ---------------- native rows ---------------- */

function nativeRows() {
  const rows = {};
  const sr = 44100;
  rows.banks = {
    seconds: 1.0,
    kernel: { resolveBankEngine: bankEngineResolver },
    score: [
      {
        type: 'registerBank',
        bankId: 'b',
        zones: [
          { data: sine(8000, 220, sr), sampleRate: sr, rootKey: 57, keyLo: 0, keyHi: 63, velLo: 0, velHi: 127, loopMode: 'none' },
          {
            data: sine(4000, 440, sr),
            dataR: sine(4000, 445, sr),
            sampleRate: sr,
            rootKey: 69,
            keyLo: 64,
            keyHi: 127,
            velLo: 0,
            velHi: 127,
            loopStart: 1000,
            loopEnd: 3000,
            loopMode: 'loop',
          },
        ],
      },
      { type: 'registerGrain', bankId: 'g', data: sine(20000, 330, sr), sampleRate: sr },
      { type: 'createChannel', id: 0, engineId: 'sampler:b', params: {}, seed: 'b0' },
      { type: 'createChannel', id: 1, engineId: 'granular:g', params: {}, seed: 'g0' },
      { type: 'events', events: [N(0, 0, 1, 220), N(0.1, 0, 2, 523), O(0.6, 0, 1), O(0.7, 0, 2), N(0, 1, 3, 330), O(0.5, 1, 3)] },
    ],
  };


  /* two channels on one bank share its round-robin counter; the bank registered again mid-render
   * gives a new bank to channels made after, and the old channel keeps the old one */
  const rr = (hz) => ({ data: sine(6000, hz, sr), sampleRate: sr, rootKey: 60, keyLo: 0, keyHi: 127, velLo: 0, velHi: 127, loopMode: 'none', roundRobinGroup: 1 });
  rows.roundrobin = {
    seconds: 1.0,
    kernel: { resolveBankEngine: bankEngineResolver },
    score: [
      { type: 'registerBank', bankId: 'rr', zones: [{ ...rr(220), seqPosition: 1 }, { ...rr(330), seqPosition: 2 }, { ...rr(440), seqPosition: 3 }] },
      { type: 'createChannel', id: 0, engineId: 'sampler:rr', params: {}, seed: 'rr0' },
      { type: 'createChannel', id: 1, engineId: 'sampler:rr', params: {}, seed: 'rr1' },
      { type: 'events', events: [N(0, 0, 1, 262), N(0.1, 1, 2, 262), N(0.2, 0, 3, 262), N(0.3, 1, 4, 262)] },
    ],
    timed: [
      [0.4, { type: 'registerBank', bankId: 'rr', zones: [rr(550)] }],
      [0.4, { type: 'createChannel', id: 2, engineId: 'sampler:rr', params: {}, seed: 'rr2' }],
      [0.4, { type: 'events', events: [N(0.45, 0, 5, 262), N(0.5, 2, 6, 262), N(0.55, 1, 7, 262)] }],
    ],
  };
  rows.golden = {
    seconds: 1.6,
    score: [
      { type: 'createChannel', id: 0, engineId: 'va', params: { cutoff: 900, resonance: 0.4 }, seed: 'g0' },
      { type: 'createChannel', id: 1, engineId: 'fm', params: {}, seed: 'g1' },
      { type: 'createChannel', id: 2, engineId: 'kick', params: {}, seed: 'g2' },
      { type: 'createChannel', id: 3, engineId: 'pluck', params: {}, seed: 'g3' },
      { type: 'channelGain', id: 0, gain: 0.7 },
      { type: 'channelGain', id: 1, gain: 0.5 },
      { type: 'channelGain', id: 2, gain: 0.9 },
      { type: 'channelGain', id: 3, gain: 0.6 },
      { type: 'channelPan', id: 1, pan: 0.4 },
      { type: 'channelPan', id: 3, pan: -0.3 },
      { type: 'createBus', id: 1, chain: [{ effectId: 'fdn', params: { decay: 1.4, mix: 1 } }], returnLevel: 0.35 },
      { type: 'send', channelId: 1, busId: 1, level: 0.5 },
      { type: 'send', channelId: 3, busId: 1, level: 0.6 },
      { type: 'channelFx', id: 0, chain: [{ effectId: 'saturator', params: { drive: 2 } }] },
      { type: 'masterFx', chain: [{ effectId: 'compressor', params: { threshold: -14, ratio: 3 } }] },
      { type: 'masterGain', gain: 0.9 },
      {
        type: 'events',
        events: [N(0.02, 0, 1, 110, 0.9), O(0.5, 0, 1), N(0.25, 1, 2, 440, 0.7), O(0.6, 1, 2), N(0.02, 2, 3, 55, 1), O(0.1, 2, 3), N(0.75, 3, 4, 330), O(1.1, 3, 4)],
      },
    ],
  };

  /* every engine the module carries, each on its own channel with a chord, and every effect it
   * carries on one of them, a bus or the master, with ramps and live changes */
  const chainable = effectIds.filter((id) => !['plate', 'delay', 'limiter', 'eq'].includes(id));
  const score = [];
  const events = [];
  engineIds.forEach((id, ch) => {
    score.push({ type: 'createChannel', id: ch, engineId: id, params: {}, seed: 'all' + ch });
    score.push({ type: 'channelGain', id: ch, gain: 0.25 });
    score.push({ type: 'channelPan', id: ch, pan: ((ch % 5) - 2) / 2 });
    const fx = chainable[ch % chainable.length];
    if (fx) score.push({ type: 'channelFx', id: ch, chain: [{ effectId: fx, params: {} }] });
    score.push({ type: 'send', channelId: ch, busId: ch % 2, level: 0.3 });
    const t = (ch % 7) * 0.05;
    events.push(N(t, ch, 1, 196), N(t + 0.02, ch, 2, 247), O(t + 0.5, ch, 1), O(t + 0.6, ch, 2));
  });
  score.push({ type: 'createBus', id: 0, chain: [{ effectId: 'plate', params: { mix: 1 } }], returnLevel: 0.3 });
  score.push({ type: 'createBus', id: 1, chain: [{ effectId: 'delay', params: { mix: 1, feedback: 0.4 } }], returnLevel: 0.3 });
  score.push({ type: 'masterFx', chain: [{ effectId: 'eq', params: { b2gain: 3 } }, { effectId: 'limiter', params: { ceiling: -3 } }] });
  events.push(RMP(0.1, 0, P.cutoff, 300, 0.4), PR(0.3, 3, P.decay, 0.2));
  score.push({ type: 'events', events });
  rows.everything = {
    seconds: 1.2,
    libm: {
      gate: 1e-8,
      fns: ['pow'],
      why: "harmonic's f0 is a Math.pow per sample, whose last bit V8 and musl differ on, and the fdn after it carries one",
    },
    score,
    timed: [
      [0.4, { type: 'channelGain', id: 2, gain: 0.6 }],
      [0.45, { type: 'busFxParam', busId: 0, fxIndex: 0, name: 'decay', value: 0.8 }],
    ],
  };

  /* the module's own voice pool: allocation, stealing (oldest released first, then oldest held),
   * note off by id, all notes off and a pool of none, on the pluck, which is exact, so a wrong
   * voice taken shows */
  rows.steal = {
    seconds: 1.0,
    score: [
      { type: 'createChannel', id: 0, engineId: 'pluck', params: { decay: 4 }, seed: 'ns0', polyphony: 2 },
      { type: 'createChannel', id: 1, engineId: 'va', params: {}, seed: 'ns1', polyphony: 0 },
      {
        type: 'events',
        events: [
          N(0.0, 0, 1, 220),
          N(0.05, 0, 2, 247),
          N(0.1, 0, 3, 262),
          O(0.12, 0, 3),
          N(0.15, 0, 4, 294),
          N(0.2, 0, 5, 330),
          O(0.22, 0, 99),
          O(0.25, 0, 4),
          // two released and ringing: the older one goes
          O(0.27, 0, 5),
          N(0.3, 0, 6, 349),
          N(0.3, 0, 7, 392),
          ALL(0.5, 0),
          N(0.6, 0, 8, 440),
          N(0.6, 1, 9, 440),
          N(0.7, 0, 10, 494),
          O(0.7, 0, 10),
        ],
      },
    ],
  };

  /* seeds the module cannot hash as the TypeScript does play their engine in JavaScript, and a
   * Latin-1 one it can, natively (audit: these used to give other random streams) */
  rows.seeds = {
    seconds: 0.5,
    foreign: true,
    why: 'the odd seeds play in JavaScript',
    score: [
      { type: 'createChannel', id: 0, engineId: 'noise', params: {}, seed: 'caf\u00e9 \u266b' },
      { type: 'createChannel', id: 1, engineId: 'noise', params: {}, seed: 'x'.repeat(700) },
      { type: 'createChannel', id: 2, engineId: 'snare', params: {}, seed: 'na\u00efve \u00e5' },
      { type: 'events', events: [N(0, 0, 1, 220), N(0, 1, 2, 220), N(0.05, 2, 3, 200), O(0.3, 0, 1), O(0.3, 1, 2)] },
    ],
  };

  /* the path check's score: module units and a tier 3 def, nothing registered on this thread only */
  rows.path = {
    seconds: 0.8,
    score: [
      { type: 'defOp', kind: 'engine', code: TIER3_ENGINE },
      { type: 'createChannel', id: 0, engineId: 'va', params: { cutoff: 1500 }, seed: 'p0' },
      { type: 'createChannel', id: 1, engineId: 'tier3-sine', params: {}, seed: 'p1' },
      { type: 'createChannel', id: 2, engineId: 'pluck', params: {}, seed: 'p2' },
      { type: 'channelFx', id: 1, chain: [{ effectId: 'saturator', params: { drive: 3 } }] },
      { type: 'createBus', id: 0, chain: [{ effectId: 'fdn', params: { mix: 1 } }], returnLevel: 0.4 },
      { type: 'send', channelId: 2, busId: 0, level: 0.5 },
      { type: 'events', events: [N(0, 0, 1, 220), N(0.05, 1, 2, 330), N(0.1, 2, 3, 440), O(0.4, 0, 1), O(0.5, 1, 2)] },
    ],
  };

  /* fx params that are not finite: the kernel hands every number to the effect, as KernelEngine
   * does, and the effect clamps it as its setParam does (a NaN lands on the low end) */
  rows.fxnonfinite = {
    seconds: 0.8,
    score: [
      { type: 'createChannel', id: 0, engineId: 'va', params: { cutoff: 2000 }, seed: 'f0' },
      {
        type: 'channelFx',
        id: 0,
        chain: [
          { effectId: 'delay', params: { timeL: 0.05, timeR: 0.08, feedback: 0.5, mix: 0.4 } },
          { effectId: 'eq', params: { b2gain: 6, b2q: 2 } },
          { effectId: 'saturator', params: { drive: 2 } },
        ],
      },
      { type: 'events', events: [N(0, 0, 1, 220), N(0.1, 0, 2, 330), O(0.6, 0, 1), O(0.7, 0, 2)] },
    ],
    timed: [
      [0.2, { type: 'fxParam', channelId: 0, fxIndex: 0, name: 'timeR', value: NaN }],
      [0.25, { type: 'fxParam', channelId: 0, fxIndex: 0, name: 'feedback', value: Infinity }],
      [0.3, { type: 'fxParam', channelId: 0, fxIndex: 1, name: 'b2freq', value: -Infinity }],
      [0.35, { type: 'fxParam', channelId: 0, fxIndex: 1, name: 'b2gain', value: NaN }],
      [0.4, { type: 'fxParam', channelId: 0, fxIndex: 0, name: 'mix', value: NaN }],
    ],
  };

  /* creation params that are not finite: dropped, so each engine takes its default, as the
   * TypeScript pool does (core/voicepool.ts); a NaN polDetune is no second polarization */
  rows.createnonfinite = {
    seconds: 0.6,
    score: [
      { type: 'createChannel', id: 0, engineId: 'va', params: { cutoff: NaN, resonance: Infinity, detune: -Infinity }, seed: 'c0' },
      { type: 'createChannel', id: 1, engineId: 'string', params: { polDetune: NaN, damp: NaN }, seed: 'c1' },
      { type: 'createChannel', id: 2, engineId: 'fm', params: { ops: NaN }, seed: 'c2' },
      { type: 'events', events: [N(0, 0, 1, 220), N(0, 1, 2, 196), N(0, 2, 3, 330), O(0.4, 0, 1), O(0.4, 1, 2), O(0.4, 2, 3)] },
    ],
  };

  /* units in the module and foreign units in one render */
  rows.mixed = {
    seconds: 0.8,
    score: [
      { type: 'defOp', kind: 'engine', code: TIER3_ENGINE },
      { type: 'createChannel', id: 0, engineId: 'va', params: { cutoff: 1500 }, seed: 'm0' },
      { type: 'createChannel', id: 1, engineId: 'tier3-sine', params: {}, seed: 'm1' },
      { type: 'createChannel', id: 2, engineId: 'js-pluck', params: {}, seed: 'm2' },
      { type: 'channelFx', id: 1, chain: [{ effectId: 'saturator', params: { drive: 3 } }, { effectId: 'js-plate', params: { mix: 0.3 } }] },
      { type: 'events', events: [N(0, 0, 1, 220), N(0.05, 1, 2, 330), N(0.1, 2, 3, 440), O(0.4, 0, 1), O(0.5, 1, 2)] },
    ],
  };

  /* internParam on the module's own units, so the bound names reach its param tables */
  rows.intern = internRow('va', 'pluck');
  return rows;
}

/* ---------------- direct inputs and outputs ---------------- */

/* A kernel to drive block by block with KernelIO, which renderOffline never passes: the instance a
 * one-block render built (KernelEngine, or the module's by name). Both get the same silent block. */
function kernelFor(sr, kernelName) {
  let k;
  renderOffline([], { seconds: 128 / sr, sampleRate: sr, kernelName, onBlock: (e) => (k = e) });
  return k;
}

/* The io for block b: how many outputs and of what width, which inputs, and blocks with none. */
function ioShape(b) {
  if (b >= 60 && b < 66) return null; // no io: routed channels in the master, inputs silent
  if (b >= 90 && b < 100) return { outs: [2, 1], ins: [2] }; // fewer outputs than before
  if (b >= 140) return { outs: [2, 1, 0, 3, 2, 2, 1], ins: [2, 1, 2] }; // more than ever: the module grows
  return { outs: [2, 1, 0, 3], ins: [2, 1] };
}

function ioRow() {
  const va = jsEngine('va');
  const pluck = jsEngine('pluck');
  const sat = jsEffect('saturator');
  const chorus = jsEffect('chorus');
  const plate = jsEffect('plate');
  const setup = [
    { type: 'createBus', id: 0, chain: [{ effectId: plate, params: { mix: 1, decay: 0.5 } }], returnLevel: 0.4 },
    { type: 'createChannel', id: 0, engineId: pluck, params: { decay: 2 }, seed: 'io0' },
    { type: 'channelFx', id: 0, chain: [{ effectId: sat, params: { drive: 2 } }] },
    { type: 'send', channelId: 0, busId: 0, level: 0.5 },
    { type: 'channelOutput', id: 0, output: 1 },
    { type: 'createChannel', id: 1, engineId: va, params: { cutoff: 900 }, seed: 'io1' },
    { type: 'channelOutput', id: 1, output: 2 },
    { type: 'createChannel', id: 2, engineId: va, params: {}, seed: 'io2' },
    { type: 'channelOutput', id: 2, output: 3 }, // an output with no channels: the master
    { type: 'createChannel', id: 3, engineId: pluck, params: {}, seed: 'io3' },
    { type: 'channelOutput', id: 3, output: 9 }, // past the host's outputs: the master
    { type: 'createChannel', id: 4, engineId: va, params: { cutoff: 2000 }, seed: 'io4' },
    { type: 'channelOutput', id: 4, output: 4 }, // three channels: the third is zeros
    { type: 'createInputChannel', id: 10, input: 1 },
    { type: 'channelFx', id: 10, chain: [{ effectId: chorus, params: { mix: 0.5 } }] },
    { type: 'channelGain', id: 10, gain: 0.7 },
    { type: 'channelPan', id: 10, pan: -0.5 },
    { type: 'createInputChannel', id: 11, input: 2 }, // a mono input feeds both sides
    { type: 'send', channelId: 11, busId: 0, level: 0.3 },
    { type: 'createInputChannel', id: 12, input: 3 }, // not connected until the io grows
    { type: 'channelOutput', id: 12, output: 5 },
    { type: 'createInputChannel', id: 13, input: 0 }, // ignored
    { type: 'channelOutput', id: 13, output: 1 }, // no such channel
    {
      type: 'events',
      events: [
        N(0.01, 0, 1, 220), N(0.03, 1, 2, 330), N(0.05, 2, 3, 262), N(0.07, 3, 4, 392), N(0.09, 4, 5, 165),
        N(0.1, 10, 6, 440), PR(0.12, 10, P.cutoff, 300), RMP(0.13, 11, P.decay, 0.1, 0.2), ALL(0.2, 10),
        // an input has no params: this ramp must not start, or it holds a slot and drives the engine that replaces id 10
        RMP(0.14, 10, P.cutoff, 8000, 0.6),
        O(0.5, 0, 1), O(0.55, 1, 2), N(0.6, 0, 7, 247), N(0.62, 1, 8, 294), O(0.9, 0, 7),
      ],
    },
  ];
  const timedMsgs = [
    [0.15, { type: 'channelOutput', id: 10, output: 1 }],
    [0.25, { type: 'channelGain', id: 0, gain: 0.4 }],
    [0.3, { type: 'channelOutput', id: 1, output: 0 }],
    [0.35, { type: 'createChannel', id: 0, engineId: pluck, params: { decay: 1 }, seed: 'io0b' }], // replaced in place: back in the master
    [0.38, { type: 'channelOutput', id: 2, output: NaN }],
    [0.4, { type: 'removeChannel', id: 4 }],
    [0.42, { type: 'createInputChannel', id: 3, input: 1 }], // an engine channel replaced by an input
    [0.44, { type: 'channelOutput', id: 3, output: 2.7 }],
    [0.46, { type: 'channelOutput', id: 11, output: Infinity }],
    [0.48, { type: 'channelOutput', id: 10, output: -3 }],
    [0.5, { type: 'createChannel', id: 12, engineId: va, params: {}, seed: 'io12' }], // an input replaced by an engine
    [0.52, { type: 'channelOutput', id: 12, output: 6 }],
    [0.54, { type: 'createChannel', id: 10, engineId: va, params: { cutoff: 600 }, seed: 'io10' }], // an input replaced by an engine mid-ramp
    [0.56, { type: 'events', events: [N(0.56, 10, 9, 196)] }],
    [0.7, { type: 'panic' }],
  ];
  return { setup, timedMsgs, seconds: 1.0 };
}

/* Every array the host would see, block after block, in one Float32Array. */
function renderIO(row, sr, kernelName) {
  const k = kernelFor(sr, kernelName);
  for (const m of row.setup) k.apply(m);
  const N = 128;
  const blocks = Math.ceil((row.seconds * sr) / N);
  const done = new Set();
  const outL = new Float32Array(N);
  const outR = new Float32Array(N);
  const rec = [];
  for (let b = 0; b < blocks; b++) {
    const t = ((b + 1) * N) / sr;
    row.timedMsgs.forEach(([at, msg], i) => {
      if (!done.has(i) && t + 1e-9 >= at) {
        k.apply(msg);
        done.add(i);
      }
    });
    const shape = ioShape(b);
    let io;
    if (shape) {
      // outputs[0] is the master pair, which the kernel never touches; the rest start as garbage
      const outputs = [[new Float32Array(N), new Float32Array(N)]];
      for (const w of shape.outs) outputs.push(Array.from({ length: w }, () => new Float32Array(N).fill(0.123)));
      const inputs = shape.ins.map((w, j) =>
        Array.from({ length: w }, (_, c) => {
          const a = new Float32Array(N);
          for (let i = 0; i < N; i++) a[i] = 0.3 * Math.sin((2 * Math.PI * (300 + 110 * j + 50 * c) * (b * N + i)) / sr);
          return a;
        }),
      );
      io = { outputs, inputs };
    }
    k.process(outL, outR, io);
    rec.push(outL.slice(), outR.slice());
    if (io) for (let o = 1; o < io.outputs.length; o++) for (const ch of io.outputs[o]) rec.push(ch.slice());
  }
  const total = rec.reduce((n, a) => n + a.length, 0);
  const flat = new Float32Array(total);
  let at = 0;
  for (const a of rec) {
    flat.set(a, at);
    at += a.length;
  }
  flat.kernel = k;
  return flat;
}

/* ---------------- run ---------------- */

/* The render, the kernel that made it, and how many TypeScript units it made (see tsMade). A row
 * with build() makes its score afresh for every render. */
function render(row, sr, kernelName) {
  const r = row.build ? row.build() : row;
  const resolve = row.kernel?.resolveBankEngine;
  const kernel = resolve ? { ...row.kernel, resolveBankEngine: (...args) => (tsMade.n++, resolve(...args)) } : row.kernel;
  const tick = r.timed ? timed(r.timed) : undefined;
  let k = null;
  takeMade();
  const out = renderOffline(r.score, {
    seconds: row.seconds,
    sampleRate: sr,
    kernel,
    kernelName,
    onBlock(engine, t) {
      k = engine;
      if (tick) tick(engine, t);
    },
  });
  out.kernel = k;
  out.made = takeMade();
  return out;
}

/* Why a render by the module's kernel is not what the row means to measure, or '' when it is. */
function fellBack(wk, row) {
  if (!isModuleKernel(wk.kernel)) return 'KernelEngine played in place of the module kernel';
  if (row?.foreign) return wk.made > 0 ? '' : 'the odd seeds did not play in JavaScript';
  if (row && wk.made > 0) return `${wk.made} TypeScript units made in place of the module's`;
  return '';
}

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

const pick = (name) => !ONLY.length || ONLY.includes(name);
const e2 = (x) => x.toExponential(1);
let failed = 0;
let count = 0;

process.stdout.write('the module kernel against KernelEngine, bit for bit, foreign units only\n\n');
for (const [name, row] of Object.entries(exactRows())) {
  if (!pick(name)) continue;
  for (const sr of [44100, 48000]) {
    count++;
    const ts = render(row, sr);
    const wk = render(row, sr, KERNEL_NAME);
    const c = compare(ts, wk);
    const fell = fellBack(wk, null);
    if (!c.same || fell) failed++;
    process.stdout.write(`  ${(name + ' @' + sr).padEnd(20)} ${c.same ? 'identical' : 'DIFFERENT ' + e2(c.rel)}   rms ${e2(c.rms)}${fell ? '   FAIL: ' + fell : ''}\n`);
  }
}

if (pick('io')) {
  const row = ioRow();
  for (const sr of [44100, 48000]) {
    count++;
    const a = renderIO(row, sr);
    const b = renderIO(row, sr, KERNEL_NAME);
    const c = compare({ left: a, right: a.subarray(0, 0) }, { left: b, right: b.subarray(0, 0) });
    const fell = isModuleKernel(b.kernel) ? '' : 'KernelEngine played in place of the module kernel';
    if (!c.same || fell) failed++;
    process.stdout.write(
      `  ${('io @' + sr).padEnd(20)} ${c.same ? 'identical' : 'DIFFERENT ' + e2(c.rel)}   rms ${e2(c.rms)}   every direct output, block by block${fell ? '   FAIL: ' + fell : ''}\n`,
    );
  }
}

process.stdout.write("\nthe module kernel and its units against KernelEngine, rel RMS of the difference ('same': every sample identical)\n\n");
const RATES = [44100, 48000, 96000];
const cell = (f) => (f.same ? 'same' : e2(f.rel));
for (const [name, row] of Object.entries(nativeRows())) {
  if (EXACT || !pick(name)) continue;
  const pair = (sr) => {
    const wk = render(row, sr, KERNEL_NAME);
    return { ...compare(render(row, sr), wk), fell: fellBack(wk, row) };
  };
  const figs = RATES.map(pair);
  const worst = Math.max(...figs.map((f) => f.rel));
  const musl = row.libm ? await withMusl(() => RATES.map(pair), row.libm.fns) : null;
  const fell = [...figs, ...(musl ?? [])].find((f) => f.fell)?.fell;
  count++;
  const bad = (row.libm ? !(worst <= row.libm.gate) || !musl.every((f) => f.same) : !figs.every((f) => f.same)) || !!fell;
  if (bad) failed++;
  const gate = row.libm ? e2(row.libm.gate) : 'same';
  process.stdout.write(
    `  ${name.padEnd(20)} ${figs.map((f) => cell(f).padStart(8)).join('')}  gate ${gate.padStart(7)}${bad ? '  FAIL' : ''}${fell ? ': ' + fell : ''}   rms ${e2(figs[0].rms)}` +
      `${musl ? `   with musl ${row.libm.fns.join(', ')}: ${musl.map(cell).join(' ')}` : ''}${row.libm ? '   ' + row.libm.why : row.why ? '   ' + row.why : ''}\n`,
  );
}

if (!ONLY.length && !EXACT) {
  process.stdout.write('\nthe worklet script against the calling thread, bit for bit\n\n');
  const row = nativeRows().path;
  const sr = 48000;
  const a = render(row, sr, KERNEL_NAME);
  const b = renderWorkletInProcess(row.score, { frames: Math.ceil(row.seconds * sr), sampleRate: sr, plugins: [plugin], kernel: KERNEL_NAME });
  const c = compare(a, b);
  count++;
  if (!c.same) failed++;
  process.stdout.write(`  path @48000          ${c.same ? 'identical' : 'DIFFERENT ' + e2(c.rel)}\n`);
}

/* Above the module's top rate (bw_max_rate) its kernel declines, so the render is KernelEngine's
 * own: the native rows at twice 192 kHz, bit for bit. */
if (!EXACT && pick('above')) {
  process.stdout.write('\nabove the module\'s rate the kernel is KernelEngine, bit for bit\n\n');
  const sr = 384000;
  for (const name of ['everything', 'steal', 'mixed']) {
    const row = nativeRows()[name];
    const wk = render(row, sr, KERNEL_NAME);
    const c = compare(render(row, sr), wk);
    /* here the module must have declined */
    const declined = !isModuleKernel(wk.kernel);
    count++;
    if (!c.same || !declined) failed++;
    process.stdout.write(
      `  ${(name + ' @' + sr).padEnd(20)} ${c.same ? 'identical' : 'DIFFERENT ' + e2(c.rel)}   rms ${e2(c.rms)}${declined ? '' : '   FAIL: the module kernel ran above its rate'}\n`,
    );
  }
}

/* INTERN_EDGES, on a foreign engine and on the module's own. */
if (!ONLY.length || pick('intern-edges')) {
  process.stdout.write('\ninternParam orders the facade never sends, bit for bit\n\n');
  const sr = 48000;
  const foreign = jsEngine('va');
  for (const [kind, what] of Object.entries(INTERN_EDGES)) {
    for (const engine of [foreign, 'va']) {
      const row = internEdgeRow(kind, engine);
      const a = render(row, sr);
      const b = render(row, sr, KERNEL_NAME);
      let n = 0;
      let first = -1;
      for (const ch of ['left', 'right']) {
        for (let i = 0; i < a[ch].length; i++) {
          if (Object.is(a[ch][i], b[ch][i])) continue;
          n++;
          if (first < 0 || i < first) first = i;
        }
      }
      const label = `${kind} (${engine === 'va' ? 'module va' : 'foreign va'})`;
      count++;
      if (n) failed++;
      process.stdout.write(
        `  ${label.padEnd(26)} ${n ? `DIFFERENT: ${n} samples from ${(first / sr).toFixed(3)} s, as before the fix: ${what}` : 'identical'}\n`,
      );
    }
  }
}

process.stdout.write(`\n${failed ? 'FAILED' : 'ok'}: ${count - failed} of ${count}\n`);
if (failed && !REPORT) process.exit(1);
