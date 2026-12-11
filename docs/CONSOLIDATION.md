# One DSP codebase

A plan, started 2026-12-10, for making bellows-embedded's C++ the only implementation of the
sound, at the browser's quality, without changing bellowsjs's API. Phases 1 to 3 are done; the
rest is ordered by what it buys.

## The decision: C++, not Rust, not two codebases

Today the sound exists twice: TypeScript in `packages/bellows` (the reference, and what a page
runs by default) and a C++ transcription in `packages/bellows-embedded` (what a microcontroller
runs, and what `packages/bellows-wasm` compiles for the browser). Every change is made twice and
kept together by parity tests.

C++ is the one to keep:
- **It already exists and is already checked.** About 24,700 hand-written lines (28,900 with the
  generated tables) carry every engine, every effect, the kernel, theory, sequencing, analysis, the
  file readers and presets, and since phase 1 they compute the TypeScript's samples bit for bit in
  the browser.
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
added for fixes meant for both builds. Later on 2026-12-10 the gates moved from relative RMS 1e-12
to per-sample identity (Object.is), and gained rows for every param a row had left at its default,
reset() mid-stream, and note starts at NaN and infinite pitch and velocity: 145 of 151 unit rows
are identical on V8's own Math. The six that are not are identical with the TypeScript on musl:
va/bounded (Math.tanh, 9.9e-13, gated at 1e-11), the string (Math.pow, 6.2e-18), freeze and
denoise (Math.cos and Math.sin, 1.2e-18 at most), and two hot ladder rows that are chaotic on V8's
Math.tanh (up to 2.5e-1, printed and not gated).

### 2. The singing voice in C++. DONE (2026-12-10, bellows-voice 2c66fed)

bellows-voice is 16,000 lines of TypeScript and the largest thing with no C++ twin. The engine
half (about 8,500 lines: the junction airway, tubes, side branches, glottis, cascade,
articulators, geometry, planner, tables) moves to C++ under the same two profiles; the text
half (reader, accents, dictionary, speech planner) stays TypeScript, since it only emits events.
`bellows-voice/docs/ESP32-S3.md` measured it per sample and lays out the order: the airway's
per-sample loop and tubes first, then the glottis and planner, then the geometry. Gate: the
double build plays the TypeScript voice's samples on `renderSpeech` scores, as phase 1 gates
the units. The float build then gets the microcontroller changes that study names. Estimate 40
to 60 hours for the port with parity.

