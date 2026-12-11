/*
 * musl's libm, the one the module links, in place of Math's transcendentals.
 *
 *   import { withMusl } from './musl.mjs';
 *   const ref = await withMusl(() => renderTheTypeScript());
 *
 * Inside withMusl the TypeScript computes what a faithful C++ transcription computes in the double
 * build, so a comparison made there can be gated on identity even where the code calls sin, exp,
 * pow or atan2; a difference left over is a transcription bug, not V8's last bit against musl's.
 * Outside it, the same comparison shows what those last bits make of the output in a real page.
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const NAMES = ['sin', 'cos', 'tan', 'tanh', 'sinh', 'cosh', 'exp', 'expm1', 'log', 'log10', 'log2', 'log1p', 'pow', 'atan2', 'atan', 'asin', 'acos', 'cbrt'];
let musl = null;

function load() {
  if (musl) return musl;
  const out = join(PKG, 'build', 'libm.wasm');
  buildWasm([join(PKG, 'test', 'libm.cpp')], out, { include: [join(PKG, '..', 'bellows-embedded', 'src')], runtime: join(PKG, 'src', 'rt.c') });
  musl = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(out)), {}).exports;
  return musl;
}

/** Run fn (sync or async) with Math's transcendentals swapped for musl's; restored after. */
export async function withMusl(fn) {
  const m = load();
  const saved = {};
  for (const n of NAMES) {
    saved[n] = Math[n];
    Math[n] = m['m_' + n];
  }
  try {
    return await fn();
  } finally {
    for (const n of NAMES) Math[n] = saved[n];
  }
}
