/*
 * The wavetable engine's default morph table in the shipped module against the TypeScript's.
 *
 *   cd packages/bellows && npx vite-node ../bellows-wasm/test/wavetable-table.mjs
 *
 * The shipped (double) module does not carry the table: it builds it the first time the engine
 * asks (BELLOWS_WT_RUNTIME, bellows-embedded's config.h), with the C++ transcription of the
 * TypeScript's buildMorphFrames and WavetableSet.fromFrames. That build calls sin and cos, and the
 * module's libm (musl) and V8's Math can differ in the last bit, so this compares every value of
 * the built table with the one the TypeScript builds on V8's own Math, by Object.is: 81,920
 * floats, 10 levels of 4 frames of 2048 points. The engine rows of test/parity.mjs then hear it
 * through every voice.
 */
import { WavetableSet } from '../../bellows/src/dsp/wavetable';
import { buildMorphFrames } from '../../bellows-embedded/tools/gen-tables.mjs';
import { wasmBytes, wasmImports } from '../dist/index.js';

const LENGTH = 2048;
const ex = new WebAssembly.Instance(new WebAssembly.Module(wasmBytes()), wasmImports()).exports;
ex.bw_init();

const set = WavetableSet.fromFrames(buildMorphFrames(LENGTH), 48000);
const levels = set.levels.length;
const frames = set.frameCount;
const want = levels * frames * LENGTH;
const got = ex.bw_wt_morph_floats();
const table = new Float32Array(ex.memory.buffer, ex.bw_wt_morph(), got);

let differ = 0;
let worst = 0;
let first = '';
if (got === want) {
  for (let l = 0; l < levels; l++) {
    for (let f = 0; f < frames; f++) {
      const ts = set.levels[l][f];
      const base = (l * frames + f) * LENGTH;
      for (let i = 0; i < LENGTH; i++) {
        if (!Object.is(table[base + i], ts[i])) {
          differ++;
          worst = Math.max(worst, Math.abs(table[base + i] - ts[i]));
          if (!first) first = `level ${l} frame ${f} sample ${i}: ${table[base + i]} against ${ts[i]}`;
        }
      }
    }
  }
}

console.log('the module\'s wavetable morph table against WavetableSet.fromFrames on V8\'s Math');
console.log(`  ${got} floats in the module, ${want} in the TypeScript's set (${levels} levels, ${frames} frames, ${LENGTH} points)`);
if (got !== want) {
  console.log('FAIL: the sizes differ');
  process.exit(1);
}
if (differ) {
  console.log(`FAIL: ${differ} of ${want} values differ, the worst by ${worst.toExponential(2)}; first at ${first}`);
  process.exit(1);
}
console.log(`ok: ${want} of ${want} values identical`);