Done as planned, every header with its own gate, and the whole voice replayed from the kernel's
calls on six spoken lines: every sample identical (the ledger below). Two lessons for the rest:
clang turns `pow(2.0, x)` into `exp2(x)`, whose last bit is not `pow`'s, so the C++ reads that
base through a volatile (`Pow2`); and a constant the TypeScript computes with a transcendental when
its module loads is held in the C++ as V8's double (generated), never computed at static
initialisation, so the C++ carries what a page's TypeScript carries. Left for the float build:
the microcontroller changes the ESP32-S3 study names (a smaller planner pool first: it is 46.7 KB
of a float voice's 117.6 KB at 96 kHz).

### 3. Everything else that makes or reads sound. Ported (2026-12-10)

The analysis suite (pitch, onsets and tempo, chroma, loudness, descriptors, formants: 1,500
lines), the resonator, the theory and sequencing leftovers and the file readers (WAV, MIDI files,
SF2, SFZ) are C++, each exact against the TypeScript in the double build (the ledger below). Not
built yet: the browser entry. Analysis runs on arrays on the main thread, so it will be a second,
small WebAssembly module, not the worklet module; today only the gate's harness
(`bellows-wasm/test/analysis.cpp`) compiles it.

### 4. WebAssembly by default, without breaking the API. DONE but for the analysis entry (2026-12-10: bellowsjs 0e9651b, bellows-voice 6f2213d)

**What was built.** bellowsjs ships the module (`dist/bellows.wasm`, exported as
`bellowsjs/bellows.wasm`) and plays its kernel by default:

- **Compiling and handing over.** `Bellows.boot()` compiles the module on the calling thread. It
  uses `WebAssembly.compileStreaming` when the file is served as `application/wasm`, so the
  browser can cache the compiled code. The compiled `WebAssembly.Module` goes to the worklet
  through `processorOptions`.
  - The worklet builds the module's kernel from glue generated into
    `src/kernel/wasm-kernel.gen.ts` (bellows-wasm's install.js, kernel.js and manifest).
  - A page with no fetch passes bytes or a Module as `boot({ wasm })`.
  - The bellows-wasm plugin keeps its inline base64 path.
- **Options.** `boot({ dsp: 'js' })` never fetches. `boot({ dsp: 'wasm' })` rejects rather than
  fall back. `b.dsp` reads `'wasm'`, `'js'` or `'plugin'`. (The plan's name was
  `engine: 'js'`; it became `dsp` because `engine` already means a voice engine.)
- **Fallback.** Any failure falls back to the TypeScript kernel with a warning:
  - no WebAssembly;
  - a CSP refusal;
  - a 404;
  - bad bytes;
  - a browser whose `postMessage` cannot clone a Module;
  - a rate above 192 kHz;
  - a module from another build.
  The module exports `bw_manifest_hash` and `bw_abi_version`, and the glue refuses a module whose
  values differ from its own.
- **Rendering and precedence.** `b.render()` hands the same module to the offline worklet. A
  plugin kernel takes precedence.
- **Building.** `postbuild` builds the module in the double profile; `prepack` requires it, and
  `scripts/check-wasm.mjs` checks it against the glue. The site builds bellowsjs from source on a
  host without clang, so it boots with `dsp: 'js'` and keeps the plugin switch.
- **Memory.** It is non-shared, so no cross-origin isolation is needed. It is not fixed as the plan
  said: it starts at 16 MiB and rt.c's allocator grows it. The glue makes its views again after
  every call that can allocate, which the 2026-12-10 C++ review checked.
- **The TypeScript units** stay registered as the fallback and as the oracle until phase 5, as
  planned.
- **Gates.** `test/integration/wasm-boot.test.ts` (12 tests) covers every fallback. It shows the
  render is the module's: a 1e-6 nudge to Math moves the TypeScript render and leaves the
  module's identical. bellows-wasm's headless Chrome test boots a live instance on the module
  and renders one piece both ways, rel 0.
- **Size.** The module is 293 KiB, 97 KiB with brotli, fetched only by a boot that uses it. The
  worklet grew by 7.6 KB gzipped for the glue. It was 610 KiB (217 KiB with brotli) until
  2026-12-11, when it stopped carrying the wavetable engine's 2048-point morph table and began
  building it on first use (`BELLOWS_WT_RUNTIME`), value for value the TypeScript's.

**The voice (bellows-voice 6f2213d, unreleased).** `voiceWasm` from `bellows-voice/wasm` plays the
C++ voice's double build as a plugin engine, identical to the TypeScript engine under musl (the
voice ledger below). Listed after `voice`, it hands a rate it cannot serve to the TypeScript engine.
The module is about 207 KB inline in its worklet script. On a heavily loaded machine it ran two
singers 2.75 times as fast as the TypeScript in Chrome; re-measure quietly. `renderSpeech` still
uses the TypeScript.

**Left for phase 4:**
- The analysis entry phase 3 names.
- A version for the release: decided on 2026-12-11 as bellowsjs 1.0.0, with bellows-wasm 1.0.0
  (peer `^1.0.0`) and bellows-voice 0.9.0 (peer `>=0.5.0 <2.0.0`). Every earlier release of the
  two declared `bellowsjs <0.6.0`, so they publish right after it (docs/HANDOFF.md has the order).

### 5. The TypeScript DSP retires

When phases 2 to 4 have shipped: the TypeScript engines, effects and DSP become a test fixture
rather than library code, the parity tests become golden tests on WebAssembly renders (bit-exact
across browsers, which TypeScript goldens never were), and `bellowsjs` ships the facade, the
kernel glue and the module. The 1,498 TypeScript tests split: the facade, scheduler, theory and
I/O tests stay; the unit tests run against the module.

**What it takes, measured against the code on 2026-12-10.** Four things stand between phase 4
and this.

1. **Ship phases 2 to 4 and let them run.** Publish the module inside bellowsjs, bellows-wasm and
   the voice's plugin, then hear from real pages how often the fallback fires.
2. **Close the ledger.** Every item under "Found by the same audit" must be done, so that every
   TypeScript unit has a twin.
3. **The public API holds TypeScript DSP that a module cannot replace without breaking it.**
   - **The DSP primitives** (`export * from './dsp/...'` in index.ts: oscillators, filters,
     envelopes, FFT, STFT, delay lines, the resonator and the rest). They are what a tier 3
     def of your own is built from, and that def runs in JavaScript inside the worklet. A call
     into WebAssembly for every sample, or every few, costs a crossing and a copy each time (not
     measured here), so these stay TypeScript and public.
   - **The engine and effect defs** (`vaEngine`, `fmEngine` and so on). They are exported, and a
     page can register or wrap them.
   - **`renderOffline` and the analysis functions.** They are synchronous on the calling thread.
     Chrome 150 compiled the module of 2026-12-10 (607 KiB) synchronously on the main thread (measured;
     the old 4 KB limit is gone), but the bytes must already be in memory, and fetching them is
     asynchronous. These can use a module that `boot()` or a new `await` helper has already
     loaded, and must fall back to the TypeScript otherwise.
4. **The fallback is the TypeScript.** It plays when there is no WebAssembly, under a CSP without
   `'wasm-unsafe-eval'`, above 192 kHz and for a module from another build. Retiring the
   engines and effects removes it.

So "retire" has two readings, and choosing is the owner's call:

- **(a) Freeze.** The TypeScript engines, effects and DSP stay in the package as the fallback,
  the public primitives and the oracle, but stop being where new DSP is written. New units are
  C++ first, with a TypeScript twin only where the fallback or a primitive needs one, and the
  goldens move to the module's renders. Nothing breaks.
- **(b) Remove.** The engine and effect implementations leave the package. A page without
  WebAssembly, or under a strict CSP, gets no builtin sound. That is a major version: the defs
  and any primitive removed go too.

(a) is the reading that keeps "without breaking the API".

## Port ledger

Every TypeScript module that makes, shapes or reads sound or music, and where its C++ stands.
Update a row when its status changes; a row is DONE only when a parity gate in CI checks it.
"Exact" means the double build equals the TypeScript bit for bit; "libm" means exact but for musl's
last bit against V8's where a transcendental is called, gated at a measured bound. The 2026-12-10
ledger audit found that parity.mjs, banks.mjs, spectral-dsp.mjs and kernel-parity.mjs's native
rows gated their exact rows at relative RMS 1e-12, not identity. Since merge `8bf6774` they gate
per-sample identity, and a libm row names its functions and is gated identical with those
functions taken from musl.

**Found by the same audit, and closed the same day** (merges `7285ad5`, `8bf6774`, `0d45572`):

- **TypeScript that had no C++ twin, now ported and gated exact** (offline-dsp.mjs, theory2.mjs,
  presets.mjs):
  - `timeStretch` and `pitchShiftOffline` (fx/timestretch.h);
  - `Stft`, `Istft` and custom windows;
  - `WavetableSet.fromFrames` and `classicWavetables` (dsp/wavetable_build.h);
  - `Adsr.fill`;
  - the NamedRng helpers;
  - the sampler's velocity crossfade;
  - markov's `buildStepwiseMatrix` and `weightedWalk`;
  - euclid's `rotate`;
  - the clean-electric preset's tape delay.
- **C++ that answered differently, now fixed, each with a row that failed first:**
  - DetectChord tries maj7#5;
  - roman numerals follow the line of fifths, to 99 both ways;
  - markov, the L-system and the arpeggiator draw and hold notes in `real`;
  - every engine starts a note at NaN, infinite, zero or negative pitch and velocity as its
    TypeScript does (edge-notes.mjs, 648 renders);
  - formants cover the whole signal for a huge window;
  - TempoMap refuses what the TypeScript throws on.
  - The module's kernel read an interned param name when an event was queued, KernelEngine when
    it plays, so four orders the facade never sends differed. Each interned index now has a name
    id of its own that the glue rebinds with the index (calls version 2), and kernel-parity.mjs
    gates the four orders on a foreign and a module engine.
  - The stretch, STFT and wavetable storage counts wrapped a uint32_t for absurd lengths and let
    a short buffer pass; they saturate now, and the FFTs refuse more than 2^24 points (memsafety's
    CheckStorageCountsSaturate).
- **Still open:**
  - The sampler's crossfade width is not in the module's bank ABI. The facade never sends one
    (`registerBank` builds its banks at the default, a hard switch), so the default path plays the
    TypeScript's samples; a page that builds `new SamplerBank({ velXfade })` itself registers a
    JavaScript engine, which the module kernel plays in JavaScript.
  - The ABI for the offline functions (stretch, STFT, wavetable sets) is sketched, not built.
  - A harness whose first TypeScript oscillator is built inside `withMusl` gets BLEP tables built
    on musl, 71 of 2049 entries apart from blep_tables.h. Build one on V8 first.

### bellowsjs (`packages/bellows/src` to `packages/bellows-embedded/src/bellows`)

| TypeScript | C++ | status | gate |
| --- | --- | --- | --- |
| core/prng | core/prng.h | DONE | exact (through every unit in parity.mjs; the NamedRng helpers int, pick, range, chance, shuffle, gauss, weighted in offline-dsp.mjs) |
| core/voicepool | bellows-wasm kernel.cpp's pool; voicepool.h | DONE in kernel.cpp; voicepool.h is a subset | kernel.cpp exact (kernel-parity.mjs). voicepool.h, the microcontroller's pool, has no allNotesOff, setParam, getParam, size or per-slot `rng.fork('v'+i)`, and is gated only through parity.mjs's float kernel row at 4.4e-4 |
| dsp/delayline, envelopes, filters, lfo, noise, oscillators, oversample, waveshaper, wavetable | dsp/*.h, dsp/wavetable_build.h | DONE | exact (parity.mjs through every unit; Adsr.fill, WavetableSet.fromFrames and classicWavetables in offline-dsp.mjs) |
| dsp/fft, dsp/stft (Stft, Istft, windows) | dsp/fft.h, stft.h | DONE | identical on musl; on V8 identical but for odd bins out of 2048/512, 2.2e-19 from Math.cos (spectral-dsp.mjs, offline-dsp.mjs) |
| dsp/resonator | dsp/resonator.h | DONE (2026-12-10) | exact (bellows-wasm test/analysis.mjs, TypeScript on musl) |
| engines: additive, drums, fm, formant, granular, harmonic, modal, noisesynth, pluck, sampler, va, waveguide, wavetable, westcoast | engines/*.h | DONE | exact; libm: string 6.2e-18 at 96 kHz (Math.pow), va/bounded 9.9e-13 at 48 kHz (Math.tanh, gated 1e-11), both identical on musl (parity.mjs, 44.1/48/96 kHz, note starts in edge-notes.mjs; the sampler in banks.mjs, its velocity crossfade in offline-dsp.mjs) |
| engines/soundfont (SF2/SFZ to sampler zones) | io/soundfont.h | DONE (2026-12-10) | exact in WebAssembly (io.mjs --wasm, TypeScript on musl) |
| fx: delay, dynamics, eq, filter, freqshift, modfx, plate, reverb, saturator | fx/*.h | DONE | exact, every param off its default somewhere and reset() mid-stream (parity.mjs; dynamics-dsp.mjs, filters-dsp.mjs); the ladder driven hard is chaotic on V8's Math.tanh, printed not gated, identical on musl |
| fx/spectral, timeStretch, pitchShiftOffline | fx/spectral.h, fx/timestretch.h | DONE | exact: pitchshift, the offline pair on musl (5e-9 on V8); libm: freeze and denoise, Math.cos and Math.sin, gated 1e-17 (identical on musl) |
| kernel/engine | bellows-wasm kernel.cpp; kernel.h | DONE in kernel.cpp; kernel.h is a subset | kernel.cpp exact (kernel-parity.mjs, 43 cases including internParam and the four orders of it the facade never sends; the whole mix libm 3.5e-9, gated 1e-8). kernel.h is the microcontroller's kernel, with no fx, buses, sends, gains or master, gated only through parity.mjs's float kernel row at 4.4e-4 |
| render/banks | bellows-wasm banks.cpp | DONE | exact (banks.mjs). bank.h is unrelated: the compile-time `Bank<Ts...>` dispatcher |
| presets/instruments | presets/instruments.h | DONE | 1,059 values within 1e-6 relative (presets.mjs, native and --wasm); clean-electric carries its tape delay |
| theory: chords, notes, scales | theory/*.h | DONE | values: the interval tables, parseNote, noteName and 920 Scale method rows (tables.mjs); DetectChord, chordToRoman, romanToChord and the diatonic stacks exact in every build (theory2.mjs `det`, `ctr`, `ctrd`, `rtc`); parseChord and chordName have no row yet |
| theory/tuning | theory/tuning.h | DONE (2026-12-10, 678d71d) | exact in WebAssembly (theory2.mjs, 45 `tun` rows: equal divisions, just tables, transposes, fractional indices, degreeFreq) |
| theory: progressions, scala, voicelead | theory/*.h, core/jsnum.h | DONE (2026-12-10) | exact in WebAssembly, 33,860 rows with the tuning, chord, markov, L-system, arpeggiator and tempo map rows (theory2.mjs --wasm), frequencies included since tuning.h moved to real; native within 1e-12 of platform libm |
| seq: arp, automata, euclid, lsystem, markov, tempomap | seq/*.h | DONE | exact in the double build (theory2.mjs); the tempo map's reals compared by their bits (tables.mjs: exact in WebAssembly, within 64 ulp natively, 16 measured) |
| seq: pattern, time, transport | seq/*.h | DONE (2026-12-10) | exact in WebAssembly (theory2.mjs, same rows) |
| analysis: pitch, onset, chroma, loudness, descriptors, formants | analysis/*.h | DONE (2026-12-10) | exact, 29 rows including reset() and huge windows (analysis.mjs, TypeScript on musl); the float build 32 rows within float gates |
| io: wav, midifile, sf2, sfz | io/*.h | DONE (2026-12-10) | exact in WebAssembly, 319,727 lines (io.mjs --wasm, TypeScript on musl); native within 4 ulp of platform libm; ASan and UBSan clean |
| io/webmidi (the byte parser) | io/midi_parse.h | DONE | exact, 4,113 rows: every status byte, running status, real-time bytes inside a message, sysex, truncation (tables.mjs) |

io/webmidi's MpeZone stays JavaScript as well: it is main-thread MIDI input state that turns
messages into note and param calls, and makes no sound.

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
| engines/vocal-articulators | engines/articulators.h | DONE (2026-12-10) | no gate of its own: covered only through the vocal lines |
| dsp: glottal, geometric-glottis, fold-oscillator, pitch-servo, phonation-threshold | dsp/*.h | DONE (2026-12-10) | exact (test/cpp, five files) |
| dsp: airway-tube, side-branch, junction-airway | dsp/*.h | DONE (2026-12-10) | exact, samples and internal state, nine engine lines replayed (test/cpp/junction-airway.test.ts) |
| dsp: cascade, critdamp, pitchglide | dsp/*.h, load_constants.gen.h (generated) | DONE (2026-12-10) | exact (test/cpp) |
| engines: vocal-tables.gen, phonemes, beats, beat-scores, settings, roof, lead, planner | engines/*.h, tables.gen.h (generated) | DONE (2026-12-10) | exact (test/cpp, gen-tables --check) |
| engines/vocal-geometry | engines/geometry.h | DONE (2026-12-10) | exact over 11,888 frames (test/cpp/geometry.test.ts) |
| engines/vocal-drive, engines/vocal, probe tap | engines/drive.h, vocal.h, probe/tap.h | DONE (2026-12-10) | exact: six spoken lines through the kernel, every sample (test/cpp/vocal.test.ts); float at the same level. Not replayed: beat lines (an auditor measured 3.5e-3 on V8's Math) |
| the plugin engine (`voiceWasm`, bellows-voice/wasm) | cpp/wasm/voice.cpp | DONE (2026-12-10, bellows-voice 6f2213d) | exact on the six lines under musl, eight rates 3 to 192 kHz, after memory growth, and the worklet script against renderSpeech including probe frames (test/cpp/plugin.test.ts) |

Every gate above is the double build against the TypeScript with Math's transcendentals on the
module's musl while it runs (`withMusl`); the modules load on V8 and the C++ holds V8's load-time
constants. On V8's own Math the six spoken lines sit at rel 5e-14 to 1.4e-4. CI: the `cpp` job in
bellows-voice. It checks out bellowsjs's default branch unpinned, and every C++ test there skips
when the toolchain is missing, so a green run can mean nothing ran. Pin the ref and make the skip
fail under CI once bellowsjs is pushed.

The TypeScript engine's convective-delay ring (`MOD_RING`, 512 samples) holds its 4 ms only up to
127.5 kHz; above that its reads wrap. The C++ ring is capped at 512 to match. A 1024 ring in both
changes output only above 127.5 kHz, and is the owner's call.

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
