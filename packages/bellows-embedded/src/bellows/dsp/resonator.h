/* Transcription of src/dsp/resonator.ts.
 *
 * Klatt's digital resonator and antiresonator (Klatt 1980, JASA 67(3),
 * Eqs. (1), (2), (4) and (5)), the two building blocks of a cascade formant
 * synthesizer.
 *
 *   Resonator:     y[n] = A x[n] + B y[n-1] + C y[n-2]
 *   AntiResonator: y[n] = A' x[n] + B' x[n-1] + C' x[n-2]
 *
 * with C = -exp(-2 pi bw T), B = 2 exp(-pi bw T) cos(2 pi f T), A = 1 - B - C,
 * and A' = 1/A, B' = -B/A, C' = -C/A, the exact inverse at unity DC gain.
 * The derivation, the misprint in the paper's Eq. (5), where the peak lands,
 * and the fitted higher-pole correction table are all in the TypeScript's
 * header comment; this file keeps the code and the figures it depends on.
 *
 * Same policies as the JS: frequency clamped to [0, 0.45 fs], bandwidth to
 * [1 Hz, fs]; a Set with a non-finite argument is ignored and the last good
 * setting kept (one NaN coefficient would latch into the recursion for
 * good); Next treats a non-finite input as 0. State and coefficients are
 * `real`, buffers `float`, so the double build computes the TypeScript's
 * samples (test/analysis.mjs in bellows-wasm). One addition: Init takes the
 * rate through SafeRate, as every unit here does, where the JS takes it as
 * given; for any finite positive rate the two agree.
 */
#pragma once
#include <math.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"

namespace bellows {

/* Highest centre frequency, as a fraction of the sample rate. */
inline constexpr real kResonatorMaxFreq = 0.45_r;
/* Narrowest bandwidth in Hz. Any positive bandwidth is stable; this keeps the peak finite. */
inline constexpr real kResonatorMinBw = 1.0_r;

namespace resonator_detail {

struct Coefs {
  real a = 1.0_r, b = 0.0_r, c = 0.0_r;
};

/* 1 - exp(-x) for x >= 0 without the cancellation of the subtraction near 0: the series below
 * 0.1, where its first dropped term is under 1e-7 of the sum. */
inline real OneMinusExpNeg(real x) {
  if (x < 0.1_r) return x * (1.0_r - 0.5_r * x * (1.0_r - (x / 3.0_r) * (1.0_r - 0.25_r * x)));
  return 1.0_r - fm::Exp(-x);
}

inline void KlattCoefs(Coefs* out, real sample_rate, real freq_hz, real bw_hz) {
  const real f = Clamp(freq_hz, 0.0_r, kResonatorMaxFreq * sample_rate);
  /* up to the rate itself, past which the pole radius exp(-pi) is already 0.04 */
  const real bw = Clamp(bw_hz, kResonatorMinBw, sample_rate);
  const real r = fm::Exp((-kPi * bw) / sample_rate);
  out->c = -r * r;
  out->b = 2.0_r * r * fm::Cos((2.0_r * kPi * f) / sample_rate);
  if constexpr (kRealIsDouble) {
    /* the TypeScript's form, so the double build plays its samples */
    out->a = 1.0_r - out->b - out->c;
  } else {
    /* In float, 1 - b - c cancels to nothing near 0 Hz with a narrow band (f 0, bw 1 at 44.1
     * kHz: A is 5e-9, float makes it 0, the resonator goes silent and the anti-resonator divides
     * by zero). The same A as (1 - r)^2 + 4 r sin^2(pi f / sr) has no subtraction to lose. */
    const real m = OneMinusExpNeg((kPi * bw) / sample_rate);
    const real s = fm::Sin((kPi * f) / sample_rate);
    out->a = m * m + 4.0_r * r * s * s;
  }
}

}  // namespace resonator_detail

/*
 * Fixed resonators to add after R5 of a five-formant cascade so its spectrum
 * matches the same cascade at Klatt's 10 kHz: `stages` identical resonators
 * at `hz`, `bw` wide, for a tract whose F5 is 4500 Hz (scale both by
 * F5 / 4500 for a shorter one). Fitted, not derived: the table and its
 * measured errors are in resonator.ts.
 */
struct HigherPoleCorrection {
  int stages;
  real hz;
  real bw;
};

/* The higher-pole correction a five-formant Klatt cascade needs at this rate. */
inline HigherPoleCorrection HigherPoleCorrectionFor(real sample_rate) {
  if (sample_rate >= 64000.0_r) return {5, 5300.0_r, 1500.0_r};
  if (sample_rate >= 40000.0_r) return {5, 5400.0_r, 1500.0_r};
  if (sample_rate >= 28000.0_r) return {4, 5500.0_r, 1000.0_r};
  if (sample_rate >= 19000.0_r) return {2, 4700.0_r, 750.0_r};
  if (sample_rate >= 14000.0_r) return {1, 4600.0_r, 500.0_r};
  return {0, 4500.0_r, 1000.0_r};
}

class Resonator {
 public:
  /* Starts as Klatt's neutral F1: 500 Hz, 50 Hz wide. */
  void Init(real sample_rate) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    y1_ = 0.0_r;
    y2_ = 0.0_r;
    Set(500.0_r, 50.0_r);
  }

