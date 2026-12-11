/* Transcription of src/dsp/oscillators.ts. The Kaiser-sinc BLEP/BLAMP
 * residual tables live in flash (blep_tables.h, 16 KB of const f32)
 * instead of being built into RAM at module load as the JS does.
 *
 * The bounded high frequency path (the JS's highFreq: 'additive', which an
 * engine takes as boundedHighFreq in its params record) is here too when
 * BELLOWS_BOUNDED_HIGH_FREQ is 1 (bellows/config.h), and off at run time
 * unless SetHighFreq turns it on: at and above kBlepSwitchDt the oscillator
 * sums the harmonics under Nyquist, each scaled by the kernel's own response
 * (kBlepResp), in place of the residual sum. With the flag 0, the default,
 * BlepOsc is the oscillator it was before the path existed, byte for byte. */
#pragma once
#include <math.h>
#include "bellows/core/fastmath.h"
#include "bellows/dsp/blep_tables.h"

namespace bellows {

enum class BlepShape { kSaw, kSquare, kTriangle, kSine };

#if BELLOWS_BOUNDED_HIGH_FREQ
/* What the oscillator does above the crossover: kBlep pays the residual sum
 * at every pitch and is the default, kAdditive sums the harmonics instead. */
enum class BlepHighFreq { kBlep, kAdditive };

/* blepOptionsFromParams: an engine's boundedHighFreq, read as the JS reads
 * it (any value that is true in JavaScript, so not 0 and not NaN). */
inline BlepHighFreq BlepHighFreqFrom(real bounded) {
  return bounded == bounded && bounded != 0.0_r ? BlepHighFreq::kAdditive : BlepHighFreq::kBlep;
}
#endif

class BlepOsc {
 public:
  void Init(real sample_rate) { sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE)); }
#if BELLOWS_BOUNDED_HIGH_FREQ
  void SetShape(BlepShape s) {
    shape_ = s;
    UpdateSeries();
  }
  /* The JS chooses this at construction; set it before playing. The bounded
   * path follows the shape SetShape named, so the Process<Shape> methods
   * below take it only when that is the shape they play. */
  void SetHighFreq(BlepHighFreq m) {
    resp_ = m == BlepHighFreq::kAdditive ? kBlepResp : nullptr;
    UpdateSeries();
  }
#else
  void SetShape(BlepShape s) { shape_ = s; }
#endif
  /* clamp(hz / sampleRate, 0, 0.49) as the JS writes it: a NaN lands on 0
   * and the oscillator holds still, where the two ternaries this replaced
   * let it through to the phase and every sample after it was NaN. */
  void SetFreq(real hz) {
    dt_ = Clamp(hz / sr_, 0.0_r, 0.49_r);
    /* The residual sum needs (x - m) / dt once per EDGE, and dt does not
     * change inside that loop, so the reciprocal is taken here instead.
     * Without -ffast-math the compiler will not do this for you: it is not
     * an IEEE-preserving transform. Compiled for Cortex-M7 at -Os it
     * removes the one vdiv.f32 from the loop and puts a vmul in its place,
     * and vdiv is roughly fourteen cycles and unpipelined against one to
     * three for vmul. The instruction count does not move, so the win is
     * latency rather than size, and it is NOT measured: nothing here has
     * run on a board. The bring-up sketch's per-stage CPU readout is where
     * it gets confirmed or dropped. The double build divides, as the JS
     * does, so its edges land on the JS's bits. */
    inv_dt_ = dt_ > 0.0_r ? 1.0_r / dt_ : 0.0_r;
#if BELLOWS_BOUNDED_HIGH_FREQ
    UpdateBandLimit();
#endif
  }
  void SetPulseWidth(real pw) {
    pw_ = pw < 0.01_r ? 0.01_r : (pw > 0.99_r ? 0.99_r : pw);
#if BELLOWS_BOUNDED_HIGH_FREQ
    UpdateSeries();
#endif
  }
  void Reset(real phase = 0.0_r) { phase_ = phase - fm::Floor(phase); }

  /* Runtime shape, chosen with SetShape. Identical arithmetic to the four
   * methods below, which is where it dispatches. */
  inline real Process() {
#if BELLOWS_BOUNDED_HIGH_FREQ
    if (additive_) return Additive();
#endif
    switch (shape_) {
      case BlepShape::kSaw: return ProcessSaw();
      case BlepShape::kSquare: return ProcessSquare();
      case BlepShape::kTriangle: return ProcessTriangle();
      case BlepShape::kSine: return ProcessSine();
    }
    /* An enum value outside the four still advances the phase, which is
     * what the old switch did by falling out of its default-less body. */
    phase_ += dt_;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return 0.0_r;
  }

  /*
   * One shape, fixed at the call site. Same arithmetic as Process(), and
   * the reason to prefer one is the linker rather than the cycles.
   *
   * Process() names every shape, so any program that calls it keeps both
   * residual tables, 16 KB, even if it only ever plays a saw. Calling
   * ProcessSaw() instead leaves the BLAMP path unreferenced and
   * --gc-sections drops the table with it. This is the rule that keeps
   * this library small (docs/HARDWARE.md, rule 2) applied one level down:
   * a runtime switch over shapes costs the same thing a runtime registry
   * of engines costs, for the same reason, just at a smaller scale.
   *
   * SetShape is ignored by these, by definition. Mixing them with
   * Process() on one instance is legal and does what it looks like.
   */
  inline real ProcessSaw() {
#if BELLOWS_BOUNDED_HIGH_FREQ
    if (additive_ && shape_ == BlepShape::kSaw) return Additive();
#endif
    const real t = phase_, dt = dt_;
    real y = 2.0_r * t - 1.0_r;
    if (dt > 0.0_r) y += SumBlep(t, -2.0_r);
    phase_ += dt;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return y;
  }

  inline real ProcessSquare() {
#if BELLOWS_BOUNDED_HIGH_FREQ
    if (additive_ && shape_ == BlepShape::kSquare) return Additive();
#endif
    const real t = phase_, dt = dt_;
    real y = t < pw_ ? 1.0_r : -1.0_r;
    if (dt > 0.0_r) {
      y += SumBlep(t, 2.0_r);
      y += SumBlep(t - pw_, -2.0_r);
    }
    phase_ += dt;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return y;
  }

  inline real ProcessTriangle() {
#if BELLOWS_BOUNDED_HIGH_FREQ
    if (additive_ && shape_ == BlepShape::kTriangle) return Additive();
#endif
    const real t = phase_, dt = dt_;
    real y = t < 0.5_r ? 4.0_r * t - 1.0_r : 3.0_r - 4.0_r * t;
    if (dt > 0.0_r) {
      const real mu = 8.0_r * dt;
      y += SumBlamp(t, mu);
      y += SumBlamp(t - 0.5_r, -mu);
    }
    phase_ += dt;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return y;
  }

  inline real ProcessSine() {
    const real y = fm::Sin(kTwoPi * phase_);
    phase_ += dt_;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return y;
  }

 private:
