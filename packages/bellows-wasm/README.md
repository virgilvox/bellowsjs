# bellows-wasm

Every bellowsjs engine and effect, and the kernel that plays them, compiled to WebAssembly from
the bellows-embedded C++ and loaded as a bellowsjs plugin. It runs two ways.

bellowsjs itself ships this module from the release after 0.5.3 and plays its kernel by default,
with no plugin (see the bellowsjs README, "In WebAssembly"). This plugin remains the way to:

- play the module's units beside the TypeScript ones;
- run the module's kernel on the calling thread, for `renderOffline` in Node;
- get the module with bellowsjs 0.5.x.

A plugin kernel takes precedence over the built-in module.

**The whole kernel.** The render (event queue, block splitting, voice pools, param ramps, channel
fx, sends, buses, the master chain and the meter) runs in the module, one call per block, and
every builtin plays from it under its own id. Nothing in a score changes.

```js
import { Bellows } from 'bellowsjs';
import { bellowsWasm } from 'bellows-wasm';

const b = await Bellows.boot({ plugins: [bellowsWasm({ kernel: true })] });
b.voice('va');          // the module's VA, in the module's kernel
```

A unit the module does not carry (the singing voice from bellows-voice, a tier 3 def, a plugin's
engine, or a builtin someone replaced with `registerEngine`) still plays: the kernel calls it in
JavaScript at the point the TypeScript kernel would, so it sounds as it does there. The kernel is
chosen when the worklet processor is built, so the plugin goes to `Bellows.boot`, not `b.use()`,
and `b.render()` uses the same kernel. Needs bellowsjs 0.5.1 or later.

Direct outputs and inputs work in the module's kernel as in the TypeScript one: boot with
`outputs` and `inputs` beside the plugin, and `route(k)`, `outputNode(k)` and `inputChannel(k)`
do what the bellowsjs README says. That needs bellowsjs 0.5.3 or later, the first to let a plugin
kernel keep them. Under the module's kernel with 0.5.2, `b.outputs` and `b.inputs` read 0 and
`route(k)`, `outputNode(k)` and `inputChannel(k)` throw; 0.5.1 has none of them.

```js
const b = await Bellows.boot({ plugins: [bellowsWasm({ kernel: true })], outputs: 1, inputs: 1 });
b.voice('va').route(1);                  // rendered in WebAssembly, out of output 1
b.inputChannel(1).fx('filter', 'plate'); // a Web Audio source through the module's effects
```

**Units beside the TypeScript ones.** `bellowsWasm()` registers each unit as `'wasm-' + id`
('wasm-va', 'wasm-plate') next to the TypeScript one, in the TypeScript kernel, to hear the two
side by side. `bellowsWasm({ replace: true })` registers them under the TypeScript ids instead.

On the calling thread (Node, `renderOffline`), call `plugin.register()` first, as with any plugin,
and give a kernel plugin's name to the render:

```js
import { renderOffline } from 'bellowsjs';
import { KERNEL_NAME, bellowsWasm } from 'bellows-wasm';

bellowsWasm({ kernel: true }).register();
const out = renderOffline(score, { seconds: 4, kernelName: KERNEL_NAME });
```

```
npm install bellowsjs bellows-wasm
```

## What it carries

18 engines: va, fm, additive, wavetable, kick, snare, hat, clap, tom, noise, pluck, string, tube,
modal, westcoast, formant, granular, harmonic, and the sampler, which plays the banks a page
registers (`sampler:<id>`, and `granular:<id>` for grain banks). 25 effects: delay, tapeDelay,
multitap, fdn, plate, compressor, limiter, gate, transient, chorus, flanger, phaser, tremolo,
autopan, ringmod, freqshift, eq, saturator, filter, pitchshift, freeze, blur, robot, whisper,
denoise. That is every unit bellowsjs 0.5.3 registers. The singing voice lives in bellows-voice
and plays in JavaScript.

