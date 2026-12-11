# One DSP codebase

A plan, started 2026-12-10, for making bellows-embedded's C++ the only implementation of the
sound, at the browser's quality, without changing bellowsjs's API. Phase 1 is done; the rest is
ordered by what it buys.

## The decision: C++, not Rust, not two codebases

Today the sound exists twice: TypeScript in `packages/bellows` (the reference, and what a page
runs by default) and a C++ transcription in `packages/bellows-embedded` (what a microcontroller
runs, and what `packages/bellows-wasm` compiles for the browser). Every change is made twice and
kept together by parity tests.

C++ is the one to keep:
- **It already exists and is already checked.** 18,000 lines carry every engine, every effect,
  the kernel, theory, sequencing and presets, and since phase 1 they compute the TypeScript's
  samples bit for bit in the browser.
- **It is what the boards build.** Arduino, Teensyduino, libDaisy and ESP-IDF are C++. Rust on
  those targets is community crates (teensy4-rs has no I2S driver; esp-hal 1.0 keeps most of its
  API behind an unstable flag, and the Xtensa chips need Espressif's forks of rustc and LLVM).
- **It is how the field does it.** Faust, Csound, Elementary, RNBO and Superpowered all run
  native code compiled to WebAssembly behind a JavaScript API. None keeps a hand-written
  JavaScript DSP beside it.
- **WebAssembly is the better reference.** With libm compiled into the module, its float results
  are bit-identical in every browser and on every CPU. The TypeScript's are not: `Math.sin` is
  fdlibm in V8 and SpiderMonkey and the system libm in JavaScriptCore, and has changed between V8
  versions.

Rust would be a third rewrite for no gain in sound or reach.

## What does not change

The public API of `bellowsjs`: `Bellows.boot()`, `Instrument`, `renderOffline`, `b.render()`,
the registries (`registerEngine`, `registerEffect`, `listEngines`), `KernelEngine` and
`KernelLike`, the plugin contract, every engine and effect id, every param name, range and
default. Custom engines and effects written in JavaScript keep working: the kernel already plays
a unit it does not carry in JavaScript, inside the same render (bellows-wasm's foreign units).
The facade, the scheduler, the transport, Web MIDI, file I/O and the worklet glue stay
JavaScript, because they are browser integration, not sound.

## The two profiles

`BELLOWS_REAL` (`bellows/config.h`) is the compute type:
- **float** for microcontrollers: the library as it always was, the uint32 phase counters, the
  smoother that cannot stall, the fixed-point sample positions, every size in docs/HARDWARE.md.
- **double** for the browser and the desktop: computes where the TypeScript computes in double,
  rounds to float where the TypeScript writes a Float32Array, and follows the TypeScript's own
  forms (phase accumulators, `Math.pow` where the TypeScript wrote it, tables at seventeen
  digits, the strike table rounded as the TypeScript stores it). In WebAssembly a double add or
  multiply costs what a float one does.

Rules for writing a unit so both profiles stay right:
1. State and arithmetic are `real`; a buffer the TypeScript keeps in a Float32Array is `float`.
2. Two `float` operands multiply in float in C++ but in double in JavaScript: promote one first,
   `static_cast<real>(a[i]) * b[i]` (modal drifted 1.6e-2 from this alone).
3. Literals are `0.5_r`. Constants come from `config.h` at full precision (`kPi`, `kTwoPi`,
   `kLn3`, `kLn100`, `kLn1000`, `kSqrtHalf`), never retyped to fifteen digits.
4. Where the float build takes a path of its own (a counter, a series, a reciprocal), the
   double build takes the TypeScript's, chosen with `kRealIsDouble` or one of `CyclePhase`,
   `SweptPhase`, `WrappedPhase`.
5. The float build stays the float build: `npm run test:float -w packages/bellows-wasm` hashes
   every unit row the same as `test/float-identity.json`, and `check-docs` holds every size. A
   change meant to move it (a fix in both builds) writes the baseline again and says why.

## Phases

### 1. Parity at browser quality. DONE (e41230a)

The compute type, every unit converted, the ABI at f64, bellows-wasm built double by default.
51 of 55 unit rows identical, the kernel, banks, FFT and STFT identical, the rest within libm's
last bit (3e-6 at most, in the phase vocoders). Every parity gate is exact and was watched to
fail on a 1e-7 change in one constant. The float build hashes as before, but for 40 BLEP table
entries now correctly rounded.

Three audits then found where the module and the TypeScript still parted: at the edges of the
params (clamps, NaN, rates above 192 kHz, capacity options), in the formulas the double build
still took in float's form (dynamics, the west coast gate, atan2 in the phase vocoders, the
Chebyshev shaper), in clang's `pow(2, x)` to `exp2(x)` rewrite, and in `boundedHighFreq`, which
had no C++. After those fixes, measured 2026-12-10: 79 of 83 unit rows identical at all three
rates and the other four within 1e-12, the kernel exact but for the whole mix at 44.1 kHz
(3.5e-9, the harmonic engine's Math.pow), the STFT exact but for one zeroed-bin row (2.2e-19);
every one of those is identical with the TypeScript on musl. The float build moved only on rows
added for fixes meant for both builds.

### 2. The singing voice in C++

bellows-voice is 16,000 lines of TypeScript and the largest thing with no C++ twin. The engine
half (about 8,500 lines: the junction airway, tubes, side branches, glottis, cascade,
articulators, geometry, planner, tables) moves to C++ under the same two profiles; the text
half (reader, accents, dictionary, speech planner) stays TypeScript, since it only emits events.
`bellows-voice/docs/ESP32-S3.md` measured it per sample and lays out the order: the airway's
per-sample loop and tubes first, then the glottis and planner, then the geometry. Gate: the
double build plays the TypeScript voice's samples on `renderSpeech` scores, as phase 1 gates
the units. The float build then gets the microcontroller changes that study names. Estimate 40
to 60 hours for the port with parity.

### 3. Everything else that makes or reads sound

The analysis suite (pitch, tempo, chroma, loudness: 1,500 lines) and, if a firmware wants them,
the file parsers (WAV, MIDI files, SF2). Analysis runs on arrays on the main thread, so in the
browser it is a second, small WebAssembly entry, not the worklet module. Gate: value parity, as
bellows-embedded's value rows do for theory and sequencing.

### 4. WebAssembly by default, without breaking the API

The browser plays the module's units unless told otherwise:
- `Bellows.boot()` compiles the module on the calling thread (`WebAssembly.compileStreaming`
  from a served `.wasm`, so the browser can cache the compiled code) and hands the compiled
  `WebAssembly.Module` to the worklet through `processorOptions`. A page with no fetch keeps
  the inline base64 path bellows-wasm has today; the decode avoids `atob`, which a worklet scope
  lacks.
- Fixed, non-shared memory (initial equal to maximum), so no cross-origin isolation is needed
  and no buffer view ever detaches mid-render.
- The TypeScript units stay registered as the fallback, and as the oracle the parity tests
  compare against, until phase 5.
- `boot({ engine: 'js' })` or the absence of WebAssembly falls back to the TypeScript, so a page
  that relied on it keeps working.

Size: the module is 221 KB with brotli, the JavaScript bundle about 120 KB gzipped. Until phase
5 a page carries both; lazy loading the module (the instrument page already does) keeps a page
that never plays from paying.

### 5. The TypeScript DSP retires

When phases 2 to 4 have shipped: the TypeScript engines, effects and DSP become a test fixture
rather than library code, the parity tests become golden tests on WebAssembly renders (bit-exact
across browsers, which TypeScript goldens never were), and `bellowsjs` ships the facade, the
kernel glue and the module. The 1,466 TypeScript tests split: the facade, scheduler, theory and
I/O tests stay; the unit tests run against the module.

## Port ledger

Every TypeScript module that makes, shapes or reads sound or music, and where its C++ stands.
Update a row when its status changes; a row is DONE only when a parity gate in CI checks it.
"Exact" means the double build equals the TypeScript bit for bit; "libm" means exact but for musl's
last bit against V8's where a transcendental is called, gated at a measured bound.

### bellowsjs (`packages/bellows/src` to `packages/bellows-embedded/src/bellows`)

| TypeScript | C++ | status | gate |
| --- | --- | --- | --- |
| core/prng, core/voicepool | core/prng.h, voicepool.h | DONE | exact (parity.mjs, kernel-parity.mjs) |
| dsp/delayline, envelopes, filters, lfo, noise, oscillators, oversample, waveshaper, wavetable | dsp/*.h | DONE | exact (parity.mjs through every unit) |
| dsp/fft, dsp/stft | dsp/fft.h, stft.h | DONE | exact (spectral-dsp.mjs) |
| dsp/resonator | dsp/resonator.h | IN PROGRESS (2026-12-10) | |
| engines: additive, drums, fm, formant, granular, harmonic, modal, noisesynth, pluck, sampler, va, waveguide, wavetable, westcoast | engines/*.h | DONE | exact (parity.mjs, 44.1/48/96 kHz) |
| engines/soundfont (SF2/SFZ to sampler zones) | io/soundfont.h | IN PROGRESS (2026-12-10) | |
| fx: delay, dynamics, eq, filter, freqshift, modfx, plate, reverb, saturator | fx/*.h | DONE | exact |
| fx/spectral | fx/spectral.h | DONE | exact: pitchshift; libm: freeze 1e-17, denoise 1e-17 (exact on musl) |
| kernel/engine | kernel.h, bellows-wasm kernel.cpp | DONE | exact (kernel-parity.mjs, 32 cases; the whole mix libm 1e-8) |
| render/banks | bank.h | DONE | exact (banks.mjs) |
| presets/instruments | presets/instruments.h | DONE | values (presets.mjs) |
| theory: chords, notes, scales, tuning | theory/*.h | DONE | values (tables.mjs) |
| theory: progressions, scala, voicelead | theory/*.h | IN PROGRESS (2026-12-10) | |
| seq: arp, automata, euclid, lsystem, markov, tempomap | seq/*.h | DONE | values (tables.mjs) |
| seq: pattern, time, transport | seq/*.h | IN PROGRESS (2026-12-10) | |
| analysis: pitch, onset, chroma, loudness, descriptors, formants | analysis/*.h | IN PROGRESS (2026-12-10) | |
| io: wav, midifile, sf2, sfz | io/*.h | IN PROGRESS (2026-12-10) | |
| io/webmidi (the byte parser) | io/midi_parse.h | DONE | values |

Stays JavaScript, as browser integration or the facade: `bellows.ts`, `types.ts`, core/catalog,
registry, scheduler and serialize, the kernel's glue (hook, kernels, messages, node,
offline-context, plugin, setuplog, worklet-entry), render/offline, io/encode (WebCodecs; its Ogg
muxer is plain code and could follow), the Web MIDI access half of io/webmidi.

### bellows-voice (`src` to `cpp/src/bellows_voice`, in that repository)

The voice's C++ lives with the voice, on top of bellows-embedded's headers, as the TypeScript voice
peer-depends on bellowsjs. Conventions and the harness: `bellows-voice/cpp/PORTING.md`.

| TypeScript | C++ | status | gate |
| --- | --- | --- | --- |
| dsp/air, dsp/area-rate | dsp/air.h, area_rate.h | DONE (2026-12-10) | exact (test/cpp/area-rate.test.ts) |
| engines/vocal-articulators | engines/articulators.h | DONE (2026-12-10) | constants |
| dsp: glottal, geometric-glottis, fold-oscillator, pitch-servo, phonation-threshold | dsp/*.h | IN PROGRESS (2026-12-10) | |
| dsp: airway-tube, side-branch, junction-airway | dsp/*.h | IN PROGRESS (2026-12-10) | |
| dsp: cascade, critdamp, pitchglide | dsp/*.h | IN PROGRESS (2026-12-10) | |
| engines: vocal-tables.gen, phonemes, beats, beat-scores, settings, roof, lead, planner | engines/*.h, tables.gen.h (generated) | IN PROGRESS (2026-12-10) | |
| engines/vocal-geometry | engines/geometry.h | IN PROGRESS (2026-12-10) | |
| engines/vocal-drive, engines/vocal, probe/tap and frame | engines/drive.h, vocal.h, probe tap | TO DO, after the above | renderSpeech scores |

Stays TypeScript: the text layer (lyrics, sing, singer, speech-line, text, voices, dict), the
main-thread views and helpers (view, explain, engines/vowel-solver, which the view and the table
generators use), the probe's main-thread half, offline.ts, and the plugin glue.

## Smaller things the research turned up

- **Denormals.** WebAssembly cannot set flush-to-zero, and a subnormal can make arithmetic about
  50 times slower. Idle feedback states (filters after silence, reverb tails) should flush in
  software, as the C++ smoother now does.
- **SIMD.** simd128 runs in every current browser (Safari since 16.4). The module uses none
  today; a second build with `-msimd128`, chosen with `WebAssembly.validate`, is the next speed
  step for the FFT, the oversampler and the voice's tube. Relaxed SIMD is neither in stable Safari
  nor deterministic, so not that.
- **First blocks.** V8 runs WebAssembly through its baseline compiler first and optimizes hot
  functions later, with no on-stack replacement, so the first blocks run slower code. Rendering a
  few silent blocks before the node connects settles it.
- **libm.** If bit-exactness to the TypeScript ever matters where the last bit of a
  transcendental still shows (the bowed string at 96 kHz, freeze, denoise, the VA's bounded path,
  the harmonic engine's pow) before phase 5, compiling V8's fdlibm port into the module closes
  them; after phase 5 the module's own
  libm is the reference and the question goes away.
