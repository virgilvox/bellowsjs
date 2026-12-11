/* Transcription of src/dsp/filters.ts: Svf (Simper trapezoidal SVF),
 * LadderFilter (Huovilainen, 2x internal), OnePole, DcBlocker.
 *
 * Each is its own header-visible class with no virtuals and no shared
 * base, so pulling in Svf never drags LadderFilter into the link.
 *
 * Non-finite values, as the TypeScript treats them: every setter ignores
 * a call carrying a non-finite argument and keeps the last good setting
 * (these are recursive units, and one NaN coefficient would reach a state
 * variable and stay there), in both builds, as Adsr::Set does. The double
 * build also reads a non-finite input sample as 0, as the TypeScript's
 * next() does; the float build leaves that test off its audio path. */
#pragma once
#include <math.h>
#include "bellows/core/fastmath.h"

namespace bellows {

namespace filter_detail {
/* The TypeScript's `if (!Number.isFinite(x)) x = 0` at a filter's input, in the double build. */
inline real FiniteIn(real x) {
  if constexpr (kRealIsDouble) {
    return isfinite(x) ? x : 0.0_r;
  } else {
    return x;
  }
}
}  // namespace filter_detail

enum class SvfMode { kLp, kHp, kBp, kNotch, kPeak, kAllpass, kBell, kLowShelf, kHighShelf };

class Svf {
 public:
  void Init(real sample_rate) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    Update();
  }

  void SetMode(SvfMode m) {
    mode_ = m;
    Update();
  }

  void Set(real cutoff_hz, real q, real gain_db = 0.0_r) {
    if (!isfinite(cutoff_hz) || !isfinite(q) || !isfinite(gain_db)) return;
    fc_ = cutoff_hz;
    q_ = q;
    gain_db_ = gain_db;
    Update();
  }

  inline real Process(real x) {
    x = filter_detail::FiniteIn(x);
    real v3 = x - ic2_;
    real v1 = a1_ * ic1_ + a2_ * v3;
    real v2 = ic2_ + a2_ * ic1_ + a3_ * v3;
    ic1_ = 2.0_r * v1 - ic1_;
    ic2_ = 2.0_r * v2 - ic2_;
    return m0_ * x + m1_ * v1 + m2_ * v2;
  }

  void Reset() {
    ic1_ = 0.0_r;
    ic2_ = 0.0_r;
  }

 private:
  void Update() {
    real fc = fc_ < 1e-3_r ? 1e-3_r : (fc_ > sr_ * 0.49_r ? sr_ * 0.49_r : fc_);
    real q = q_ < 1e-3_r ? 1e-3_r : q_;
    real w = kPi * (fc / sr_);
    real g = fm::Tan(w);
    real k = 1.0_r / q;
    switch (mode_) {
      case SvfMode::kLp: m0_ = 0; m1_ = 0; m2_ = 1; break;
      case SvfMode::kBp: m0_ = 0; m1_ = 1; m2_ = 0; break;
      case SvfMode::kHp: m0_ = 1; m1_ = -k; m2_ = -1; break;
      case SvfMode::kNotch: m0_ = 1; m1_ = -k; m2_ = 0; break;
      case SvfMode::kPeak: m0_ = 1; m1_ = -k; m2_ = -2; break;
      case SvfMode::kAllpass: m0_ = 1; m1_ = -2 * k; m2_ = 0; break;
      case SvfMode::kBell: {
        real A = fm::Pow(10.0_r, gain_db_ / 40.0_r);
        k = 1.0_r / (q * A);
        m0_ = 1; m1_ = k * (A * A - 1.0_r); m2_ = 0;
        break;
      }
      case SvfMode::kLowShelf: {
        real A = fm::Pow(10.0_r, gain_db_ / 40.0_r);
        g = fm::Tan(w) / fm::Sqrt(A);
        m0_ = 1; m1_ = k * (A - 1.0_r); m2_ = A * A - 1.0_r;
        break;
      }
      case SvfMode::kHighShelf: {
        real A = fm::Pow(10.0_r, gain_db_ / 40.0_r);
        g = fm::Tan(w) * fm::Sqrt(A);
        m0_ = A * A; m1_ = k * (1.0_r - A) * A; m2_ = 1.0_r - A * A;
        break;
      }
    }
    a1_ = 1.0_r / (1.0_r + g * (g + k));
    a2_ = g * a1_;
    a3_ = g * a2_;
  }