#if BELLOWS_BOUNDED_HIGH_FREQ
  /* The harmonic sum in place of the residual sum, then the phase step. */
  inline real Additive() {
    const real y = HarmonicSum(phase_);
    phase_ += dt_;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return y;
  }

  /* One sine and one cosine, then the angle addition recurrence, so the
   * transcendentals do not grow with the harmonic count. A coefficient is
   * the ideal series' term times the kernel's gain at that harmonic, taken
   * here rather than stored, which is the same product the JS stores. */
  real HarmonicSum(real t) const {
    const real th = kTwoPi * t;
    const real c1 = fm::Cos(th);
    const real s1 = fm::Sin(th);
    real c = c1, s = s1, y = base_dc_;
    for (int n = 0; n < harmonics_; ++n) {
      const real cc = base_cos_[n] * gain_[n];
      const real ss = base_sin_[n] * gain_[n];
      y += cc * c + ss * s;
      const real nc = c * c1 - s * s1;
      s = s * c1 + c * s1;
      c = nc;
    }
    return y;
  }

  /* The ideal waveform's Fourier series, which depends on the shape and the
   * pulse width only, so a frequency change never recomputes it (the formant
   * engine moves the frequency every sample). Sine has no harmonics to alias
   * and stays on its own path. */
  void UpdateSeries() {
    if (!resp_) return;
    base_dc_ = 0.0_r;
    for (int n = 0; n < kBlepMaxHarmonics; ++n) base_cos_[n] = base_sin_[n] = 0.0_r;
    switch (shape_) {
      case BlepShape::kSaw:
        /* 2t - 1 has the series -(2 / pi) * sum sin(2 pi n t) / n */
        for (int n = 1; n <= kBlepMaxHarmonics; ++n) base_sin_[n - 1] = -2.0_r / (kPi * static_cast<real>(n));
        break;
      case BlepShape::kSquare:
        /* duty pw: mean 2 pw - 1, then the pulse train's coefficients */
        base_dc_ = 2.0_r * pw_ - 1.0_r;
        for (int n = 1; n <= kBlepMaxHarmonics; ++n) {
          const real a = kTwoPi * static_cast<real>(n) * pw_;
          base_cos_[n - 1] = (2.0_r * fm::Sin(a)) / (kPi * static_cast<real>(n));
          base_sin_[n - 1] = (2.0_r * (1.0_r - fm::Cos(a))) / (kPi * static_cast<real>(n));
        }
        break;
      case BlepShape::kTriangle:
        /* -1 at phase 0 rising to +1 at a half: odd cosines falling as 1 / n^2 */
        for (int n = 1; n <= kBlepMaxHarmonics; n += 2)
          base_cos_[n - 1] = (-8.0_r / (kPi * kPi * static_cast<real>(n))) / static_cast<real>(n);
        break;
      default:
        break;
    }
    UpdateBandLimit();
  }

  /* Whether the harmonic sum runs at this dt, and if it does, the kernel's
   * gain at each harmonic under Nyquist. The switch is hard, with every
   * harmonic scaled as the residual path scales it, so there is nothing to
   * crossfade (src/dsp/oscillators.ts says why). */
  void UpdateBandLimit() {
    if (!resp_ || shape_ == BlepShape::kSine || dt_ < kBlepSwitchDt) {
      additive_ = false;
      return;
    }
    additive_ = true;
    const int fit = static_cast<int>(fm::Floor(0.5_r / dt_));
    harmonics_ = static_cast<int8_t>(fit < kBlepMaxHarmonics ? fit : kBlepMaxHarmonics);
    for (int n = 1; n <= harmonics_; ++n) gain_[n - 1] = KernelGain(static_cast<real>(n) * dt_);
  }

  /* The kernel's gain at f cycles per sample, linearly interpolated. */
  real KernelGain(real f) const {
    if (f <= 0.0_r) return 1.0_r;
    if (f >= 0.5_r) return 0.0_r;
    const real pos = (f / 0.5_r) * static_cast<real>(kBlepRespLen - 1);
    const int i = static_cast<int>(fm::Floor(pos));
    if (i >= kBlepRespLen - 1) return resp_[kBlepRespLen - 1];
    const real frac = pos - static_cast<real>(i);
    return resp_[i] + (resp_[i + 1] - resp_[i]) * frac;
  }