The module is 610 KiB, 52 percent of it the wavetable morph table (320 KiB) at the 2048 points
the TypeScript plays (bellows-embedded ships 512 to fit a small part's flash), stripped of names
at link time; 320 KiB gzipped, 217 KiB with brotli. The plugin carries it as base64, 918 KiB,
because a plugin is one script that `addModule()` runs with no fetch. Its only imports are
the kernel's six callbacks into JavaScript; the C library it needs is `src/rt.c`, an allocator
with per-size free lists, and libm comes from compiler-builtins at link time.

## The same samples as the TypeScript

The module computes in double where the TypeScript computes in double, and rounds to float exactly
where the TypeScript writes a Float32Array: bellows-embedded built with `BELLOWS_REAL=double`, its
compute type, where a microcontroller builds float. Phase accumulators, tables, constants, the
smoother and the sample positions follow the TypeScript's own forms in that build, and parameters
cross the ABI as f64. So a unit here plays the TypeScript unit's samples bit for bit: 145 of the 151
unit rows in `test/parity.mjs` are identical at 44.1, 48 and 96 kHz, and so are the kernel on
every score but the whole mix, the banks and the FFT, and the STFT on every row but one (the
2048/512 transform with the odd bins zeroed, 2.2e-19 of full scale). The module's libm (musl) and
V8's `Math` (fdlibm) differ in the last bit of sin, cos, pow, tanh and atan2 on 0.15 to 9.9 percent
of inputs (measured, 200000 each), which a float output almost always rounds away: the bowed
string at 96 kHz shows it at 6e-18, freeze and denoise at 5e-20 to 1.2e-18, the VA's bounded high
frequency path at 48 kHz at 1e-12 (Math.tanh), and the kernel's whole mix at 44.1 kHz at 3.5e-9
(the harmonic engine's f0 is a Math.pow per sample, and a feedback delay network follows it). Two
rows drive the ladder filter hard enough to be chaotic, where V8's last bit in Math.tanh grows to
2.5e-1; they are printed, not gated. With the
TypeScript computing through musl (`test/musl.mjs`) every one of these is identical, and the
tests gate them there at identity.

## How it fits

```
src/kernel.cpp       the kernel: packages/bellows/src/kernel/engine.ts carried over line for line
src/kernel.js        its JavaScript half, a KernelLike: messages to calls, the foreign units and
                     the direct inputs and outputs
src/unit.h           the Voice and Fx interfaces, the adapters over bellows-embedded classes, the
                     param value conversions and the bank interface
src/voices.cpp       NewVoice: one case per engine
src/effects.cpp      NewFx: one case per effect
src/banks.cpp        sampler and grain banks: zones copied into module memory
src/abi.cpp          C ABI for single units: create by unit number with every param in spec
                     order, note on and off, set param i, render into one shared buffer
src/units.gen.h      generated: TypeScript param index i to C++ Params field, per unit
src/manifest.gen.json generated: the ParamSpecs, in the same order, for the JS side
src/install.js       registers one def per unit through the kernel hook (the per-unit mode)
src/rt.c             malloc, free and the few symbols C++ code generation reaches for
```

The kernel follows the TypeScript's arithmetic as well as its logic: event times, frames, ramps,
gains and pans are doubles, as they are in JavaScript, and a value is rounded to float exactly
where the TypeScript stores into a Float32Array. Maps that keep insertion order in the TypeScript
(channels, buses, sends) keep it here, because the order things are mixed in is the order their
rounding lands in. A channel or effect is "native" when its def is the one `registerBuiltins()`
registered for an id the module carries, and "foreign" otherwise.

Templates sized by a sample rate are built at 192 kHz, so one module serves every rate a
browser runs at, and each unit takes its timing from the rate it is created with. Above 192 kHz
(`bw_max_rate`) the module declines. With bellowsjs 0.5.3 or later a voice or effect asked for
there is the TypeScript's, through the hook's `builtinEngine` and `builtinEffect`; with 0.5.2 or
earlier, in the per-unit mode, creating it throws. The module's kernel declines in every version:
the worklet processor runs KernelEngine in its place, and on the calling thread the plugin's
factory returns a KernelEngine. A param that is not finite at creation is dropped, as the
TypeScript's voice pool drops it, and the unit takes its default. A sample bank
is shared by every channel made on it, as the sampler's round-robin counter is shared in the
TypeScript; registering an id again makes a new bank and leaves the old one to the channels
already playing it. The string and the tube take `setParam('freq')`, the TypeScript's legato
retune, outside their specs; `tools/gen-units.mjs` maps such names to a call (`Glide`).

A channel seed is hashed for the random streams the way the TypeScript hashes it only when every
character is one byte (up to U+00FF) and the seed is at most 450 characters; any other seed plays
its engine in JavaScript in kernel mode, so its streams stay the TypeScript's. To instantiate the
module yourself, pass `wasmImports()`: the kernel's six callbacks, unused without a kernel.

## Tests

```
npm test -w packages/bellows-wasm     build, then every unit and the kernel against the TypeScript
npm run test:float -w packages/bellows-wasm   the float build against its baseline hashes
cd packages/bellows && npx vite-node ../bellows-wasm/test/<file>
  parity.mjs          every unit through the TypeScript kernel, 151 rows at 44.1, 48 and 96 kHz,
                      and the units at 384 kHz, above the module's rate
  kernel-parity.mjs   the module's kernel against KernelEngine on whole scores
  banks.mjs           sampler and granular voices against the TypeScript, zone features included
  spectral-dsp.mjs    the FFT, windows and STFT against dsp/fft.ts and dsp/stft.ts
  dynamics-dsp.mjs    the compressor's and limiter's dB, gain and running sum, value by value
  fastmath.mjs        the double build's pow shapes (PowTwo, CentsRatio, ...) against Math.pow
  westcoast-dsp.mjs   the west coast gate's cutoff and level at every control tick
  filters-dsp.mjs     the filters fed non-finite settings and samples
  analysis.mjs        bellows-embedded's analysis headers and resonator against src/analysis and
                      dsp/resonator.ts, 29 rows, exact with the TypeScript on musl
  float-identity.mjs  every unit row rendered by the float build, hashed
  bench.mjs           time per second of audio: TypeScript, per-unit plugin, module kernel
node tools/browser-test.mjs           headless Chrome, through the worklet, against Node
```

`test/parity.mjs` plays each engine as three overlapping notes with params off their defaults
and one param changed while they sound, and each effect on a VA chord with one param changed
mid-render. Every gate is per-sample identity but the libm rows above, which carry their reasons
and are exact too with the TypeScript on musl (`--musl`);
a change of 1e-7 in one envelope constant fails every row that uses it.

`test/kernel-parity.mjs` has two kinds of row. The exact rows play only foreign units, so every
sample the units make is the TypeScript's own and everything the kernel does around them is
compared bit for bit: allocation and stealing, param ramps (retargets, sub-block, zero, infinite
and absurd durations, cancellation by a set), gains, pans and sends gliding, buses, chains,
channels replaced in place and removed, panic, a tier 3 def, and a queue long enough to compact.
All of them are identical, and each of seven deliberate kernel faults made a row differ or fail.
The direct inputs and outputs have an exact row of their own, driven block by block with the io's
shape changing between blocks (outputs added, dropped and absent, mono, empty and three channel
outputs, inputs stereo, mono and unconnected), every output array compared; each of seven
deliberate routing faults made it differ or throw. The native rows play the module's units on whole
scores (the golden piece, every engine and effect at once, banks with a shared round robin and a
re-registered bank, mixed native and foreign), exact but for the every-engine row, whose harmonic
channel takes a Math.pow per sample into a feedback delay network (3.5e-9 at 44.1 kHz, identical
on musl). The worklet script must
give the calling thread's samples bit for bit.

`tools/browser-test.mjs` renders through an OfflineAudioContext with the plugin added by
`addModule`, in both modes, and each render hashes the same as Node's. A direct inputs and
outputs score, oscillators feeding two inputs, renders each output through the real processor
with both kernels, and they give the same samples.

Through the kernel on one Apple arm64 machine under Node 22, eight voices or one effect at
48 kHz, the double module ran 1.0 to 2.4 times as fast as the TypeScript on the engines (the VA
level, where libm's double tanh and pow dominate) and 1.8 to 6.6 times on the effects (the plate
most), and a whole mix of 18 channels with an effect each, two buses and a master chain 1.4 times
as fast. The float build ran that mix 1.8 times as fast; exactness costs that much. Run
`test/bench.mjs` rather than quote these.

## Building

Needs the toolchain bellows-embedded's `tools/wasm` uses: Homebrew LLVM's clang, rust-lld and
Rust's `wasm32-unknown-unknown` target. `npm run test:float` builds the float library, which is
what a microcontroller runs, into `build/float/` and checks its hashes; `dist/` is always double. `npm run gen -w packages/bellows-wasm` regenerates the
two tables after a ParamSpec change; `gen:check` fails when they are stale.
