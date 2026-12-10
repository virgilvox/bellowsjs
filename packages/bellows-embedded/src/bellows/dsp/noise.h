/* Transcription of src/dsp/noise.ts. The Rng is held by reference so a
 * voice's stream stays forkable and deterministic. */
#pragma once
#include <math.h>
#include "bellows/core/prng.h"
#include "bellows/core/fastmath.h"

namespace bellows {

enum class NoiseColor { kWhite, kPink, kBrown, kVelvet, kCrackle };

class NoiseGen {
 public:
  void Init(real sample_rate, NoiseColor color, Rng* rng) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    color_ = color;
    rng_ = rng;
    velvet_p_ = 2000.0_r / sample_rate;
    crackle_p_ = 8.0_r / sample_rate;
    crackle_decay_ = fm::Exp(-1.0_r / (0.002_r * sample_rate));
  }

  void SetColor(NoiseColor c) {
    color_ = c;
    b0_ = b1_ = b2_ = b3_ = b4_ = b5_ = b6_ = 0.0_r;
    brown_ = 0.0_r;
    env_ = 0.0_r;
    sign_ = 1.0_r;
  }

  inline real Process() {
    switch (color_) {
      case NoiseColor::kWhite:
        return rng_->Bipolar();
      case NoiseColor::kPink: {
        real w = rng_->Bipolar();
        b0_ = 0.99886_r * b0_ + w * 0.0555179_r;
        b1_ = 0.99332_r * b1_ + w * 0.0750759_r;
        b2_ = 0.969_r * b2_ + w * 0.153852_r;
        b3_ = 0.8665_r * b3_ + w * 0.3104856_r;
        b4_ = 0.55_r * b4_ + w * 0.5329522_r;
        b5_ = -0.7616_r * b5_ - w * 0.016898_r;
        real pink = (b0_ + b1_ + b2_ + b3_ + b4_ + b5_ + b6_ + w * 0.5362_r) * 0.11_r;
        b6_ = w * 0.115926_r;
        return pink;
      }
      case NoiseColor::kBrown: {
        real w = rng_->Bipolar();
        brown_ = (brown_ + 0.02_r * w) / 1.02_r;
        return brown_ * 3.5_r;
      }
      case NoiseColor::kVelvet: {
        real r = rng_->Next();
        if (r >= velvet_p_) return 0.0_r;
        return r < velvet_p_ * 0.5_r ? 1.0_r : -1.0_r;
      }
      case NoiseColor::kCrackle: {
        if (rng_->Next() < crackle_p_) {
          env_ = 0.3_r + 0.7_r * rng_->Next();
          sign_ = rng_->Next() < 0.5_r ? -1.0_r : 1.0_r;
        }
        real y = sign_ * env_;
        env_ *= crackle_decay_;
        return y;
      }
    }
    return 0.0_r;
  }

 private:
  real sr_ = 48000.0_r;
  NoiseColor color_ = NoiseColor::kWhite;
  Rng* rng_ = nullptr;
  real b0_ = 0, b1_ = 0, b2_ = 0, b3_ = 0, b4_ = 0, b5_ = 0, b6_ = 0;
  real brown_ = 0, env_ = 0, sign_ = 1;
  real velvet_p_ = 0, crackle_p_ = 0, crackle_decay_ = 0;
};

}  // namespace bellows
