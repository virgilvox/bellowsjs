/* Transcription of src/dsp/envelopes.ts plus the ExpDecay from
 * src/engines/drums.ts. */
#pragma once
#include <math.h>
#include "bellows/core/fastmath.h"

namespace bellows {

class Adsr {
 public:
  enum class Stage { kIdle, kAttack, kDecay, kSustain, kRelease };

  void Init(float sample_rate) {
    sr_ = SafeRate(sample_rate, static_cast<float>(BELLOWS_SAMPLE_RATE));
    Set(0.01f, 0.1f, 0.7f, 0.2f);
  }

  void Set(float a, float d, float s, float r) {
    a_ = Coef(a, kAttackRate);
    d_ = Coef(d, kSettleRate);
    r_ = Coef(r, kSettleRate);
    sus_ = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
  }

  void Trigger() { stage_ = Stage::kAttack; }
  void Release() { if (stage_ != Stage::kIdle) stage_ = Stage::kRelease; }
  void Reset() { stage_ = Stage::kIdle; lvl_ = 0.0f; }

  inline float Process() {
    switch (stage_) {
      case Stage::kIdle:
        return 0.0f;
      case Stage::kAttack:
        lvl_ += a_ * (kAttackTarget - lvl_);
        if (lvl_ >= 1.0f) { lvl_ = 1.0f; stage_ = Stage::kDecay; }
        return lvl_;
      case Stage::kDecay:
        lvl_ += d_ * (sus_ - lvl_);
        if (fabsf(lvl_ - sus_) < 1e-4f) { lvl_ = sus_; stage_ = Stage::kSustain; }
        return lvl_;
      case Stage::kSustain:
        lvl_ = sus_;
        return lvl_;
      case Stage::kRelease:
        lvl_ -= r_ * lvl_;
        if (lvl_ < 1e-4f) { lvl_ = 0.0f; stage_ = Stage::kIdle; }
        return lvl_;
    }
    return 0.0f;
  }

  bool Active() const { return stage_ != Stage::kIdle; }
  float Level() const { return lvl_; }

 private:
  static constexpr float kAttackTarget = 1.5f;
  static constexpr float kAttackRate = 1.09861228866811f;   /* ln 3 */
  static constexpr float kSettleRate = 4.60517018598809f;   /* ln 100 */

  float Coef(float t, float rate) const {
    if (t <= 0.0f) return 1.0f;
    return 1.0f - fm::Exp(-rate / (t * sr_));
  }

  float sr_ = 48000.0f;
  Stage stage_ = Stage::kIdle;
  float lvl_ = 0.0f, sus_ = 1.0f, a_ = 1.0f, d_ = 1.0f, r_ = 1.0f;
};

class ExpDecay {
 public:
  void Init(float sample_rate) { sr_ = SafeRate(sample_rate, static_cast<float>(BELLOWS_SAMPLE_RATE)); }
  void SetTime(float sec) {
    coef_ = sec <= 0.0f ? 0.0f : fm::Exp(-6.90775527898214f / (sec * sr_));
  }
  void Trigger(float v = 1.0f) { level_ = v; }
  inline float Process() {
    float y = level_;
    level_ = y * coef_;
    return y;
  }
  float Level() const { return level_; }

 private:
  float sr_ = 48000.0f, level_ = 0.0f, coef_ = 0.0f;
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
  void Init(float sample_rate, float time_sec) {
    if (!(time_sec > 0.0f)) {
      coef_ = 1.0f;
      return;
    }
    const float x = 1.0f / (time_sec * sample_rate);
    coef_ = x < 0.03f ? x * (1.0f - x * (0.5f - x * (1.0f / 6.0f))) : 1.0f - fm::Exp(-x);
  }
  void SetTarget(float v) {
    if (!isfinite(v) || v == target_) return;
    d_ = v - (target_ - d_);
    target_ = v;
  }
  void Snap(float v) {
    if (!isfinite(v)) return;
    target_ = v;
    d_ = 0.0f;
  }
  inline float Process() {
    d_ -= coef_ * d_;
    if (fabsf(d_) < 1e-20f) d_ = 0.0f;
    return target_ - d_;
  }
  float Value() const { return target_ - d_; }

 private:
  float coef_ = 1.0f, target_ = 0.0f, d_ = 0.0f;
};

}  // namespace bellows
