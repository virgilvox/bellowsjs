/*
 * Before a pack: dist/bellows.wasm is there, built double, and is the build the worklet's glue
 * drives (src/kernel/wasm-kernel.gen.ts): the same manifest hash and calls version. A module that
 * fails this would be refused at boot and every page would quietly play the TypeScript.
 *
 *   node scripts/check-wasm.mjs
 */

import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const pkg = join(dirname(fileURLToPath(import.meta.url)), '..');
const path = join(pkg, 'dist', 'bellows.wasm');
const fail = (why) => {
  process.stderr.write(`check-wasm: ${why}\n`);
  process.exit(1);
};
for (const entry of existsSync(dirname(path)) ? readdirSync(dirname(path)) : []) {
  if (entry.endsWith('.o') || entry.startsWith('obj-')) fail(`dist/${entry} is a build intermediate, and npm would publish it`);
}
if (!existsSync(path)) fail('dist/bellows.wasm is missing. Build with clang and rust-lld (BELLOWS_REQUIRE_WASM=1 npm run build).');
const glue = readFileSync(join(pkg, 'src', 'kernel', 'wasm-kernel.gen.ts'), 'utf8');
const hash = Number(/WASM_MANIFEST_HASH = (0x[0-9a-f]+);/.exec(glue)?.[1]);
const abi = Number(/WASM_ABI_VERSION = (\d+);/.exec(glue)?.[1]);
if (!Number.isFinite(hash) || !Number.isFinite(abi)) fail('could not read WASM_MANIFEST_HASH and WASM_ABI_VERSION from src/kernel/wasm-kernel.gen.ts');
const mod = new WebAssembly.Module(readFileSync(path));
const stubs = { env: Object.fromEntries(WebAssembly.Module.imports(mod).map((i) => [i.name, () => {}])) };
const ex = new WebAssembly.Instance(mod, stubs).exports;
if (!ex.bw_manifest_hash || !ex.bw_abi_version) fail('dist/bellows.wasm predates bw_manifest_hash and bw_abi_version');
if (ex.bw_manifest_hash() >>> 0 !== hash) fail(`dist/bellows.wasm carries manifest ${(ex.bw_manifest_hash() >>> 0).toString(16)}, the glue ${hash.toString(16)}: run npm run build`);
if (ex.bw_abi_version() !== abi) fail(`dist/bellows.wasm has calls version ${ex.bw_abi_version()}, the glue ${abi}: run npm run build`);
if (ex.bw_real_bytes() !== 8) fail(`dist/bellows.wasm computes in ${ex.bw_real_bytes() * 8}-bit floats; the browser build is double`);
process.stdout.write(`check-wasm: dist/bellows.wasm ok (${readFileSync(path).length} bytes, manifest ${hash.toString(16)}, calls ${abi}, double)\n`);