  real sr_ = 48000.0_r;
  SvfMode mode_ = SvfMode::kLp;
  real fc_ = 1000.0_r, q_ = 0.70710678_r, gain_db_ = 0.0_r;
  real a1_ = 0, a2_ = 0, a3_ = 0, m0_ = 0, m1_ = 0, m2_ = 1;
  real ic1_ = 0, ic2_ = 0;
};

class LadderFilter {
 public:
  void Init(real sample_rate) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    Set(1000.0_r, 0.0_r);
  }

  void Set(real cutoff_hz, real resonance, real drive = 1.0_r) {
    if (!isfinite(cutoff_hz) || !isfinite(resonance) || !isfinite(drive)) return;
    real fs2 = sr_ * 2.0_r;
    real fc = cutoff_hz < 1e-3_r ? 1e-3_r : (cutoff_hz > sr_ * 0.45_r ? sr_ * 0.45_r : cutoff_hz);
    g_ = 1.0_r - fm::Exp((-2.0_r * kPi * fc) / fs2);
    real r = resonance < 0.0_r ? 0.0_r : (resonance > 1.05_r ? 1.05_r : resonance);
    k_ = 4.0_r * r;
    drive_ = drive < 1e-3_r ? 1e-3_r : drive;
  }

  inline real Process(real x) {
    x = filter_detail::FiniteIn(x);
    Tick(x);
    return Tick(x);
  }

  void Reset() { s1_ = s2_ = s3_ = s4_ = 0.0_r; }

 private:
  inline real Tick(real x) {
    real u = fm::Tanh(drive_ * (x - k_ * (s4_ - 0.5_r * x)));
    s1_ += g_ * (u - fm::Tanh(s1_));
    s2_ += g_ * (fm::Tanh(s1_) - fm::Tanh(s2_));
    s3_ += g_ * (fm::Tanh(s2_) - fm::Tanh(s3_));
    s4_ += g_ * (fm::Tanh(s3_) - fm::Tanh(s4_));
    return s4_;
  }

  real sr_ = 48000.0_r, g_ = 0, k_ = 0, drive_ = 1;
  real s1_ = 0, s2_ = 0, s3_ = 0, s4_ = 0;
};

class OnePole {
 public:
  void Init(real sample_rate) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    SetLowpass(1000.0_r);
  }
  /* A non-finite hz is ignored whole, mode included, as in the TypeScript. */
  void SetLowpass(real hz) {
    if (!isfinite(hz)) return;
    a_ = Coef(hz);
    hp_ = false;
  }
  void SetHighpass(real hz) {
    if (!isfinite(hz)) return;
    a_ = Coef(hz);
    hp_ = true;
  }
  inline real Process(real x) {
    x = filter_detail::FiniteIn(x);
    y_ += a_ * (x - y_);
    return hp_ ? x - y_ : y_;
  }
  void Reset() { y_ = 0.0_r; }

 private:
  real Coef(real hz) {
    real fc = hz < 1e-3_r ? 1e-3_r : (hz > sr_ * 0.49_r ? sr_ * 0.49_r : hz);
    return 1.0_r - fm::Exp((-2.0_r * kPi * fc) / sr_);
  }
  real sr_ = 48000.0_r, a_ = 1.0_r, y_ = 0.0_r;
  bool hp_ = false;
};

class DcBlocker {
 public:
  void Init(real sample_rate) {
    real r = 1.0_r - (0.005_r * 44100.0_r) / sample_rate;
    r_ = r < 0.9_r ? 0.9_r : (r > 0.99999_r ? 0.99999_r : r);
  }
  inline real Process(real x) {
    x = filter_detail::FiniteIn(x);
    real y = x - x1_ + r_ * y1_;
    x1_ = x;
    y1_ = y;
    return y;
  }
  void Reset() { x1_ = y1_ = 0.0_r; }

 private:
  real r_ = 0.995_r, x1_ = 0.0_r, y1_ = 0.0_r;
};

}  // namespace bellows
