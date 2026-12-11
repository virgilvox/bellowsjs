/* Transcription of src/dsp/envelopes.ts plus the ExpDecay from
 * src/engines/drums.ts. EnvelopeFollower lives in fx/dynamics.h, the one
 * place that uses it. */
#pragma once
#include <math.h>
#include "bellows/core/fastmath.h"

namespace bellows {

class Adsr {
 public:
  enum class Stage { kIdle, kAttack, kDecay, kSustain, kRelease };

  void Init(real sample_rate) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    Set(0.01_r, 0.1_r, 0.7_r, 0.2_r);
  }

  /* A call carrying any non-finite argument is ignored whole, as the TypeScript's set() is. */
  void Set(real a, real d, real s, real r) {
    if (!isfinite(a) || !isfinite(d) || !isfinite(s) || !isfinite(r)) return;
    a_ = Coef(a, kAttackRate);
    d_ = Coef(d, kSettleRate);
    r_ = Coef(r, kSettleRate);
    sus_ = s < 0.0_r ? 0.0_r : (s > 1.0_r ? 1.0_r : s);
  }

  void Trigger() { stage_ = Stage::kAttack; }
  void Release() { if (stage_ != Stage::kIdle) stage_ = Stage::kRelease; }
  void Reset() { stage_ = Stage::kIdle; lvl_ = 0.0_r; }

  inline real Process() {
    switch (stage_) {
      case Stage::kIdle:
        return 0.0_r;
      case Stage::kAttack:
        lvl_ += a_ * (kAttackTarget - lvl_);
        if (lvl_ >= 1.0_r) { lvl_ = 1.0_r; stage_ = Stage::kDecay; }
        return lvl_;
      case Stage::kDecay:
        lvl_ += d_ * (sus_ - lvl_);
        if (fm::Abs(lvl_ - sus_) < 1e-4_r) { lvl_ = sus_; stage_ = Stage::kSustain; }
        return lvl_;
      case Stage::kSustain:
        lvl_ = sus_;
        return lvl_;
      case Stage::kRelease:
        lvl_ -= r_ * lvl_;
        if (lvl_ < 1e-4_r) { lvl_ = 0.0_r; stage_ = Stage::kIdle; }
        return lvl_;
    }
    return 0.0_r;
  }

  /* Process() into out[from .. to), the TypeScript's fill(): the same
   * stages in the same order, with the level and stage held in locals for
   * the block. Idle writes 0 and leaves the level at 0, which is where Idle
   * always has it. */
  void Fill(float* out, int from, int to) {
    real lvl = lvl_;
    Stage stage = stage_;
    for (int i = from; i < to; ++i) {
      if (stage == Stage::kAttack) {
        lvl += a_ * (kAttackTarget - lvl);
        if (lvl >= 1.0_r) { lvl = 1.0_r; stage = Stage::kDecay; }
      } else if (stage == Stage::kDecay) {
        lvl += d_ * (sus_ - lvl);
        if (fm::Abs(lvl - sus_) < 1e-4_r) { lvl = sus_; stage = Stage::kSustain; }
      } else if (stage == Stage::kSustain) {
        lvl = sus_;
      } else if (stage == Stage::kRelease) {
        lvl -= r_ * lvl;
        if (lvl < 1e-4_r) { lvl = 0.0_r; stage = Stage::kIdle; }
      } else {
        lvl = 0.0_r;
      }
      out[i] = lvl;
    }
    lvl_ = lvl;
    stage_ = stage;
  }

  bool Active() const { return stage_ != Stage::kIdle; }
  real Level() const { return lvl_; }

 private:
  static constexpr real kAttackTarget = 1.5_r;
  static constexpr real kAttackRate = kLn3;
  static constexpr real kSettleRate = kLn100;

  /* Negated so NaN takes the non-positive branch, as the TypeScript's coef() does. */
  real Coef(real t, real rate) const {
    if (!(t > 0.0_r)) return 1.0_r;
    return 1.0_r - fm::Exp(-rate / (t * sr_));
  }

  real sr_ = 48000.0_r;
  Stage stage_ = Stage::kIdle;
  real lvl_ = 0.0_r, sus_ = 1.0_r, a_ = 1.0_r, d_ = 1.0_r, r_ = 1.0_r;
};

class ExpDecay {
 public:
  void Init(real sample_rate) { sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE)); }
  void SetTime(real sec) {
    coef_ = sec <= 0.0_r ? 0.0_r : fm::Exp(-kLn1000 / (sec * sr_));
  }
  void Trigger(real v = 1.0_r) { level_ = v; }
  inline real Process() {
    real y = level_;
    level_ = y * coef_;
    return y;
  }
  real Level() const { return level_; }

 private:
  real sr_ = 48000.0_r, level_ = 0.0_r, coef_ = 0.0_r;
};

/* A one-pole glide toward a target, as src/dsp/envelopes.ts's Smoother.
 *
 * It holds the distance left to the target, not the value. Held as the value
 * in float, v += c * (t - v) stops moving once c * (t - v) falls under half
 * an ulp of v: a tape delay gliding from 1 s to 0.5 s at 96 kHz stopped 56
 * samples short and stayed there, where the double TypeScript lands. Held as
 * the distance, d -= c * d keeps its relative precision all the way down, so
 * the glide stays within a few hundredths of a sample of the double one and
 * lands exactly: the value is the target once the distance is under half
 * its ulp. A distance under 1e-20 is cleared, which keeps the multiply out of
 * denormals (the value form sat in them for good after a glide to 0).
 *
 * The coefficient takes the series for 1 - exp(-x) when x is small: in float
 * the subtraction keeps about three digits for a 0.3 s glide at 96 kHz, which
 * bent the glide's time by up to 0.1 percent. A non-finite target is ignored,
 * as in the TypeScript. */
class Smoother {
 public:
  /* The double build is the JS Smoother itself: the value held, v += c (t - v), with
   * c = 1 - exp(-1 / (t sr)). In double that neither stalls nor loses the coefficient, so the
   * float build's cures (above) are not needed there, and d_ holds the value. */
  void Init(real sample_rate, real time_sec) {
    if (!(time_sec > 0.0_r)) {
      coef_ = 1.0_r;
      return;
    }
    const real x = 1.0_r / (time_sec * sample_rate);
    if constexpr (kRealIsDouble) coef_ = 1.0_r - fm::Exp(-x);
    else coef_ = x < 0.03_r ? x * (1.0_r - x * (0.5_r - x * (1.0_r / 6.0_r))) : 1.0_r - fm::Exp(-x);
  }
  void SetTarget(real v) {
    if constexpr (kRealIsDouble) {
      if (isfinite(v)) target_ = v;
      return;
    }
    if (!isfinite(v) || v == target_) return;
    d_ = v - (target_ - d_);
    target_ = v;
  }
  void Snap(real v) {
    if (!isfinite(v)) return;
    target_ = v;
    d_ = kRealIsDouble ? v : 0.0_r;
  }
  inline real Process() {
    if constexpr (kRealIsDouble) {
      d_ += coef_ * (target_ - d_);
      return d_;
    }
    d_ -= coef_ * d_;
    if (fm::Abs(d_) < 1e-20_r) d_ = 0.0_r;
    return target_ - d_;
  }
  real Value() const { return kRealIsDouble ? d_ : target_ - d_; }

 private:
  real coef_ = 1.0_r, target_ = 0.0_r, d_ = 0.0_r;
};

}  // namespace bellows
