/*
 * The float build against its baseline: the guard that keeps a change made for the browser from
 * moving what a microcontroller plays.
 *
 *   npm run test:float -w packages/bellows-wasm           build float, render, compare, gated
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/float-identity.mjs --update
 *                                                          write the baseline (say why in the commit)
 *
 * The module is compiled with BELLOWS_REAL=float (tools/module.mjs) into build/float/, never over
 * build/ or dist/, so the double module the parity scripts and the package use is untouched. Every
 * unit row of test/rows.mjs is rendered from that module at the three rates, through the real
 * kernel as test/parity.mjs renders it, and each render's samples are hashed. The hashes must equal
 * test/float-identity.json. A hash that moves must be explained by a change that deliberately
 * changes the float library; then the baseline is written again and the commit says why.
 *
 * The float build computes in float, so it is not compared with the TypeScript here; bellows-
 * embedded's parity:check gates its distance from the TypeScript.
 */

import { renderOffline, registerEffect, registerEngine } from 'bellowsjs';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildModule } from '../tools/module.mjs';
import { install } from '../src/install.js';
import { EFFECTS, ENGINES, RATES, SECONDS, changer, rowScore } from './rows.mjs';

const PKG = dirname(dirname(fileURLToPath(import.meta.url)));
const BASELINE = join(PKG, 'test', 'float-identity.json');
const UPDATE = process.argv.includes('--update');
const PREFIX = 'float-';

const out = join(PKG, 'build', 'float', 'bellows.wasm');
await buildModule(out, { real: 'float' });
const module = new WebAssembly.Module(readFileSync(out));
const manifest = JSON.parse(readFileSync(join(PKG, 'src', 'manifest.gen.json'), 'utf8'));
install({ registerEngine, registerEffect }, module, manifest, { prefix: PREFIX, label: ' (float)' });

function hash(r) {
  const h = createHash('sha256');
  for (const ch of [r.left, r.right]) h.update(Buffer.from(ch.buffer, ch.byteOffset, ch.byteLength));
  return h.digest('hex').slice(0, 16);
}

const now = {};
for (const [kind, table] of [
  ['engine', ENGINES],
  ['effect', EFFECTS],
]) {
  for (const [name, row] of Object.entries(table)) {
    const id = PREFIX + (row.engine ?? name);
    for (const sr of RATES) {
      const r = renderOffline(rowScore(kind, id, row), { seconds: row.seconds ?? SECONDS, sampleRate: sr, onBlock: changer(kind, row) });
      now[`${name}@${sr}`] = hash(r);
    }
  }
}

if (UPDATE) {
  writeFileSync(BASELINE, JSON.stringify(now, null, 1) + '\n');
  process.stdout.write(`float build: wrote ${Object.keys(now).length} hashes to test/float-identity.json\n`);
  process.exit(0);
}

const base = existsSync(BASELINE) ? JSON.parse(readFileSync(BASELINE, 'utf8')) : {};
const moved = Object.keys(now).filter((k) => k in base && base[k] !== now[k]);
const added = Object.keys(now).filter((k) => !(k in base));
const gone = Object.keys(base).filter((k) => !(k in now));
process.stdout.write(`float build against test/float-identity.json, ${Object.keys(now).length} renders\n`);
if (moved.length) process.stdout.write(`\nmoved (${moved.length}): ${moved.join(' ')}\n`);
if (added.length) process.stdout.write(`\nnot in the baseline (${added.length}): ${added.join(' ')}\n`);
if (gone.length) process.stdout.write(`\nin the baseline but not rendered (${gone.length}): ${gone.join(' ')}\n`);
const ok = !moved.length && !added.length && !gone.length;
process.stdout.write(`\n${ok ? 'ok: every render hashes as the baseline' : 'FAILED: run with --update only once every difference above is explained'}\n`);
if (!ok) process.exit(1);
