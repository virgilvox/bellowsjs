/*
 * Build-time configuration.
 *
 * Every option has a safe default, so a sketch that sets nothing gets
 * behaviour matching the TypeScript library. Override with -D flags
 * (PlatformIO build_flags) or by defining before including any bellows
 * header.
 *
 * BELLOWS_FAST_MATH
 *   0 (default) uses libm sinf/cosf/tanhf/expf/powf.
 *   1 uses the polynomial approximations in core/fastmath.h. Measured on
 *   Cortex-M7: the five libm calls pull in 5056 bytes of flash, the
 *   polynomials 196 bytes, and the polynomials are several times faster.
 *   Costs accuracy, so renders stop matching the JS bit for bit. Turn it
 *   on when flash or cycles are tight and the sound is what matters.
 *
 * BELLOWS_SAMPLE_RATE
 *   Default rate used by the template defaults that need to size buffers
 *   at compile time (delay lines, pluck loops). Runtime Init() still takes
 *   the real rate; this only sizes storage.
 *
 * BELLOWS_BLOCK_SIZE
 *   Default block length for the kernel. 128 matches the AudioWorklet
 *   quantum and the Teensy Audio Library block.
 *
 * BELLOWS_REAL
 *   The compute type: float (default) or double. Everything a unit computes
 *   and keeps from one sample to the next is `real`; what the TypeScript
 *   keeps in a Float32Array (audio buffers, delay lines) stays `float` in
 *   both. A microcontroller wants float, and the float build is the library
 *   as it always was. bellows-wasm builds double, where the TypeScript
 *   computes in double too, so the browser runs the TypeScript's arithmetic.
 *   Literals are written 0.5_r: float in one build, double in the other,
 *   folded at compile time in both. BELLOWS_FAST_MATH is float only.
 *
 * BELLOWS_BOUNDED_HIGH_FREQ
 *   0 (default) leaves BlepOsc as it always was. 1 compiles in the JS's
 *   bounded high frequency path (highFreq: 'additive'): BlepOsc gains
 *   SetHighFreq, and the VA, snare, hat, west coast and formant engines read
 *   bounded_high_freq from their Params. Off at run time even then, but it
 *   costs every oscillator 36 bytes of RAM and a sketch 1 to 5 KB of flash
 *   (the response table, and sinf and cosf where nothing else links them;
 *   measured on Cortex-M4 at -Os), so a board that does not ask for it does
 *   not carry it. bellows-wasm builds 1, in float and double.
 *
 * BELLOWS_WT_RUNTIME
 *   0 (default) plays the wavetable engine's default morph table out of
 *   dsp/wavetable_tables.h, generated at 512 points into flash: a constant
 *   costs a board no RAM and no boot time. 1 builds it on first use instead,
 *   at the TypeScript's 2048 points with the TypeScript's own fromFrames
 *   (dsp/wavetable_build.h), into about 420 KB of static storage, so a build where
 *   flash and RAM are the same memory does not ship 320 KB of table. Double
 *   build only. bellows-wasm's shipped module builds 1; a board leaves it 0.
 */
#pragma once

#include <math.h>
#include <stdint.h>

#ifndef BELLOWS_FAST_MATH
#define BELLOWS_FAST_MATH 0
#endif

#ifndef BELLOWS_SAMPLE_RATE
#define BELLOWS_SAMPLE_RATE 48000
#endif

#ifndef BELLOWS_BLOCK_SIZE
#define BELLOWS_BLOCK_SIZE 128
#endif

#ifndef BELLOWS_REAL
#define BELLOWS_REAL float
#endif

#ifndef BELLOWS_BOUNDED_HIGH_FREQ
#define BELLOWS_BOUNDED_HIGH_FREQ 0
#endif

#ifndef BELLOWS_WT_RUNTIME
#define BELLOWS_WT_RUNTIME 0
#endif

