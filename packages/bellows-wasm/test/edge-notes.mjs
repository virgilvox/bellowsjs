/*
 * Notes started on a pitch or a velocity that is NaN, infinite, zero or negative, on every engine
 * the module carries, the TypeScript against the module bit for bit.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/edge-notes.mjs
 *
 * test/parity.mjs plays the cases whose TypeScript render stays finite (the /edge rows of
 * rows.mjs). Its figure is a relative RMS, which is NaN for a render that is not finite however
 * exactly the two agree, so the rest are gated here, with Object.is per sample: a NaN matches a
 * NaN, and an infinity has to match in sign. A VA note at an infinite velocity is one: every
 * sample is infinite on both sides, and the sign of each followed the cutoff, which the module
 * used to leave at NaN where the TypeScript's clamp() puts it at 20 Hz.
 *
 * Each case is one note alone in a channel, at the three rates; then a NaN pitch followed by an
 * ordinary note, which the voice has to play as the TypeScript's does.
 */

import { renderOffline } from 'bellowsjs';
import { readFileSync } from 'node:fs';
import { bellowsWasm } from '../dist/index.js';
import { EDGE_HZ, EDGE_VEL, RATES, rowScore } from './rows.mjs';

const SECONDS = 0.4;
const ONLY = (process.argv.find((a) => a.startsWith('--only=')) ?? '').slice(7).split(',').filter(Boolean);

const CASES = {};
for (const hz of EDGE_HZ) CASES[`hz ${hz}`] = [{ t: 0, hz, vel: 0.8, off: 0.3 }];
for (const vel of EDGE_VEL) CASES[`vel ${vel}`] = [{ t: 0, hz: 220, vel, off: 0.3 }];
CASES['both NaN'] = [{ t: 0, hz: NaN, vel: NaN, off: 0.3 }];
CASES['NaN then 330'] = [
  { t: 0, hz: NaN, vel: 0.8, off: 0.1 },
  { t: 0.15, hz: 330, vel: 0.8, off: 0.3 },
];

/* The sampler plays only a registered bank, which test/banks.mjs covers. */
const manifest = JSON.parse(readFileSync(new URL('../src/manifest.gen.json', import.meta.url), 'utf8'));
const engines = manifest.filter((u) => u.kind === 'engine' && !u.bankOnly).map((u) => u.id);

bellowsWasm().register();

let total = 0;
let failed = 0;
process.stdout.write(`edge notes, the TypeScript against the module, every sample by Object.is, ${SECONDS} s a case\n\n`);
for (const id of engines) {
  if (ONLY.length && !ONLY.includes(id)) continue;
  const bad = [];
  for (const [name, notes] of Object.entries(CASES)) {
    const row = { params: {}, notes };
    for (const sr of RATES) {
      total++;
      const a = renderOffline(rowScore('engine', id, row), { seconds: SECONDS, sampleRate: sr });
      const b = renderOffline(rowScore('engine', 'wasm-' + id, row), { seconds: SECONDS, sampleRate: sr });
      let n = 0;
      let first = -1;
      for (const ch of ['left', 'right']) {
        for (let i = 0; i < a[ch].length; i++) {
          if (Object.is(a[ch][i], b[ch][i])) continue;
          n++;
          if (first < 0) first = i;
        }
      }
      if (n) {
        failed++;
        bad.push(`${name} at ${sr}: ${n} samples differ, the first at ${first}`);
      }
    }
  }
  process.stdout.write(`  ${id.padEnd(12)} ${bad.length ? 'FAIL\n    ' + bad.join('\n    ') : 'identical'}\n`);
}
const ok = failed === 0;
process.stdout.write(`\n${ok ? 'ok' : 'FAILED'}: ${total - failed} of ${total} renders identical\n`);
if (!ok) process.exit(1);
