/* Transcription of src/dsp/oscillators.ts. The Kaiser-sinc BLEP/BLAMP
 * residual tables live in flash (blep_tables.h, 16 KB of const f32)
 * instead of being built into RAM at module load as the JS does. */
#pragma once
#include <math.h>
#include "bellows/core/fastmath.h"
#include "bellows/dsp/blep_tables.h"

namespace bellows {

enum class BlepShape { kSaw, kSquare, kTriangle, kSine };

class BlepOsc {
 public:
  void Init(real sample_rate) { sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE)); }
  void SetShape(BlepShape s) { shape_ = s; }
  void SetFreq(real hz) {
    real d = hz / sr_;
    dt_ = d < 0.0_r ? 0.0_r : (d > 0.49_r ? 0.49_r : d);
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
  }
  void SetPulseWidth(real pw) { pw_ = pw < 0.01_r ? 0.01_r : (pw > 0.99_r ? 0.99_r : pw); }
  void Reset(real phase = 0.0_r) { phase_ = phase - fm::Floor(phase); }

  /* Runtime shape, chosen with SetShape. Identical arithmetic to the four
   * methods below, which is where it dispatches. */
  inline real Process() {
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
    const real t = phase_, dt = dt_;
    real y = 2.0_r * t - 1.0_r;
    if (dt > 0.0_r) y += SumBlep(t, -2.0_r);
    phase_ += dt;
    if (phase_ >= 1.0_r) phase_ -= 1.0_r;
    return y;
  }

  inline real ProcessSquare() {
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
};

class SineOsc {
 public:
  void Init(real sample_rate) { sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE)); }
  void SetFreq(real hz) {
    real d = hz / sr_;
    dt_ = d < 0.0_r ? 0.0_r : (d > 0.5_r ? 0.5_r : d);
  }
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
