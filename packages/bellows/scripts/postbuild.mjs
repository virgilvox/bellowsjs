/*
 * After vite build:
 *
 *   dist/worklet.js     the raw kernel bundle, for hosts whose CSP blocks blob: script sources;
 *                       createKernelNode accepts its URL as an override
 *   dist/bellows.js     the module's URL (src/kernel/wasm.ts) left in the static
 *                       new URL('./bellows.wasm', import.meta.url) form: the library's own build is
 *                       told to leave it alone (Vite's library mode would inline the module as
 *                       base64), and the hint that told it so is taken out here, so the bundler of
 *                       a page built from the package copies bellows.wasm and rewrites the URL
 *   dist/ .d.ts files  every relative import given its file: './bellows' becomes './bellows.js'
 *                       and './io' './io/index.js'. TypeScript's node16 and nodenext resolution,
 *                       which a Node ESM project uses, refuse an extensionless relative import in a
 *                       declaration file, and under skipLibCheck the whole API silently became any.
 *                       bundler and node10 resolution take either form.
 *   dist/bellows.wasm   the WebAssembly module Bellows.boot() plays by default, compiled from
 *                       packages/bellows-embedded by packages/bellows-wasm/tools/module.mjs (clang
 *                       and rust-lld). Where they are missing the build goes on without it and
 *                       boot() plays the TypeScript; BELLOWS_REQUIRE_WASM=1 (npm pack, CI's wasm
 *                       job) makes that an error instead.
 */

import { existsSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { dirname, join } from 'node:path';

const pkg = join(dirname(fileURLToPath(import.meta.url)), '..');
const gen = readFileSync(join(pkg, 'src/kernel/worklet-code.gen.ts'), 'utf8');
const match = gen.match(/workletCode: string = (".*");/s);
if (!match) throw new Error('could not extract worklet code from worklet-code.gen.ts');
writeFileSync(join(pkg, 'dist/worklet.js'), JSON.parse(match[1]));
console.log('dist/worklet.js written');

const esPath = join(pkg, 'dist/bellows.js');
const es = readFileSync(esPath, 'utf8');
const urlForm = /new URL\(\s*\/\* @vite-ignore \*\/\s*("\.\/bellows\.wasm"),\s*import\.meta\.url\s*\)/;
if (!urlForm.test(es)) throw new Error('dist/bellows.js: the bellows.wasm URL is not in the form postbuild expects (src/kernel/wasm.ts)');
writeFileSync(esPath, es.replace(urlForm, 'new URL($1, import.meta.url)'));

/* './x' to './x.js' or './x/index.js', whichever declaration file exists; anything else is an error */
const relImport = /(\bfrom\s+|\bimport\s*\(\s*|\bimport\s+)(['"])(\.\.?\/[^'"]*)\2/g;
let declFiles = 0;
let declSpecs = 0;
const walk = (dir) => {
  for (const e of readdirSync(dir, { withFileTypes: true })) {
    const p = join(dir, e.name);
    if (e.isDirectory()) walk(p);
    else if (e.name.endsWith('.d.ts')) {
      const text = readFileSync(p, 'utf8');
      const out = text.replace(relImport, (all, lead, q, spec) => {
        if (spec.endsWith('.js')) return all;
        const base = join(dirname(p), spec);
        let to;
        if (existsSync(base + '.d.ts')) to = spec + '.js';
        else if (existsSync(join(base, 'index.d.ts'))) to = spec.replace(/\/$/, '') + '/index.js';
        else throw new Error(`${p}: no declaration file for ${spec}`);
        declSpecs++;
        return lead + q + to + q;
      });
      if (out !== text) {
        writeFileSync(p, out);
        declFiles++;
      }
    }
  }
};
walk(join(pkg, 'dist'));
console.log(`dist .d.ts files: ${declSpecs} relative imports given their file, in ${declFiles} files`);

try {
  const { buildModule } = await import(pathToFileURL(join(pkg, '..', 'bellows-wasm', 'tools', 'module.mjs')).href);
  try {
    await buildModule(join(pkg, 'dist', 'bellows.wasm'), { real: 'double' });
  } finally {
    /* buildWasm compiles into a directory beside its output; npm publishes all of dist */
    rmSync(join(pkg, 'dist', 'obj-bellows'), { recursive: true, force: true });
  }
  console.log('dist/bellows.wasm written');
} catch (err) {
  if (process.env.BELLOWS_REQUIRE_WASM) throw err;
  console.warn(
    'dist/bellows.wasm NOT built (' + String(err && err.message ? err.message : err).split('\n')[0] + '). ' +
      'boot() will play the TypeScript; BELLOWS_REQUIRE_WASM=1 makes this an error.',
  );
}
