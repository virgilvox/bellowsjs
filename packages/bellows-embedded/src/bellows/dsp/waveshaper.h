/* Transcription of src/dsp/waveshaper.ts.
 *
 * Memoryless shaping primitives. Free functions so they inline into a
 * per-sample loop, usually behind an oversampler. TableShaper evaluates
 * an arbitrary transfer curve over [-1, 1]; the caller owns the table, so
 * it can live in flash. */
#pragma once
#include "bellows/config.h"
#include "bellows/core/fastmath.h"

namespace bellows {

/* tanh saturation normalized so an input of 1 maps to 1 at any drive.
 * Low drive approaches identity, high drive approaches a hard clip. */
inline real TanhShape(real x, real drive) {
  if (drive < 1e-6_r) return x;
  return fm::Tanh(x * drive) / fm::Tanh(drive);
}

/* Cubic soft clip: 1.5x - 0.5x^3 inside [-1, 1], flat outside.
 * Continuous first derivative at the clip points, small-signal gain 1.5. */
inline real SoftClip(real x) {
  if (x <= -1.0_r) return -1.0_r;
  if (x >= 1.0_r) return 1.0_r;
  return x * (1.5_r - 0.5_r * x * x);
}

inline real HardClip(real x) { return x < -1.0_r ? -1.0_r : (x > 1.0_r ? 1.0_r : x); }

/* Triangle wavefolder. Scales by gain, then reflects anything outside
 * [-1, 1] back into range, repeatedly. Identity while |x * gain| <= 1. */
inline real Foldback(real x, real gain) {
  real t = x * gain + 1.0_r;
  t = t - 4.0_r * fm::Floor(t * 0.25_r); /* positive modulo 4 */
  return t < 2.0_r ? t - 1.0_r : 3.0_r - t;
}

/* Table-driven shaper: x in [-1, 1] linearly interpolated, clamped
 * outside. The table is not owned, so pass a constexpr array in flash. */
class TableShaper {
 public:
  void Init(const float* table, int len) {
    table_ = table;
    last_ = len - 1;
  }

  inline real Process(real x) const {
    real t = (x + 1.0_r) * 0.5_r * static_cast<real>(last_);
    if (t <= 0.0_r) return table_[0];
    if (t >= static_cast<real>(last_)) return table_[last_];
    int i = static_cast<int>(t);
    real f = t - static_cast<real>(i);
    real a = table_[i];
    return a + f * (table_[i + 1] - a);
  }

 private:
  const float* table_ = nullptr;
  int last_ = 0;
};

}  // namespace bellows
