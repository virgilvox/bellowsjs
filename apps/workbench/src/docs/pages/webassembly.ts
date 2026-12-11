import type { DocPage } from '../types';

const page: DocPage = {
  slug: 'webassembly',
  title: 'WebAssembly',
  blurb: 'Every engine and effect, and the kernel that plays them, compiled to WebAssembly: built into bellowsjs, and in the bellows-wasm plugin.',
  prev: 'custom-dsp',
  next: null,
  body: `
By the end of this page you can render any score in WebAssembly without changing it, play the WebAssembly units beside the TypeScript ones to hear the two, and know what runs where and how closely the two agree.

**Try it first.** On the [instrument page](/#play), the engine panel has both: a button that adds the WebAssembly engines beside the TypeScript ones, so you can switch between \`va\` and \`wasm-va\` mid-phrase, and a switch that runs the whole kernel in WebAssembly.

## Built into bellowsjs

From 1.0.0, bellowsjs carries the module itself (\`dist/bellows.wasm\`, exported as \`bellowsjs/bellows.wasm\`) and plays its kernel by default, with no plugin. \`Bellows.boot()\` compiles the module on the main thread and hands it to the worklet. Anything that stops it falls back to the TypeScript kernel with a warning in the console:

- no WebAssembly;
- a Content Security Policy without \`'wasm-unsafe-eval'\`;
- the file not served;
- a browser that cannot pass a compiled module to an AudioWorklet;
- a sample rate above 192 kHz;
- a module from another bellowsjs build.

\`b.dsp\` says which kernel runs.

\`\`\`js
const b = await Bellows.boot();          // the module where it loads, else the TypeScript
b.dsp;                                   // 'wasm', 'js', or 'plugin' for a plugin's kernel
await Bellows.boot({ dsp: 'js' });       // never fetch the module
await Bellows.boot({ dsp: 'wasm' });     // reject rather than fall back
await Bellows.boot({ wasm: url });       // a URL, a Response, bytes or a compiled module
\`\`\`

The module is found with \`new URL('./bellows.wasm', import.meta.url)\`, which webpack 5 and Vite's production build copy to their output. Under Vite's dev server a pre-bundled bellowsjs looks in the wrong directory, so import the URL and pass it:

\`\`\`js
import wasm from 'bellowsjs/bellows.wasm?url';
const b = await Bellows.boot({ wasm });
\`\`\`

The standalone script build looks for \`bellows.wasm\` beside itself. \`b.render()\` renders with the same module as live playback.

The bellows-wasm plugin below covers the rest:

- the module's units beside the TypeScript ones;
- its kernel on the calling thread for \`renderOffline\`.

bellows-wasm 1.x goes with bellowsjs 1.x; for bellowsjs 0.5, use bellows-wasm 0.2.

A plugin kernel takes precedence over the built-in module. This site boots with \`dsp: 'js'\`, so its switch is the plugin's kernel.

## The plugin

\`bellows-wasm\` is its own package, beside \`bellowsjs\`. It carries every engine and effect bellowsjs registers (18 engines plus the sampler, and 25 effects, the spectral ones and the filter among them) and the kernel that plays them, compiled to WebAssembly from bellows-embedded, the C++ library that runs the same DSP on microcontrollers. Every unit takes the same params as its TypeScript twin, draws from the same seeded random streams, computes in double where the TypeScript does, and plays the TypeScript's samples.

It is a plugin, like [the singing voice](/docs/singing): the module loads into the AudioWorklet beside the kernel, so a page that never asks for it never carries it. It is about 918 KiB, because the plugin is one script that carries the module inline (the module itself is 610 KiB, 217 KiB with brotli).

\`\`\`js
// npm install bellowsjs bellows-wasm
import { Bellows } from 'bellowsjs';
import { bellowsWasm } from 'bellows-wasm';
\`\`\`

## The whole kernel

\`\`\`js
const b = await Bellows.boot({ plugins: [bellowsWasm({ kernel: true })] });
const lead = b.voice('va', { cutoff: 1200 });
lead.fx('plate');
\`\`\`

With \`{ kernel: true }\` the whole render runs in the module: the event queue and its sample-accurate block splitting, voice allocation and stealing, parameter ramps, gains and pans, insert chains, sends, buses, the master chain and the meter, one call into WebAssembly per 128-frame block. Every builtin plays from it under its own id, so a score needs no changes.

Anything the module does not carry still plays: the singing voice from bellows-voice, a def of your own from [Custom DSP](/docs/custom-dsp), another plugin's engine, or a builtin you replaced with \`registerEngine\`. The kernel calls it in JavaScript at the point the TypeScript kernel would, inside the same render, so it sounds exactly as it does there. The module's buffers are sized for 192 kHz; at a higher rate the TypeScript's own units and kernel play, bit for bit as without the plugin.

The kernel is chosen when the worklet starts, so the plugin goes to \`Bellows.boot\`; \`b.use()\` refuses it once the instance is running. \`b.render()\` renders with the same kernel as live playback.

Direct outputs and inputs work here too. Boot with \`outputs\` and \`inputs\` beside the plugin, and \`route(k)\`, \`outputNode(k)\` and \`inputChannel(k)\` behave as they do with the TypeScript kernel, the routing done in the module:

\`\`\`js
const b = await Bellows.boot({ plugins: [bellowsWasm({ kernel: true })], outputs: 1, inputs: 1 });
b.voice('va').route(1);                   // out of the master, into output 1
b.inputChannel(1).fx('filter', 'plate');  // any Web Audio source through the module's effects
\`\`\`

## Beside the TypeScript units

\`\`\`js
const b = await Bellows.boot({ plugins: [bellowsWasm()] });
const ts = b.voice('va');
const wasm = b.voice('wasm-va');   // the same params, the same seed
\`\`\`

Without the option, each unit registers as \`wasm-\` plus its id (\`wasm-va\`, \`wasm-plate\`) and plays inside the TypeScript kernel, for listening to the two side by side. \`bellowsWasm({ replace: true })\` registers them under the TypeScript ids instead. This mode can be added after boot with \`await b.use(bellowsWasm())\`. The sampler is the exception: it plays registered banks, so it runs in the module only in kernel mode. Above 192 kHz a unit asked for in this mode is the TypeScript's.

## On the calling thread

\`renderOffline\` and tests in Node use the same module. Register the plugin on the calling thread, as with any plugin, and name the kernel:

\`\`\`js
import { renderOffline } from 'bellowsjs';
import { KERNEL_NAME, bellowsWasm } from 'bellows-wasm';

bellowsWasm({ kernel: true }).register();
const out = renderOffline(setup, { seconds: 4, sampleRate: 48000, kernelName: KERNEL_NAME });
\`\`\`

A plugin of your own can bring a kernel the same way: \`registerKernel(name, factory)\` on the calling thread, \`globalThis.bellowsKernel.registerKernel\` in its worklet script, and \`kernel: name\` on the plugin. The factory gets the realm's registry, builtin defs, \`rng\`, \`VoicePool\` and interned param names as a \`KernelEnv\`, which is what it needs to play units it does not carry.

## How closely it matches

Sample for sample. bellows-embedded has a compute type, \`BELLOWS_REAL\`: a microcontroller builds it as float, and the module builds it as double, computing in double where the TypeScript does (a JavaScript number is a double) and rounding to float exactly where the TypeScript writes a Float32Array, with the TypeScript's own phase accumulators, tables and constants. Each unit is played through the real kernel both ways at 44.1, 48 and 96 kHz, with every param off its default in some row, one changed while it sounds, a reset in the middle, and notes started at NaN and infinite pitch and velocity, and compared sample by sample for identity: 145 of the 151 rows are identical at every rate. The other six differ only where the module's libm and V8's \`Math\` round the last bit of a sine, a power or a tanh apart: the bowed string at 96 kHz by 6e-18, freeze and denoise by at most 1.2e-18, the VA's bounded high frequency path at 48 kHz by 1e-12, and a ladder filter driven hard enough to be chaotic, where that last bit grows. With the TypeScript computing through the module's libm, every row is identical.

The kernel is exact too. On scores whose units all run in JavaScript, so that only the kernel differs, the WebAssembly kernel gives the TypeScript kernel's samples bit for bit, through voice stealing, ramps, gliding gains and sends, buses, channels replaced and removed, panic, and every direct output and input. Sample banks, with their round robin shared between channels, are exact as well. The same scores rendered in headless Chrome, through the worklet, hash the same as in Node.

## Speed

Measured on one Apple machine under Node 22 at 48 kHz, with the WebAssembly kernel, three runs on 2026-12-11 while the machine was busy with other work: a mix of 18 channels with an effect each, two buses and a master chain ran 1.4 to 1.6 times as fast as the TypeScript (an earlier run measured 1.14). Single engines at eight voices ran from even (the VA and the harmonic engine, where libm's double tanh and pow dominate) to 2.2 times (west coast). Effects measured alone ran from about even (the compressor and the saturator, which cost little beside the source they are measured over) to 5.8 times (the plate). Matching the TypeScript exactly costs some speed: the float build ran that mix 1.8 times as fast. Run the package's \`test/bench.mjs\` on your own hardware rather than quoting these.

## Limits

- The kernel is chosen at boot. Switching to or from it means a new instance, which the instrument page does for you.
- A channel seed with characters past U+00FF, or longer than 450 characters, plays its engine in JavaScript in kernel mode, because the module hashes bytes where the TypeScript hashes UTF-16 units; its random streams stay the TypeScript's.
- The analysis suite (pitch, tempo, chroma, loudness) stays in TypeScript: it runs on the main thread over arrays, not in the kernel.
`,
};

export default page;
