# bellowsjs

A browser-native audio engine for synthesis, samples, sequencing, analysis, and I/O. One clock, one DSP kernel in an AudioWorklet, and a layered API that goes from one line of code down to raw sample-loop DSP. Every random decision is seeded and reproducible: same seed, same piece, forever.

The name: a bellows is the air mover of the forge. Every forge needs one.

https://bellows.live

```js
import { play } from 'bellowsjs';
play('pluck', 'C4');
```

## Why

The Web Audio API is a good set of parts and a bad instrument. A browser music project of any ambition ends up stitching together five or six packages that do not share a clock, a random source, or an AudioContext. BELLOWS collapses that stack into one engine designed from the kernel up:

- Timing lives on the audio thread. Musical logic compiles to timestamped events; the kernel splits its render blocks at event boundaries, so notes land sample-accurately no matter how busy the main thread is.
- No garbage at note rate. Voices are pooled and reused inside the kernel. Steady-state playback allocates nothing on the audio path.
- Offline is realtime. The same kernel renders live through the worklet and offline through a plain loop, driven by the same message stream. Renders are deterministic enough to diff against golden references in CI, on Node, with no browser.
- Musical types are first class. Notes, degrees, chords, scales, tunings, bars, and swing are library types with exact semantics, including under tempo curves (beat-to-seconds over a bpm ramp is a closed-form integral, not an approximation).
- 12-EDO is a default, never an assumption. Pitch flows through a tuning layer: any EDO, just intonation ratios, cents tables, Scala .scl/.kbm import.
- Seeded everywhere. Every stochastic choice flows from named, forkable PRNG streams. Nothing in the library calls Math.random.

## Install

```
npm install bellowsjs
```

Or from a CDN in a plain HTML page, no build step:

```html
<script type="module">
  import { play } from 'https://unpkg.com/bellowsjs/dist/bellows.js';
  document.querySelector('#go').onclick = () => play('kick', 'C2');
</script>
```

