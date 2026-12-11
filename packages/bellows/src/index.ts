/*
 * bellowsjs public API.
 *
 * Tier 1: play, instrument.
 * Tier 2: Bellows.boot and the handles it returns.
 * Tier 3: the DSP, theory, sequencing, analysis, and io modules, all
 * importable and tree-shakeable, plus defEngine/defEffect for custom ops.
 */

/* tiers 1 and 2 */
export { play, instrument, quickBellows } from './quick';
/* what BootOptions.wasm takes: a URL, a Response, bytes or a compiled module */
export type { WasmSource } from './kernel/wasm';
export {
  Bellows,
  Instrument,
  BusHandle,
  type BootOptions,
  type NoteOptions,
  type NoteValue,
  type FxInput,
  type NoteSpec,
  type LaidNote,
  type ContextStateInit,
} from './bellows';
/* plugins: engines and effects in their own packages (kernel/plugin.ts) */
export { KERNEL_HOOK, type BellowsPlugin, type KernelHook } from './kernel/plugin';
export { addPluginModule } from './kernel/node';

/* contracts */
export {
  mtof,
  ftom,
  clamp,
  dbToGain,
  gainToDb,
  EventKind,
  type Rng,
  type NamedRng,
  type Voice,
  type EngineDef,
  type EngineInfo,
  type Effect,
  type EffectDef,
  type EffectInfo,
  type ParamSpec,
  type TimeValue,
  type KernelEvent,
  type StepPattern,
} from './types';

/* core */
export { rng, xmur3, mulberry32 } from './core/prng';
export { registerEngine, registerEffect, getEngine, getEffect } from './core/registry';
export { listEngines, listEffects } from './core/catalog';
export { registerBuiltins } from './register';
export { VoicePool } from './core/voicepool';
export { Scheduler } from './core/scheduler';

/* theory */
export * from './theory/notes';
export { SCALES, Scale } from './theory/scales';
export * from './theory/chords';
export * from './theory/voicelead';
export * from './theory/progressions';
export { Tuning, degreeFreq } from './theory/tuning';
export { parseScl, parseKbm, tuningFromScala } from './theory/scala';

/* sequencing */
export { parseTime, beatsPerBar, DEFAULT_METER, type Meter } from './seq/time';
export { TempoMap } from './seq/tempomap';
export { Transport, type TransportTick, type TransportPosition, type TransportState } from './seq/transport';
export { euclid, rotate } from './seq/euclid';
export * from './seq/markov';
export * from './seq/lsystem';
export * from './seq/automata';
export * from './seq/arp';
/*
 * Listed rather than starred, because seq/pattern and seq/euclid both
 * export `rotate` and the two build outputs did not agree about which one
 * won. Measured at 0979944: the source barrel gave the pattern combinator
 * and dist/bellows.js gave the array function, so `b.rotate` on
 * bellows.live and `b.rotate` from npm were different functions with
 * incompatible arguments. The spec says the explicit export wins and dist
 * was right, but a barrel whose meaning depends on the bundler is the
 * defect, not whichever side lost.
 *
 * So the names are distinct now and every toolchain has to agree. `rotate`
 * stays the array one, which is what npm has always shipped and what pairs
 * with euclid's rotation argument; the pattern combinator is rotatePattern.
 * test/integration/package.test.ts gates both halves: that every starred
 * module stays fully reachable, and that the source barrel and the built
 * bundle export the same things.
 */
export {
  fromArray,
  seq,
  gates,
  stack,
  every,
  sometimes,
  fast,
  slow,
  rev,
  rotate as rotatePattern,
} from './seq/pattern';

/* dsp */
export * from './dsp/oscillators';
export * from './dsp/noise';
export * from './dsp/lfo';
export * from './dsp/wavetable';
export * from './dsp/filters';
export * from './dsp/envelopes';
export * from './dsp/fft';
export * from './dsp/delayline';
export * from './dsp/oversample';
export * from './dsp/waveshaper';
export * from './dsp/stft';
export * from './dsp/resonator';

/* engines */
export { vaEngine } from './engines/va';
export { fmEngine } from './engines/fm';
export { additiveEngine } from './engines/additive';
export { wavetableEngine, makeWavetableEngine } from './engines/wavetable';
export { kickEngine, snareEngine, hatEngine, clapEngine, tomEngine } from './engines/drums';
export { noiseEngine } from './engines/noisesynth';
export { pluckEngine } from './engines/pluck';
export { stringEngine, tubeEngine } from './engines/waveguide';
export { modalEngine } from './engines/modal';
export { westcoastEngine } from './engines/westcoast';
export { formantEngine } from './engines/formant';
export { granularEngine, makeGranularEngine } from './engines/granular';
export { harmonicEngine } from './engines/harmonic';
export { SamplerBank, makeSamplerEngine, SAMPLER_PARAMS, type SampleZone, type SampleZoneEnv } from './engines/sampler';
export * from './engines/soundfont';

/* effects */
export { delayDef, tapeDelayDef, multitapDef } from './fx/delay';
export { fdnDef } from './fx/reverb';
export { plateDef } from './fx/plate';
export { compressorDef, limiterDef, gateDef, transientDef } from './fx/dynamics';
export { chorusDef, flangerDef, phaserDef, tremoloDef, autopanDef, ringmodDef } from './fx/modfx';
export { freqshiftDef } from './fx/freqshift';
export * from './fx/spectral';
export * from './fx/eq';
export * from './fx/saturator';

/* analysis */
export * from './analysis/pitch';
export * from './analysis/onset';
export * from './analysis/chroma';
export * from './analysis/descriptors';
// curated: kWeightingCoeffs and BiquadCoeffs are the meter's internals
export { LoudnessMeter } from './analysis/loudness';
export * from './analysis/formants';

/* io */
export { encodeWav, decodeWav } from './io/wav';
// curated: encodeVlq and decodeVlq are the file format's internals
export {
  parseMidi,
  writeMidi,
  toScore,
  type MidiFileEvent,
  type ParsedMidi,
  type ParseMidiOptions,
  type ScoreNote,
} from './io/midifile';
export * from './io/webmidi';
// curated: the Ogg and Opus container plumbing behind encodeAudio stays internal
export { canEncode, encodeAudio, type EncodeCodec, type EncodeAudioOptions, type EncodedAudio } from './io/encode';
export { SoundFont } from './io/sf2';
// curated: sfzNoteValue is the parser's internal
export {
  parseSfz,
  type SfzLoopMode,
  type SfzEnvelope,
  type SfzRegion,
  type SfzFile,
  type IncludeResolver,
  type SfzParseOptions,
} from './io/sfz';

/* presets */
export { INSTRUMENT_PRESETS, getPreset, presetsByFamily, type InstrumentPreset, type InstrumentFamily } from './presets/instruments';

/* render */
export { renderOffline, type OfflineRenderOptions, type RenderedAudio } from './render/offline';
export { bankEngineResolver } from './render/banks';

/* kernel */
export { KernelEngine, internParam, type KernelIO } from './kernel/engine';
export { registerKernel, hasKernel, kernelEnv, type KernelLike, type KernelEnv, type KernelFactory } from './kernel/kernels';
export { SetupLog } from './kernel/setuplog';
export { createKernelNode, KERNEL_PROCESSOR_NAME } from './kernel/node';
export type { KernelMessage, KernelReply, FxSpec, MeterFrame, SamplerZoneData } from './kernel/messages';
