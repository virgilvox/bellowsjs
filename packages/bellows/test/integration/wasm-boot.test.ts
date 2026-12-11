/*
 * Bellows.boot() plays the WebAssembly module by default (src/kernel/wasm.ts, docs/CONSOLIDATION.md
 * phase 4) and the TypeScript wherever the module cannot load, without the page asking. These check
 * the choice and its fallbacks with the fake context, and that b.render() through the module plays
 * the TypeScript's samples: identical with the TypeScript's transcendentals on the module's musl,
 * within the libms' last bits on V8's own.
 *
 * The module is dist/bellows.wasm, which `npm run build` writes where clang and rust-lld are
 * installed (scripts/postbuild.mjs). Without it the module rows skip; CI's wasm job builds it and sets
 * BELLOWS_REQUIRE_WASM so they cannot.
 */

import { describe, it, expect, beforeAll, beforeEach, afterEach, vi } from 'vitest';
import { existsSync, readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { Bellows } from '../../src/bellows';
import { registerBuiltins } from '../../src/register';
import { renderWorkletInProcess } from '../../src/kernel/offline-context';
import { WASM_ABI_VERSION, WASM_MANIFEST_HASH } from '../../src/kernel/wasm-kernel.gen';
import type { KernelMessage } from '../../src/kernel/messages';
import type { EngineDef } from '../../src/types';
import { FakeAudioContext, FakeWorkletNode, installFakeAudio } from './fake-context';

const MODULE_PATH = fileURLToPath(new URL('../../dist/bellows.wasm', import.meta.url));

/* the module beside the bundle, if it is the build the glue drives */
function moduleBytes(): Uint8Array | null {
  if (!existsSync(MODULE_PATH)) return null;
  try {
    const bytes = new Uint8Array(readFileSync(MODULE_PATH));
    const mod = new WebAssembly.Module(bytes);
    const stubs = { env: Object.fromEntries(WebAssembly.Module.imports(mod).map((i) => [i.name, () => {}])) };
    const ex = new WebAssembly.Instance(mod, stubs).exports as Record<string, () => number>;
    if (!ex.bw_manifest_hash || ex.bw_manifest_hash() >>> 0 !== WASM_MANIFEST_HASH || ex.bw_abi_version() !== WASM_ABI_VERSION) return null;
    return bytes;
  } catch {
    /* a module another test's build is still writing */
    return null;
  }
}
const BYTES = moduleBytes();
if (!BYTES && process.env.BELLOWS_REQUIRE_WASM) throw new Error('dist/bellows.wasm is missing or from another build; run npm run build');

/* A module that answers the build check wrongly: two exports, bw_manifest_hash and bw_abi_version, returning 0. */
function strangerModule(): WebAssembly.Module {
  const name = (s: string) => [s.length, ...[...s].map((c) => c.charCodeAt(0))];
  const section = (id: number, body: number[]) => [id, body.length, ...body];
  const exports = [2, ...name('bw_manifest_hash'), 0, 0, ...name('bw_abi_version'), 0, 1];
  const body = [4, 0, 0x41, 0, 0x0b];
  const bytes = [
    0x00, 0x61, 0x73, 0x6d, 1, 0, 0, 0,
    ...section(1, [1, 0x60, 0, 1, 0x7f]),
    ...section(3, [2, 0, 0]),
    ...section(7, exports),
    ...section(10, [2, ...body, ...body]),
  ];
  return new WebAssembly.Module(new Uint8Array(bytes));
}

/* the fake node, keeping what the facade handed the processor */
class RecordingNode extends FakeWorkletNode {
  static last: { processorOptions?: Record<string, unknown> } | undefined;
  static refuseModule = false;
  constructor(ctx: unknown, name: string, opts?: { processorOptions?: Record<string, unknown> }) {
    if (RecordingNode.refuseModule && opts?.processorOptions?.wasm) {
      throw new DOMException('WebAssembly.Module could not be cloned', 'DataCloneError');
    }
    super(ctx, name, opts);
    RecordingNode.last = opts;
  }
}

const savedFetch = globalThis.fetch;
const live: Bellows[] = [];
async function boot(opts: Parameters<typeof Bellows.boot>[0] = {}): Promise<Bellows> {
  const b = await Bellows.boot({ seed: 'wasm-boot', context: new FakeAudioContext() as unknown as AudioContext, ...opts });
  live.push(b);
  return b;
}

/* a short piece: two module engines, an effect, a bus, and a custom JavaScript engine the module lacks */
const ping: EngineDef = {
  id: 'ping',
  label: 'Ping',
  params: [],
  createVoice(sampleRate: number) {
    let phase = 0;
    let amp = 0;
    let hz = 440;
    return {
      noteOn(freq: number, vel: number) {
        hz = freq;
        amp = vel * 0.3;
      },
      noteOff() {
        amp = 0;
      },
      get active() {
        return amp > 0;
      },
      setParam() {},
      process(l: Float32Array, r: Float32Array, from: number, to: number) {
        for (let i = from; i < to; i++) {
          const y = amp * (phase < 0.5 ? 1 : -1);
          phase += hz / sampleRate;
          if (phase >= 1) phase -= 1;
          l[i] += y;
          r[i] += y;
        }
      },
    };
  },
};

function piece(b: Bellows): void {
  const lead = b.voice('va', { cutoff: 2000 });
  lead.fx('saturator');
  const bass = b.voice('pluck');
  b.defEngine(ping);
  const custom = b.voice('ping');
  const room = b.bus(['plate']);
  lead.send(room, 0.3);
  const melody = b.rng('melody');
  b.clock.at('8n', (t, step) => {
    lead.note(60 + melody.int(12), { at: t, dur: '16n' });
    if (step % 4 === 0) bass.note(36, { at: t, dur: '8n' });
    if (step % 8 === 2) custom.note(72, { at: t, dur: '16n' });
  });
}

function rel(a: { left: Float32Array; right: Float32Array }, b: { left: Float32Array; right: Float32Array }): number {
  let d = 0;
  let m = 0;
  for (const ch of ['left', 'right'] as const) {
    for (let i = 0; i < a[ch].length; i++) {
      d = Math.max(d, Math.abs(a[ch][i] - b[ch][i]));
      m = Math.max(m, Math.abs(a[ch][i]));
    }
  }
  return m > 0 ? d / m : d;
}

beforeAll(() => registerBuiltins());
beforeEach(() => {
  installFakeAudio();
  (globalThis as Record<string, unknown>).AudioWorkletNode = RecordingNode;
  RecordingNode.last = undefined;
  RecordingNode.refuseModule = false;
});
afterEach(async () => {
  vi.restoreAllMocks();
  globalThis.fetch = savedFetch;
  for (const b of live.splice(0)) await b.dispose();
});

describe('Bellows.boot() chooses what computes the sound', () => {
  it("dsp 'js' plays the TypeScript and never fetches the module", async () => {
    let fetched = 0;
    globalThis.fetch = (async () => {
      fetched++;
      throw new Error('no network here');
    }) as typeof fetch;
    const warn = vi.spyOn(console, 'warn').mockImplementation(() => {});
    const b = await boot({ dsp: 'js' });
    expect(b.dsp).toBe('js');
    expect(fetched).toBe(0);
    // asked for, so nothing to explain
    expect(warn).not.toHaveBeenCalled();
    expect(b.kernelErrors).toEqual([]);
    expect(RecordingNode.last?.processorOptions?.wasm).toBeUndefined();
  });

  it('by default falls back to the TypeScript when the module does not load, and says why', async () => {
    globalThis.fetch = (async () => new Response('not here', { status: 404 })) as typeof fetch;
    const warn = vi.spyOn(console, 'warn').mockImplementation(() => {});
    const b = await boot();
    expect(b.dsp).toBe('js');
    expect(RecordingNode.last?.processorOptions?.wasm).toBeUndefined();
    expect(warn).toHaveBeenCalledTimes(1);
    expect(String(warn.mock.calls[0].join(' '))).toMatch(/did not load \(.*404.*\), so the TypeScript kernel plays/);
    expect(b.kernelErrors.join('\n')).toMatch(/did not load/);
  });

  it("dsp 'wasm' rejects when the module does not load", async () => {
    globalThis.fetch = (async () => new Response('not here', { status: 404 })) as typeof fetch;
    await expect(boot({ dsp: 'wasm' })).rejects.toThrow(/could not load the WebAssembly module/);
  });

  it('bytes that are not a module fall back, or reject when the module was required', async () => {
    const b = await boot({ wasm: new Uint8Array([1, 2, 3]) });
    expect(b.dsp).toBe('js');
    await expect(boot({ dsp: 'wasm', wasm: new Uint8Array([1, 2, 3]) })).rejects.toThrow(/could not load/);
  });
});

describe.skipIf(!BYTES)('the module, where dist/bellows.wasm is built', () => {
  it('is handed to the processor compiled, and b.dsp says so', async () => {
    const b = await boot({ wasm: BYTES! });
    expect(b.dsp).toBe('wasm');
    expect(RecordingNode.last?.processorOptions?.wasm).toBeInstanceOf(WebAssembly.Module);
  });

  it('is fetched from a URL and compiled', async () => {
    let asked = '';
    globalThis.fetch = (async (url: string | URL) => {
      asked = String(url);
      return new Response(BYTES!.slice(), { status: 200, headers: { 'content-type': 'application/wasm' } });
    }) as typeof fetch;
    const b = await boot({ wasm: 'https://example.invalid/bellows.wasm' });
    expect(asked).toBe('https://example.invalid/bellows.wasm');
    expect(b.dsp).toBe('wasm');
  });

  it('a browser that cannot clone the module into the worklet gets the TypeScript', async () => {
    RecordingNode.refuseModule = true;
    const warn = vi.spyOn(console, 'warn').mockImplementation(() => {});
    const b = await boot({ wasm: BYTES! });
    expect(b.dsp).toBe('js');
    expect(String(warn.mock.calls[0]?.join(' '))).toMatch(/cannot hand a compiled WebAssembly module/);
    expect(RecordingNode.last?.processorOptions?.wasm).toBeUndefined();
    await expect(boot({ dsp: 'wasm', wasm: BYTES! })).rejects.toThrow(/cannot hand a compiled WebAssembly module/);
  });

  it('a plugin that brings its own kernel takes precedence', async () => {
    const plugin = { id: 'own-kernel', worklet: '', kernel: 'own' };
    const b = await boot({ wasm: BYTES!, plugins: [plugin] });
    expect(b.dsp).toBe('plugin');
    expect(RecordingNode.last?.processorOptions?.wasm).toBeUndefined();
  });

  it('b.render() through the module plays the TypeScript render, a JavaScript engine inside it included', async () => {
    const { withMusl } = await import('../../../bellows-wasm/test/musl.mjs');
    const make = async (dsp: 'js' | 'auto') => {
      const b = await boot({ dsp, wasm: BYTES! });
      piece(b);
      return b;
    };
    const wasmB = await make('auto');
    const jsB = await make('js');
    expect(wasmB.dsp).toBe('wasm');
    expect(jsB.dsp).toBe('js');
    const onV8 = rel(await jsB.render({ bars: 2 }), await wasmB.render({ bars: 2 }));
    const [ts, wa] = await withMusl(async () => [await jsB.render({ bars: 2 }), await wasmB.render({ bars: 2 })]);
    let peak = 0;
    for (const v of wa.left) peak = Math.max(peak, Math.abs(v));
    expect(peak).toBeGreaterThan(0.05);
    expect(rel(ts, wa)).toBe(0);
    expect(onV8).toBeLessThan(1e-6);
    process.stdout.write(`  b.render() module against TypeScript: identical on musl, rel ${onV8.toExponential(2)} on V8's Math\n`);
  });

  it('the module computes the sound: a JavaScript Math moved by 1e-6 moves the TypeScript render and not the module one', async () => {
    const wasmB = await boot({ wasm: BYTES! });
    const jsB = await boot({ dsp: 'js' });
    piece(wasmB);
    piece(jsB);
    const names = ['sin', 'cos', 'tanh', 'exp'] as const;
    const nudged = async <T>(fn: () => Promise<T>): Promise<T> => {
      const saved = names.map((n) => Math[n]);
      names.forEach((n, i) => (Math[n] = (x: number) => saved[i](x) * (1 + 1e-6)));
      try {
        return await fn();
      } finally {
        names.forEach((n, i) => (Math[n] = saved[i]));
      }
    };
    const wa = await wasmB.render({ bars: 1 });
    const waNudged = await nudged(() => wasmB.render({ bars: 1 }));
    const ts = await jsB.render({ bars: 1 });
    const tsNudged = await nudged(() => jsB.render({ bars: 1 }));
    expect(rel(ts, tsNudged)).toBeGreaterThan(0);
    expect(rel(wa, waNudged)).toBe(0);
  });

  it('above the rates the module serves, the render is the TypeScript one rather than an error', async () => {
    const wasmB = await boot({ wasm: BYTES! });
    const jsB = await boot({ dsp: 'js' });
    piece(wasmB);
    piece(jsB);
    const a = await wasmB.render({ seconds: 0.25, sampleRate: 384000 });
    const b = await jsB.render({ seconds: 0.25, sampleRate: 384000 });
    expect(rel(b, a)).toBe(0);
  });

  it('a module from another build is refused and the render goes on in TypeScript', () => {
    const score: KernelMessage[] = [
      { type: 'createChannel', id: 1, engineId: 'va', params: {}, seed: 's' },
      { type: 'events', events: [{ time: 0, kind: 0, target: 1, a: 1, b: 220, c: 0.8 }] },
    ] as KernelMessage[];
    const frames = 4096;
    const stranger = renderWorkletInProcess(score, { frames, sampleRate: 48000, wasm: strangerModule() });
    const ts = renderWorkletInProcess(score, { frames, sampleRate: 48000 });
    expect(rel(ts, stranger)).toBe(0);
  });
});