With the singing voice, map the name `bellowsjs` with an import map: [bellows-voice](https://github.com/virgilvox/bellows-voice) imports it by name, and the map gives the page and the voice one copy of bellows (with two, `singer()` cannot see the plugin):

```html
<script type="importmap">
  { "imports": { "bellowsjs": "https://cdn.jsdelivr.net/npm/bellowsjs@1/dist/bellows.js" } }
</script>
<script type="module">
  import { Bellows } from 'bellowsjs';
  import { voice, singer } from 'https://cdn.jsdelivr.net/npm/bellows-voice@0.9/dist/index.js';
  document.querySelector('#go').onclick = async () => {
    const b = await Bellows.boot({ plugins: [voice] });
    singer(b, { body: 1 }).speak('Hello from a single file.');
  };
</script>
```

The AudioWorklet kernel ships inlined and loads through a blob URL, so there is no second file to deploy. Hosts whose CSP blocks blob: scripts can point the loader at the packaged `bellowsjs/worklet.js` instead.

## Three tiers

Tier 1, immediate:

```js
import { play, instrument } from 'bellowsjs';

play('pluck', 'C4');

const piano = await instrument('sf2:./fonts/gm.sf2#0:0');
piano.note('E3', { dur: '8n', vel: 0.7 });
```

Tier 2, the workbench:

```js
import { Bellows } from 'bellowsjs';

const b = await Bellows.boot({ seed: 'forge-01' });

const lead = b.voice('fm', { algorithm: 3, feedback: 0.4 });
const bass = b.voice('va', { shape: 1, cutoff: 400, resonance: 0.5 });

const verb = b.bus(['fdn'], { level: 0.4 });
lead.fx('tapeDelay').send(verb, 0.5);

const scale = b.scale('D dorian');
const rhythm = b.euclid(16, 7, 2);
const melody = b.rng('melody');

b.clock.at('16n', (t, step) => {
  if (rhythm[step % 16]) {
    lead.note(scale.degreeToMidi(melody.int(7), 4), { at: t, dur: '16n' });
  }
  if (step % 4 === 0) {
    bass.note(scale.degreeToMidi(0, 2), { at: t, dur: '8n' });
  }
});

b.rampBpm(96, '8m');
b.start();
```

Singing and speech are a separate package, [bellows-voice](https://github.com/virgilvox/bellows-voice), loaded as a plugin, so a page that never sings never carries the voice. Each vowel lands on its note, the consonants around it are timed like a singer's, the pitches go through the tuning like any other note, and it speaks and sings English in twenty accents from around the world:

```js
import { voice, singer } from 'bellows-voice';   // npm install bellows-voice

const b = await Bellows.boot({ plugins: [voice] });
const alto = singer(b, { body: 1 }, { accent: 'southern-british' }); // 0 male, 1 female, 2 child
alto.sing('twinkle twinkle little star', [
  { note: 'C4', dur: '4n' }, { note: 'C4', dur: '4n' },
  { note: 'G4', dur: '4n' }, { note: 'G4', dur: '4n' },
  { note: 'A4', dur: '4n' }, { note: 'A4', dur: '4n' },
  { note: 'G4', dur: '2n' },
], { at: b.now() + 0.5 });
alto.speak('Where are you from?', { accent: 'australian' });
```

Any package can ship engines and effects this way: a plugin is plain data whose script registers its definitions in the worklet (`BellowsPlugin`), loaded with `Bellows.boot({ plugins })` or `await b.use(plugin)`.

Tier 3, the kernel. Custom engines and effects implement small contracts and become addressable by id like the built-ins, in realtime and offline both:

```js
b.defEffect({
  id: 'crush',
  label: 'bitcrusher',
  params: [{ name: 'bits', min: 1, max: 16, default: 8 }],
  create(sampleRate, params) {
    let bits = params.bits ?? 8;
    return {
      process(l, r, from, to) {
        const q = Math.pow(2, bits - 1);
        for (let i = from; i < to; i++) {
          l[i] = Math.round(l[i] * q) / q;
          r[i] = Math.round(r[i] * q) / q;
        }
      },
      setParam(name, value) { if (name === 'bits') bits = value; },
      reset() {},
    };
  },
});
```

Offline is the same graph:

```js
const audio = await b.render({ bars: 16 });
const wav = audio.wav(24); // ArrayBuffer, ready to download
```

## Into and out of a Web Audio graph

By default everything bellows plays meets in one master and leaves through `b.analyser`. Ask for direct outputs and inputs at boot and channels can leave or enter the kernel on their own:

```js
const b = await Bellows.boot({ outputs: 2, inputs: 1 });

const lead = b.voice('va').route(1);           // out of the master, into output 1
b.outputNode(1).connect(myConvolver);          // your own Web Audio graph from here

const mic = await navigator.mediaDevices.getUserMedia({ audio: true });
b.ctx.createMediaStreamSource(mic).connect(b.inputNode(1));
b.inputChannel(1).fx(['filter', { type: 9, cutoff: 800, resonance: 0.6 }], 'plate');
```

`route(0)` puts a channel back in the master. An offline render has neither: every channel renders in the master and input channels are silent. The WebAssembly kernel bellowsjs plays by default has them too. A plugin kernel has them when its plugin declares `directIO`, as bellows-wasm's does; with any other plugin kernel every channel stays in the master.

## Upgrading to 1.0.0

A score needs no changes. `Bellows.boot()` now plays the kernel in WebAssembly where the module loads and the TypeScript everywhere else, and the two render the same samples but for libm's last bit in a few units (see "In WebAssembly" below). `Bellows.boot({ dsp: 'js' })` keeps the TypeScript and never fetches the module. Ten names that were the internals of other functions are no longer exported: `oggCrc`, `buildOggPage`, `opusHead`, `opusTags`, `opusPacketSamples` and `oggOpusMux` (behind `encodeAudio`), `encodeVlq` and `decodeVlq` (behind `parseMidi` and `writeMidi`), `kWeightingCoeffs` (behind `LoudnessMeter`) and `sfzNoteValue` (behind `parseSfz`). bellows-wasm 1.x and bellows-voice 0.9 or later go with bellowsjs 1.x. From 1.0.0 the exported names and their documented behaviour follow semantic versioning.

## Upgrading to 0.5.0

The singing voice moved to its own package, [bellows-voice](https://github.com/virgilvox/bellows-voice), with its history, and sounds exactly as it did. `npm install bellows-voice`, boot with `Bellows.boot({ plugins: [voice] })`, and replace `b.voice('vocal', params)` with `singer(b, params)`; `sing()` and `speak()` are the singer's, and so are `dictionary` and `accent` (they were `b.dictionary` and `b.accent`). The lyric layer, `VOCAL_PHONEMES`, `vocalEngine`, `GlottalSource` and the `CritDamp` units are exported from bellows-voice now. A page that does not sing is about half the size it was: the standalone bundle went from 211957 to 116924 gzipped bytes.

## Upgrading to 0.3.0

Each engine now ships once, inside the AudioWorklet, instead of twice; a page that boots, sings and renders is about a third smaller. Three behaviours change:

- `b.render()` renders through the worklet in an OfflineAudioContext, off the main thread. The samples are the same; in Chrome a render takes about a quarter longer.
- `Bellows.boot()` no longer registers the built-in engines on the main thread. `getEngine(id)` there needs `registerBuiltins()` first; `renderOffline()` registers them itself.
- `listEngines()` and `listEffects()` describe every built-in (id, label, params) without loading its code, so their entries have no `createVoice` or `create` until registered.

## What ships

Synthesis: virtual analog (tabulated-BLEP oscillators, worst alias measured at -85 dB through the musical range and -73 dB at the top of the band, ladder and SVF filters, per-voice drift), FM (2/4/6 operators, DX-style algorithm routing), additive, wavetable (mipmapped, position scan), granular (64-grain clouds), extended Karplus-Strong, waveguide string and tube, modal banks (bar, membrane, bell, glass, wood), west coast (wavefolder into a vactrol low-pass gate), formant vocal synthesis, five drum engines, noise synth, and a DDSP-style harmonic-plus-noise engine with a frame-driven control input.

Voice: the articulatory singing and speaking voice (17 articulators, a waveguide airway, twenty English accents from around the world, text to IPA, a view of the mouth) is the separate package [bellows-voice](https://github.com/virgilvox/bellows-voice), a plugin that loads into the worklet beside the kernel.

Samples: a sampler engine with velocity layers, crossfades, round robins, and loop-seam crossfading; an SF2 parser implementing the generator resolution model of the spec; an SFZ parser covering the opcodes the popular free libraries actually use, with #include and #define.

Theory and tuning: thirty plus scales, chord parsing and detection, roman numerals in both directions, nearest-motion voice leading, negative harmony, seeded functional-harmony progressions; tunings as objects (EDO, just intonation, cents, Scala import).

Sequencing: a transport with exact tempo-curve integration, meter changes, and swing; Euclidean patterns (true Bjorklund), Markov chains of any order with chord-tone gravity, L-systems, elementary cellular automata, arpeggiators, and a small step-indexed pattern combinator layer.

Effects: clean/tape/multitap delays, an 8-line FDN reverb (Householder feedback, modulated coprime lines), the Dattorro plate with the 1997 constants, compressor with lookahead and program-dependent release, true-peak limiter, gate, transient shaper, 6-band parametric EQ, saturator with 4x oversampling, chorus, flanger, phaser, tremolo, autopan, ring mod, Hilbert-pair frequency shifter, a filter (the SVF modes at 12 or 24 dB, and the ladder), and a spectral suite (phase-vocoder pitch shift with identity phase locking, freeze, blur, robot, whisper, denoise, offline time stretch).

Analysis: YIN and MPM pitch detection, spectral-flux onset detection, tempo estimation, chroma and key estimation, spectral descriptors, MFCC, and an EBU R128 loudness meter (momentary, short-term, gated integrated, LRA, 4x oversampled true peak) with K-weighting derived per sample rate.

I/O: WAV encode/decode at 8/16/24/32 bits, standard MIDI file read/write, Web MIDI with MPE zones where the platform has it, WebCodecs Opus export where available, WAV everywhere.

## Determinism and testing

The DSP core has zero browser dependencies, which is why the library carries more than a thousand behavioral tests that run in plain Node: filters are tested by measured frequency response, oscillators by measured alias suppression, reverbs by decay time, the loudness meter against the BS.1770 reference points, and whole pieces by golden-render comparison. `renderOffline` produces the same output on every run of the same seed.

## Browser support

AudioWorklet is required (Chrome 66+, Firefox 76+, Safari 14.1+). Web MIDI is Chromium and Firefox only. WebCodecs Opus export is feature-detected with WAV as the universal fallback. WebAssembly is used where it loads and is never required: without it the TypeScript kernel plays the same score. See `docs/ENGINEERING.md` in the repository for the full capability matrix.

## In WebAssembly

bellowsjs plays its kernel in WebAssembly where it can (from 1.0.0). The package carries `bellows.wasm`, every engine and effect and the kernel that plays
them, compiled from the C++ port below in double so that it plays the TypeScript's samples.
`Bellows.boot()` compiles it on the main thread and hands it to the worklet. If anything stops
that, the TypeScript kernel plays instead and the console says why:

- no WebAssembly;
- a Content Security Policy without `'wasm-unsafe-eval'`;
- the file not served;
- a browser that cannot pass a compiled module to an AudioWorklet;
- a sample rate above 192 kHz;
- a module from another build.

`b.dsp` says which kernel runs.

```js
const b = await Bellows.boot();          // the module where it loads, else the TypeScript
b.dsp;                                   // 'wasm', 'js', or 'plugin' for a plugin's kernel
await Bellows.boot({ dsp: 'js' });       // never fetch the module
await Bellows.boot({ dsp: 'wasm' });     // reject rather than fall back
await Bellows.boot({ wasm: url });       // a URL, a Response, bytes or a compiled module
```

The module is found with `new URL('./bellows.wasm', import.meta.url)`. Bundlers that understand
that pattern copy it to their output; webpack 5 and Vite's production build do. Under Vite's dev
server a pre-bundled bellowsjs looks for it in the wrong directory and the TypeScript plays, so
under Vite import its URL and pass it:

```js
import wasm from 'bellowsjs/bellows.wasm?url';
const b = await Bellows.boot({ wasm });
```

The standalone IIFE build looks for `bellows.wasm` beside its own script. The module is about
610 KiB, 217 KiB with brotli, and is fetched only by a boot that uses it. `b.render()` renders
with the same module as live playback. `renderOffline` on the calling thread, in Node for example,
keeps the TypeScript unless it is given a kernel.

The separate **[bellows-wasm](https://www.npmjs.com/package/bellows-wasm)** plugin covers the
rest. It puts the module's units beside the TypeScript ones as `wasm-va`, `wasm-plate` and so on,
to hear the two side by side. It also registers the module's kernel on the calling thread for
`renderOffline`. A plugin kernel, its `bellowsWasm({ kernel: true })` among them, takes precedence
over the built-in module.

Each unit is tested against its TypeScript twin through the kernel at three sample rates. The
WebAssembly kernel gives the TypeScript kernel's samples bit for bit when only the kernel differs,
and a full piece booted on the module in headless Chrome renders identically to the TypeScript. On
one Apple machine the WebAssembly kernel ran a full mix faster than the TypeScript;
`test/bench.mjs` in bellows-wasm measures it on yours. The
[WebAssembly page](https://bellows.live/docs/webassembly) of the docs has the rest.

## On microcontrollers

The same DSP core is also a header-only C++17 library for 32-bit
microcontrollers: **[packages/bellows-embedded](packages/bellows-embedded/README.md)**.
It is not on npm and is not meant to be. It ships through the two registries
that microcontroller people use: `lib_deps = virgilvox/Bellows` in PlatformIO,
or `Bellows` in the Arduino Library Manager.
Not a rewrite and not a subset that drifted. The C++ is diffed against this
library on every commit: 42 engine and effect rows rendered from both sides and
compared sample by sample, 6349 exactly-compared value rows for the parts that
make no sound, and all 50 instrument presets compared value by value, 1059 of
them, with the PRNG bit exact.

Nothing allocates, nothing self-registers, and every buffer is sized from a
template parameter, so you include one header and you link one engine. A kick
drum is 3760 bytes of flash.

Board support, measured by building all 17 examples for each part rather than
read off a data sheet. `RAM` is the linker refusing, `n/a` is a sketch
declining on purpose:

| Board | Examples that build | Notes |
| --- | --- | --- |
| Teensy 4.1 | 16 of 17 | everything, with room to spare |
| Teensy 4.0 | 16 of 17 | **the one board this has actually been run on** |
| Teensy MicroMod | 16 of 17 | as 4.0 |
| Teensy 3.6 | 16 of 17 | refuses only the 50-preset tour |
| Teensy 3.5 | 16 of 17 | as 3.6 |
| Teensy 3.2 | 12 of 17 | no FPU. Refuses the workstation trio, the patch library and the presets |
| Teensy LC | 3 of 17 | no FPU, 8 KB of RAM. One kick, one drum machine, the primitives |
| Daisy Seed | linked as firmware | `01_OneKick` built against libDaisy 8.1.0; the other logic headers compile for the STM32H750 |

The three 4.x rows are 16 of 17 because `12_DacOut` declines with an `#error`:
a Teensy 4.x has no DAC at all. The full matrix, per example and per board, is
in [examples/README.md](packages/bellows-embedded/examples/README.md).

**What that table does and does not say.** A build proves the code is valid for
the part and fits in its memory. It says nothing about whether the part keeps
up. One board has been run: a Teensy 4.0 at 600 MHz playing the heaviest
program in the set through an I2S amplifier, at 33.8 to 46.5 percent CPU with a
47.3 percent running maximum and 2 of 24 audio blocks used. Everything else is
compile-verified and numerically verified, which is not the same claim.

## Repository layout

- packages/bellows is the library published to npm as bellowsjs
- packages/bellows-embedded is the header-only C++17 port for microcontrollers
- packages/bellows-wasm is that port, and a C++ port of the kernel, compiled to WebAssembly: the
  module bellowsjs ships as dist/bellows.wasm, and the bellows-wasm plugin on npm
- apps/workbench is the Vue app behind https://bellows.live: the docs, the generative bench, the
  instrument page, code mode, the LLM reference and the embedded playground
- docs/ holds the PRD, the engineering brief, prototype 0, the hardware measurements, the audits,
  and HANDOFF.md, the state of the project and its release steps

## Development

```
git clone https://github.com/virgilvox/bellowsjs
cd bellowsjs
npm install
npm test              # library test suite
npm run dev           # the workbench app (Vue), live against library source
npm run build         # library build including the worklet bundle
```

The workbench app is also the documentation site, https://bellows.live: the docs, a generative bench showing every engine swappable mid-piece, an instrument page, a code mode of runnable, editable examples covering the entire API, the LLM reference, and an embedded playground that plays the microcontroller examples in the browser through the same DSP.

## Acknowledgements

The singing voice, now in [bellows-voice](https://github.com/virgilvox/bellows-voice), owes a large debt to [CHIMERA](https://github.com/jamesondh/chimera-vocal-synth), Jameson Hodge's physical-model voice synthesizer (MIT); its notice travels with that package. bellowsjs itself no longer contains CHIMERA code.

## License

MIT. See LICENSE: use it, change it, sell it, ship it, and keep the copyright notice with it.
