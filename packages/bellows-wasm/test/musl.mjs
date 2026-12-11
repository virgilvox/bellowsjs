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
 *
 *   await withMusl(() => render(), ['pow'])   only Math.pow from musl, the rest V8's
 *
 * A row gated on a named list of functions is identical with only those swapped, which is what
 * says the list is the whole of its dependence on libm.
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

/** Every name withMusl can swap. */
export const MUSL_NAMES = NAMES;

/** Run fn (sync or async) with Math's transcendentals (or only those named) swapped for musl's; restored after. */
export async function withMusl(fn, names = NAMES) {
  const m = load();
  const unknown = names.filter((n) => !NAMES.includes(n));
  if (unknown.length) throw new Error(`withMusl: no musl ${unknown.join(', ')}`);
  const saved = {};
  for (const n of names) {
    saved[n] = Math[n];
    Math[n] = m['m_' + n];
  }
  try {
    return await fn();
  } finally {
    for (const n of names) Math[n] = saved[n];
  }
}
