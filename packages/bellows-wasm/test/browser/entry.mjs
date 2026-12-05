/*
 * Runs in a page: renders scores through the kernel worklet in an OfflineAudioContext, the plugin
 * added with audioWorklet.addModule as a page adds it, TypeScript units against the module's.
 * Writes JSON into #out for tools/browser-test.mjs to read back.
 */
import { renderInWorklet } from '../../../bellows/src/kernel/offline-context.ts';
import { createKernelNode } from '../../../bellows/src/kernel/node.ts';
import { KERNEL_NAME, bellowsWasm } from '../../dist/index.js';

import { IO_SCORE, KERNEL_ROWS, ROWS, SR, SECONDS, rel, hash } from './rows.mjs';

/* One pass of the direct I/O score: the node's output `k` (0 the master) is what reaches the destination. */
async function renderIO(plugin, kernel, k) {
  const ctx = new OfflineAudioContext({ numberOfChannels: 2, length: Math.ceil(SECONDS * SR), sampleRate: SR });
  const node = await createKernelNode(ctx, {
    plugins: [plugin],
    processorOptions: { setup: IO_SCORE, meters: false, outputs: 2, inputs: 2, ...(kernel ? { kernel } : {}) },
  });
  const a = new OscillatorNode(ctx, { frequency: 440 });
  const b = new OscillatorNode(ctx, { frequency: 550 });
  const c = new OscillatorNode(ctx, { frequency: 660 });
  const pair = new ChannelMergerNode(ctx, { numberOfInputs: 2 });
  a.connect(pair, 0, 0);
  b.connect(pair, 0, 1);
  pair.connect(node.node, 0, 0);
  c.connect(node.node, 0, 1);
  for (const o of [a, b, c]) o.start(0);
  node.node.connect(ctx.destination, k, 0);
  const buf = await ctx.startRendering();
  node.dispose();
  return { left: Float32Array.from(buf.getChannelData(0)), right: Float32Array.from(buf.getChannelData(1)) };
}

function rms(r) {
  let s = 0;
  for (const ch of ['left', 'right']) for (const v of r[ch]) s += v * v;
  return Math.sqrt(s / (2 * r.left.length));
}

async function main() {
  const out = { ua: navigator.userAgent, isolated: self.crossOriginIsolated, rows: [], kernelRows: [] };
  const plugin = bellowsWasm();
  for (const [name, score] of ROWS) {
    const opts = { frames: Math.ceil(SECONDS * SR), sampleRate: SR, plugins: [plugin] };
    const ts = await renderInWorklet(score(''), opts);
    const t0 = performance.now();
    const wa = await renderInWorklet(score('wasm-'), opts);
    out.rows.push({ name, rel: rel(ts, wa), wasmHash: hash(wa), ms: performance.now() - t0 });
  }
  /* the module's kernel against the TypeScript one, the same score, the processor choosing by name */
  const kernel = bellowsWasm({ kernel: true });
  for (const [name, score] of KERNEL_ROWS) {
    const opts = { frames: Math.ceil(SECONDS * SR), sampleRate: SR, plugins: [kernel] };
    const ts = await renderInWorklet(score, opts);
    const t0 = performance.now();
    const wk = await renderInWorklet(score, { ...opts, kernel: KERNEL_NAME });
    out.kernelRows.push({ name, rel: rel(ts, wk), wasmHash: hash(wk), ms: performance.now() - t0 });
  }
  /* direct inputs and outputs: the processor hands its own arrays to the module's kernel */
  out.ioRows = [];
  for (const k of [0, 1, 2]) {
    const ts = await renderIO(kernel, undefined, k);
    const wk = await renderIO(kernel, KERNEL_NAME, k);
    out.ioRows.push({ name: k ? 'output ' + k : 'master', same: hash(ts) === hash(wk), rel: rel(ts, wk), rms: rms(ts) });
  }
  return out;
}
main().then(
  (r) => (document.getElementById('out').textContent = JSON.stringify(r)),
  (e) => (document.getElementById('out').textContent = JSON.stringify({ error: String(e && e.stack || e) })),
);