  /* Centre frequency in [0, 0.45 fs] and bandwidth in [1 Hz, fs]. Non-finite calls are ignored. */
  void Set(real freq_hz, real bw_hz) {
    if (!isfinite(freq_hz) || !isfinite(bw_hz)) return;
    resonator_detail::KlattCoefs(&k_, sr_, freq_hz, bw_hz);
  }

  inline real Next(real x) {
    if (!isfinite(x)) x = 0.0_r;
    const real y = k_.a * x + k_.b * y1_ + k_.c * y2_;
    y2_ = y1_;
    y1_ = y;
    return y;
  }

  /* Filter buf[from, to) in place. */
  void Process(float* buf, int from, int to) {
    for (int i = from; i < to; ++i) buf[i] = Next(buf[i]);
  }

  /* Zero a state that has decayed under 1e-30, before it reaches the subnormal range. */
  void Flush() {
    if (y1_ < 1e-30_r && y1_ > -1e-30_r && y2_ < 1e-30_r && y2_ > -1e-30_r) {
      y1_ = 0.0_r;
      y2_ = 0.0_r;
    }
  }

  void Reset() {
    y1_ = 0.0_r;
    y2_ = 0.0_r;
  }

 private:
  real sr_ = static_cast<real>(BELLOWS_SAMPLE_RATE);
  resonator_detail::Coefs k_;
  real y1_ = 0.0_r, y2_ = 0.0_r;
};

class AntiResonator {
 public:
  /* Starts at Klatt's resting nasal zero, 250 Hz and 100 Hz wide (Table I, FNZ and BNZ). */
  void Init(real sample_rate) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    x1_ = 0.0_r;
    x2_ = 0.0_r;
    Set(250.0_r, 100.0_r);
  }

  /* Same ranges as Resonator::Set. Non-finite calls are ignored. */
  void Set(real freq_hz, real bw_hz) {
    if (!isfinite(freq_hz) || !isfinite(bw_hz)) return;
    resonator_detail::Coefs k;
    resonator_detail::KlattCoefs(&k, sr_, freq_hz, bw_hz);
    /* A = (1 - r)^2 + 2r(1 - cos) > 0 for every r < 1; a setting whose A still rounds to zero
     * keeps the last one rather than dividing by it */
    if (!(k.a > 0.0_r)) return;
    a0_ = 1.0_r / k.a;
    a1_ = -k.b / k.a;
    a2_ = -k.c / k.a;
  }

  inline real Next(real x) {
    if (!isfinite(x)) x = 0.0_r;
    const real y = a0_ * x + a1_ * x1_ + a2_ * x2_;
    x2_ = x1_;
    x1_ = x;
    return y;
  }

  /* Filter buf[from, to) in place. */
  void Process(float* buf, int from, int to) {
    for (int i = from; i < to; ++i) buf[i] = Next(buf[i]);
  }

  void Reset() {
    x1_ = 0.0_r;
    x2_ = 0.0_r;
  }

 private:
  real sr_ = static_cast<real>(BELLOWS_SAMPLE_RATE);
  real a0_ = 1.0_r, a1_ = 0.0_r, a2_ = 0.0_r;
  real x1_ = 0.0_r, x2_ = 0.0_r;
};

}  // namespace bellows