#endif

  static inline real BlepResidual(real d) {
    real pos = (d + kBlepKernelHalf) * kBlepTableRes;
    int i = static_cast<int>(fm::Floor(pos));
    if (i < 0 || i >= kBlepTableLen - 1) return 0.0_r;
    real f = pos - static_cast<real>(i);
    real v = kBlepStep[i] + (kBlepStep[i + 1] - kBlepStep[i]) * f;
    return v - (d >= 0.0_r ? 1.0_r : 0.0_r);
  }

  static inline real BlampResidual(real d) {
    real pos = (d + kBlepKernelHalf) * kBlepTableRes;
    int i = static_cast<int>(fm::Floor(pos));
    if (i < 0 || i >= kBlepTableLen - 1) return 0.0_r;
    real f = pos - static_cast<real>(i);
    return kBlepRamp[i] + (kBlepRamp[i + 1] - kBlepRamp[i]) * f;
  }

  inline real SumBlep(real x, real height) const {
    real dt = dt_;
    real w = kBlepKernelHalf * dt;
    int lo = static_cast<int>(fm::Ceil(x - w));
    int hi = static_cast<int>(fm::Floor(x + w));
    real y = 0.0_r;
    for (int m = lo; m <= hi; ++m) y += height * BlepResidual(kRealIsDouble ? (x - static_cast<real>(m)) / dt : (x - static_cast<real>(m)) * inv_dt_);
    return y;
  }

  inline real SumBlamp(real x, real mu) const {
    real dt = dt_;
    real w = kBlepKernelHalf * dt;
    int lo = static_cast<int>(fm::Ceil(x - w));
    int hi = static_cast<int>(fm::Floor(x + w));
    real y = 0.0_r;
    for (int m = lo; m <= hi; ++m) y += mu * BlampResidual(kRealIsDouble ? (x - static_cast<real>(m)) / dt : (x - static_cast<real>(m)) * inv_dt_);
    return y;
  }

  real sr_ = 48000.0_r, phase_ = 0.0_r, dt_ = 0.0_r, inv_dt_ = 0.0_r, pw_ = 0.5_r;
  BlepShape shape_ = BlepShape::kSaw;
#if BELLOWS_BOUNDED_HIGH_FREQ
  /* The bounded path: resp_ is the response table while it is on, null off. */
  const real* resp_ = nullptr;
  real base_dc_ = 0.0_r;
  real base_cos_[kBlepMaxHarmonics] = {};
  real base_sin_[kBlepMaxHarmonics] = {};
  real gain_[kBlepMaxHarmonics] = {};
  int8_t harmonics_ = 0;
  bool additive_ = false;
#endif
};

class SineOsc {
 public:
  void Init(real sample_rate) { sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE)); }
  /* clamp(hz / sampleRate, 0, 0.5): a NaN frequency holds the phase. */
  void SetFreq(real hz) { dt_ = Clamp(hz / sr_, 0.0_r, 0.5_r); }
  void Reset(real phase = 0.0_r) { phase_ = phase - fm::Floor(phase); }
  inline real Process() {
    real y = fm::Sin(kTwoPi * phase_);
    phase_ += dt_;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return y;
  }
  inline real ProcessPm(real pm) {
    real y = fm::Sin(kTwoPi * phase_ + pm);
    phase_ += dt_;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return y;
  }

 private:
  real sr_ = 48000.0_r, phase_ = 0.0_r, dt_ = 0.0_r;
};

}  // namespace bellows
