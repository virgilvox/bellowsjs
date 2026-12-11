/*
 * Compile the module: src/abi.cpp, voices.cpp, effects.cpp, kernel.cpp and banks.cpp and the
 * bellows-embedded headers, by bellows-embedded/tools/wasm/host.mjs (clang, rust-lld, musl libm).
 *
 *   await buildModule(out, { real: 'double' })   what tools/build.mjs ships
 *   await buildModule(out, { real: 'float' })    the microcontroller library, for test/float-identity.mjs
 *
 * The wavetable engine's morph table is the TypeScript's, 2048 points, in both builds. The double
 * build, which ships, builds it on first use (BELLOWS_WT_RUNTIME, bellows-embedded's config.h)
 * rather than carrying 320 KB of it in the module. The float build is the microcontroller library,
 * which carries its table as a constant: build/include/ holds that constant at 2048 points, ahead
 * of the embedded header's 512 on the include path.
 */
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWasm } from '../../bellows-embedded/tools/wasm/host.mjs';
import { generateWavetableHeader } from '../../bellows-embedded/tools/gen-tables.mjs';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const EMB = join(PKG, '..', 'bellows-embedded');

export async function buildModule(out, { real = 'double' } = {}) {
  mkdirSync(dirname(out), { recursive: true });
  const tables = join(PKG, 'build', 'include', 'bellows', 'dsp', 'wavetable_tables.h');
  mkdirSync(dirname(tables), { recursive: true });
  if (real === 'float') writeFileSync(tables, await generateWavetableHeader(false, 2048));
  return buildWasm(['abi.cpp', 'voices.cpp', 'effects.cpp', 'kernel.cpp', 'banks.cpp'].map((f) => join(PKG, 'src', f)), out, {
    include: [join(PKG, 'build', 'include'), join(EMB, 'src'), join(PKG, 'src')],
    runtime: join(PKG, 'src', 'rt.c'),
    /* the bounded high frequency path (boundedHighFreq) is compiled into the module in both
     * builds; a board leaves it out unless it asks (bellows-embedded's config.h) */
    defines: ['BELLOWS_REAL=' + real, 'BELLOWS_BOUNDED_HIGH_FREQ=1', ...(real === 'double' ? ['BELLOWS_WT_RUNTIME=1'] : [])],
    strip: true,
  });
}