namespace bellows {

using real = BELLOWS_REAL;
static_assert(sizeof(real) == sizeof(float) || sizeof(real) == sizeof(double), "BELLOWS_REAL is float or double");
/* The double build mirrors the TypeScript where the float build takes a cheaper or exacter path
 * of its own (the uint32 phase counters below, for one). */
inline constexpr bool kRealIsDouble = sizeof(real) == sizeof(double);

/* 0.5_r: a literal of the compute type. */
constexpr real operator""_r(long double v) { return static_cast<real>(v); }
constexpr real operator""_r(unsigned long long v) { return static_cast<real>(v); }

/* At double the constants carry what the TypeScript's Math.PI, 2 * Math.PI, Math.SQRT1_2 and
 * Math.log() give; at float they round to the floats they always were. */
inline constexpr real kPi = 3.141592653589793_r;
inline constexpr real kTwoPi = 6.283185307179586_r;
inline constexpr real kSqrtHalf = 0.7071067811865476_r;
/* ln 3: the Adsr attack curve crosses 1.0 at exactly the attack time. */
inline constexpr real kLn3 = 1.0986122886681098_r;
/* ln 100: decay and release cover 99 percent of their span in the set time. */
inline constexpr real kLn100 = 4.605170185988092_r;
/* ln 1000: ExpDecay covers 60 dB in the set time. */
inline constexpr real kLn1000 = 6.907755278982137_r;

/* Branch-free clamp used everywhere in place of the JS clamp(). */
/*
 * Negated test, so a NaN takes the lo branch instead of passing through.
 *
 * `v < lo` and `v > hi` are both false for NaN, so the plain form returned
 * the NaN untouched and every caller that looked clamped was not. That is
 * how the delay line came to cast a NaN read position to an integer index,
 * which is undefined and on x86-64 produced a wild offset that no wrap could
 * fold back (see dsp/delayline.h). The clamps there and in Pluck::NoteOn were
 * fixed one at a time; this is the same fault at the root, so the next unit
 * that clamps a float and then uses it as an index does not reintroduce it.
 *
 * For finite v the two forms are identical, including -0.0f, so nothing that
 * was working changes: every parity row is unmoved, checked.
 */
inline constexpr real Clamp(real v, real lo, real hi) {
  return !(v >= lo) ? lo : (v > hi ? hi : v);
}

/*
 * A sample rate a unit can actually compute with.
 *
 * Every Init() here turns its rate into coefficients, usually through an
 * exponential, and a rate that is not finite and positive makes all of them
 * NaN. That is defined behaviour and it is worse than a crash: the unit emits
 * NaN onto the bus, everything summed after it becomes NaN, and there is no
 * error and no recovery for the rest of the session. Callers reach it the
 * ordinary way, by reading the rate back from an SDK query that failed, which
 * is what docs/HARDWARE.md and platform/README.md both tell them to do.
 *
 * `sr > 0` is already false for NaN, and the upper bound excludes an infinity
 * without needing isfinite in a constexpr context. Measured: with this in
 * place, eight classes stopped putting NaN on the bus at a NaN rate.
 *
 * Use the value this returns for EVERY coefficient. Guarding the member and
 * then seeding coefficients from the raw argument leaves exactly the fault
 * the guard was added for, which is the mistake Tube made first.
 */
inline constexpr real kMaxSampleRate = 1.0e7_r;

inline constexpr real SafeRate(real sr, real fallback) {
  return (sr > 0.0_r && sr < kMaxSampleRate) ? sr : fallback;
}

inline constexpr int ClampI(int v, int lo, int hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

/*
 * Fixed point phase, for anything that accumulates a position in a cycle.
 *
 * A float accumulator loses part of every increment to rounding as it
 * approaches 1.0, and the loss is systematic rather than random, so the
 * error grows with the length of the note instead of averaging out. The
 * TypeScript accumulates in double, where the same rounding is about 2^29
 * times smaller, so a float accumulator here reads as a slow timing
 * divergence from the reference rather than as anything wrong on its own.
 * Measured, that was the whole of the chorus parity gap: 4e-2 with the
 * modulation running against 6.3e-6 with it switched off.
 *
 * A uint32 counter over one cycle removes it. The wrap is the natural
 * unsigned overflow, so the accumulator itself needs neither a compare nor
 * a branch, and the increment is exact for the life of the note. Lfo still
 * tests for the wrap, because its sample-and-hold has to draw on one, so
 * the saving there is the exactness rather than the branch; SineCarrier
 * has no such test and drops the compare entirely.
 *
 * What is left against the double reference is not zero. The increment is
 * rounded once, to within half of 2^-32 of a cycle, and that error is a
 * fixed frequency offset, so accumulated phase still drifts linearly with
 * the length of the note, about 128 times more slowly than the float
 * accumulator did. The readout is also quantised: converting a counter
 * near 2^32 to float keeps 24 bits. Neither accumulates the way the old
 * error did, which is what the parity rows show.
 */
inline constexpr float kPhaseToUnit = 2.32830643653870e-10f; /* 1 / 2^32 */
inline constexpr float kPhaseScale = 4294967296.0f;          /* 2^32 */

/*
 * Cycles per sample to a phase increment.
 *
 * All of this is single precision on purpose. An earlier revision computed
 * it in double on the grounds that a setter is not the audio path, which
 * was wrong twice over: engines/formant.h calls SetFreq once per sample to
 * apply vibrato, so it IS the audio path there; and on a single-precision
 * part the double pulled in soft-float, costing 2560 bytes of flash on the
 * modfx sketch for Cortex-M4 against 208 for Cortex-M7. The double bought
 * nothing anyway. Multiplying a float by 2^32 only moves the exponent, so
 * the product is exact, and adding 0.5 rounds where a fractional part can
 * still exist (below 2^24) and is a harmless no-op above it, where the
 * product is already an even integer.
 */
inline uint32_t PhaseIncrement(float cycles_per_sample) {
  if (!(cycles_per_sample > 0.0f)) return 0u;
  /* 0.5 cycles per sample is Nyquist and every caller clamps there, so the
   * increment cannot exceed 2^31. Saturating at 0xFFFFFFFF would be the one
   * value the wrap detector cannot see, because adding it can never carry. */
  const float clamped = cycles_per_sample > 0.5f ? 0.5f : cycles_per_sample;
  return static_cast<uint32_t>(clamped * kPhaseScale + 0.5f);
}

/*
 * A cycle position to a phase counter, mirroring the JS phase - floor(phase).
 *
 * A tiny negative input rounds its fraction up to exactly 1.0f, and the
 * guard sends that to 0. That is the right answer rather than a lost case:
 * the counter is modulo one cycle, so a whole cycle and none of one are the
 * same position, and the two differ by less than the counter can represent.
 */
inline uint32_t PhaseFromCycles(float phase) {
  const float frac = phase - floorf(phase);
  if (!(frac > 0.0f) || frac >= 1.0f) return 0u;
  return static_cast<uint32_t>(frac * kPhaseScale);
}

/*
 * A position in a cycle that advances by a fixed increment every sample.
 *
 * The float build counts it in uint32 as above: exact, branch free, the
 * same instructions and RAM the units always had. The double build keeps
 * the TypeScript's own phase, a double that wraps by subtracting 1, so it
 * computes what the JS computes. Callers clamp the increment as the JS
 * does; Increment() in the float build still saturates at Nyquist.
 */
namespace phase_detail {
template <bool kDouble>
struct CyclePhase;

template <>
struct CyclePhase<false> {
  uint32_t p = 0u, inc = 0u;
  void SetIncrement(real cycles_per_sample) { inc = PhaseIncrement(cycles_per_sample); }
  void Set(real phase) { p = PhaseFromCycles(phase); }
  real Value() const { return static_cast<real>(p) * kPhaseToUnit; }
  /* the phase as a fraction of 2^32 */
  uint32_t Bits() const { return p; }
  /* true when this step wrapped past the end of the cycle */
  bool Advance() {
    const uint32_t prev = p;
    p += inc;
    return p < prev;
  }
};

template <>
struct CyclePhase<true> {
  real p = 0.0_r, inc = 0.0_r;
  void SetIncrement(real cycles_per_sample) { inc = cycles_per_sample; }
  void Set(real phase) { p = phase - floor(phase); }
  real Value() const { return p; }
  uint32_t Bits() const { return static_cast<uint32_t>(p * 4294967296.0_r); }
  bool Advance() {
    p += inc;
    if (p >= 1.0_r) {
      p -= 1.0_r;
      return true;
    }
    return false;
  }
};
}  // namespace phase_detail

using CyclePhase = phase_detail::CyclePhase<kRealIsDouble>;

/* The same, for a phase whose increment changes every sample (a pitch sweep,
 * vibrato), so it keeps no increment of its own. */
namespace phase_detail {
template <bool kDouble>
struct SweptPhase;

template <>
struct SweptPhase<false> {
  uint32_t p = 0u;
  void Set(real phase) { p = PhaseFromCycles(phase); }
  real Value() const { return static_cast<real>(p) * kPhaseToUnit; }
  void Advance(real cycles) { p += PhaseIncrement(cycles); }
};

template <>
struct SweptPhase<true> {
  real p = 0.0_r;
  void Set(real phase) { p = phase - floor(phase); }
  real Value() const { return p; }
  void Advance(real cycles) {
    p += cycles;
    if (p >= 1.0_r) p -= 1.0_r;
  }
};
}  // namespace phase_detail

using SweptPhase = phase_detail::SweptPhase<kRealIsDouble>;

/* A phase with a signed increment that wraps both ways, the JS
 * phase -= Math.floor(phase); in uint32 the wrap is the overflow either way. */
namespace phase_detail {
template <bool kDouble>
struct WrappedPhase;

template <>
struct WrappedPhase<false> {
  uint32_t p = 0u, inc = 0u;
  void SetIncrement(real cycles) { inc = cycles >= 0.0_r ? PhaseIncrement(cycles) : 0u - PhaseIncrement(-cycles); }
  void Reset() { p = 0u; }
  real Value() const { return static_cast<real>(p) * kPhaseToUnit; }
  void Advance() { p += inc; }
};

template <>
struct WrappedPhase<true> {
  real p = 0.0_r, inc = 0.0_r;
  void SetIncrement(real cycles) { inc = cycles; }
  void Reset() { p = 0.0_r; }
  real Value() const { return p; }
  void Advance() {
    p += inc;
    p -= floor(p);
  }
};
}  // namespace phase_detail

using WrappedPhase = phase_detail::WrappedPhase<kRealIsDouble>;

}  // namespace bellows
