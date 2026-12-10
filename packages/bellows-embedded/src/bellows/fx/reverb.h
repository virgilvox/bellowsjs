/* Transcription of src/fx/reverb.ts.
 *
 * Feedback delay network reverb. Eight delay lines feed back through the
 * Householder reflection H = I - (2/N) v v^T with v = ones, which is
 * orthogonal (energy preserving) and applies in O(N): every line output
 * loses twice the mean of all outputs.
 *
 * Line lengths come from a millisecond table scaled by the size param and
 * snapped to the nearest prime, so the lengths stay mutually prime and
 * echo periods never align. Loop gain per line follows the RT60 rule
 * g_i = 10^(-3 L_i / (rt60 sr)), so every path loses 60 dB in the
 * configured decay time regardless of its length. Per line one pole
 * lowpasses shorten the decay of highs (damp, in Hz), slow sine Lfos
 * wobble the read positions a few samples (chorus) to break up metallic
 * ringing, and four serial allpasses diffuse the input.
 *
 * Memory. The JS sizes the eight lines from its maxSize create option
 * (default 3) and fixes the predelay ceiling at 250 ms. Here both are
 * caller choices, as the plate's predelay ceiling is: FdnExt carves every
 * element out of one caller buffer, sized by
 * fdn_detail::TotalSamples(sample_rate, max_size_pct, predelay_ms), where
 * max_size_pct is the largest size in hundredths (300 is the JS default).
 * At 48 kHz that is 54624 floats, 218496 bytes, for the JS defaults, and
 * 17673 floats, 70692 bytes, for size up to 1 with a 50 ms predelay. The
 * sizing is integer arithmetic against a rounded sample rate, so the
 * constexpr sizing function and the runtime carve agree to the sample.
 */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/delayline.h"
#include "bellows/dsp/envelopes.h"
#include "bellows/dsp/filters.h"
#include "bellows/dsp/lfo.h"

namespace bellows {
namespace fdn_detail {

inline constexpr int kLines = 8;
/* Base line lengths in milliseconds at size 1, snapped to primes in samples. */
inline constexpr real kBaseMs[kLines] = {23.9_r, 26.6_r, 29.8_r, 32.8_r, 36.6_r, 40.7_r, 44.9_r, 49.6_r};
/* The same in tenths of a millisecond, for the integer sizing. */
inline constexpr uint32_t kBaseTenthMs[kLines] = {239, 266, 298, 328, 366, 407, 449, 496};
/* Input diffuser lengths in tenths of a millisecond (3.1, 4.3, 5.9, 7.9 ms). */
inline constexpr uint32_t kDiffTenthMs[4] = {31, 43, 59, 79};
inline constexpr real kDiffG = 0.625_r;
/* Read position modulation depth in samples at chorus 1. */
inline constexpr real kModSamples = 5.0_r;
/* Per line modulation rates in Hz, spread so wobbles never phase lock. */
inline constexpr real kModHz[kLines] = {0.53_r, 0.71_r, 0.89_r, 1.07_r, 1.19_r, 0.61_r, 0.97_r, 1.31_r};
inline constexpr real kSizeMin = 0.25_r;

inline constexpr bool IsPrime(uint32_t n) {
  if (n < 2u) return false;
  if (n % 2u == 0u) return n == 2u;
  for (uint32_t d = 3u; d * d <= n; d += 2u) {
    if (n % d == 0u) return false;
  }
  return true;
}

/* Nearest prime to an already rounded m (ties resolve downward), as the JS
 * nearestPrime does after its Math.round. Control rate only. */
inline constexpr uint32_t NearestPrime(uint32_t m) {
  if (m < 2u) m = 2u;
  if (IsPrime(m)) return m;
  for (uint32_t k = 1u;; ++k) {
    if (k < m && m - k >= 2u && IsPrime(m - k)) return m - k;
    if (IsPrime(m + k)) return m + k;
  }
}

/* Diffuser i's length at this rate: nearestPrime((ms / 1000) * sr). The
 * rounding is integer here and double in the JS; the two were checked from
 * 8 kHz to 192 kHz in 50 Hz steps and never disagree. */
inline constexpr uint32_t DiffLen(int i, uint32_t sr) {
  return NearestPrime(static_cast<uint32_t>((static_cast<uint64_t>(kDiffTenthMs[i]) * sr + 5000u) / 10000u));
}

/* Line i's capacity, the JS ceil((ms / 1000) * sr * maxSize) + 64, which is
 * also the JS DelayLine's maxDelay. The double in the JS lands one sample
 * higher where the product is an exact integer (26.6 ms at 15 kHz is 399.0
 * here and 399.00000000000006 there); that only moves a length clamp the
 * prime search never reaches, since it binds 55 samples above the target. */
inline constexpr uint32_t LineCap(int i, uint32_t sr, uint32_t max_size_pct) {
  return static_cast<uint32_t>(
             (static_cast<uint64_t>(kBaseTenthMs[i]) * sr * max_size_pct + 999999u) / 1000000u) +
         64u;
}

/* Predelay line capacity, the JS ceil(0.25 * sr) + 8 at a 250 ms ceiling. */
inline constexpr uint32_t PreCap(uint32_t sr, uint32_t predelay_ms) {
  return static_cast<uint32_t>((static_cast<uint64_t>(sr) * predelay_ms + 999u) / 1000u) + 8u;
}

/* Buffer one element claims: what it reads, plus the four samples of slack
 * DelayLineExt keeps past its longest read. */
inline constexpr uint32_t Cap(uint32_t need) { return need + 4u; }

/* Total float count FdnExt::Init carves. Init walks the elements in exactly
 * this order: the eight lines, the four diffusers, the predelay line. */
inline constexpr uint32_t TotalSamples(uint32_t sr, uint32_t max_size_pct, uint32_t predelay_ms) {
  uint32_t t = 0;
  for (int i = 0; i < kLines; ++i) t += Cap(LineCap(i, sr, max_size_pct));
  for (int i = 0; i < 4; ++i) t += Cap(DiffLen(i, sr));
  t += Cap(PreCap(sr, predelay_ms));
  return t;
}

/* Schroeder allpass on a delay line, used for input diffusion. */
class Allpass {
 public:
  void Init(float* buf, uint32_t cap, uint32_t len, real g) {
    dl_.Init(buf, cap);
    len_ = len;
    g_ = g;
  }

  inline real Process(real x) {
    const real z = dl_.ReadInt(static_cast<int32_t>(len_) - 1);
    const real v = x + g_ * z;
    dl_.Write(v);
    return z - g_ * v;
  }

  void Reset() { dl_.Clear(); }

 private:
  DelayLineExt dl_;
  uint32_t len_ = 1;
  real g_ = 0.0_r;
};

}  // namespace fdn_detail

/*
 * The FDN over caller-supplied storage. Init carves the buffer and returns
 * false if it is too short or the rate is unusable, in which case Process
 * is a no-op rather than a fault.
 */
class FdnExt {
 public:
  struct Params {
    real size = 1.0_r;
    real decay = 2.0_r;
    real damp = 6000.0_r;
    real chorus = 0.3_r;
    real predelay = 0.01_r;
    real mix = 0.35_r;
  };

  /*
   * max_size_pct sizes the lines, in hundredths of the size param.
   * max_size, when given, is where the size param clamps (the JS maxSize);
   * it is the carve's max_size_pct / 100 otherwise. A max_size past the
   * carve is not an overrun: each length also stops at what its line holds.
   */
  bool Init(real sample_rate, float* buf, uint32_t buf_len, uint32_t max_size_pct,
            uint32_t predelay_ms, const Params& p, real max_size = 0.0_r) {
    namespace fd = fdn_detail;
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    ready_ = false;
    /* Every length below is scaled by this integer rate, so refuse a rate
     * the cast cannot take, as PlateExt does. */
    constexpr real kSampleRateMax = 16777216.0_r;
    if (!(sample_rate > 0.0_r) || sample_rate > kSampleRateMax) return false;
    const uint32_t sr_i = static_cast<uint32_t>(sample_rate + 0.5_r);
    if (buf == nullptr || buf_len < fd::TotalSamples(sr_i, max_size_pct, predelay_ms)) return false;
    max_size_ = max_size > 0.0_r ? max_size : static_cast<real>(max_size_pct) * 0.01_r;
    max_predelay_ = static_cast<real>(predelay_ms) * 0.001_r;

    /* Same walk, same order, as TotalSamples. */
    uint32_t off = 0;
    for (int k = 0; k < fd::kLines; ++k) {
      const uint32_t cap = fd::Cap(fd::LineCap(k, sr_i, max_size_pct));
      line_[k].Init(buf + off, cap);
      off += cap;
      damp_[k].Init(sr_);
      lfo_[k].Init(sr_);
      lfo_[k].SetFreq(fd::kModHz[k]);
      lfo_[k].Reset(static_cast<real>(k) / static_cast<real>(fd::kLines));
    }
    for (int k = 0; k < 4; ++k) {
      const uint32_t len = fd::DiffLen(k, sr_i);
      diff_[k].Init(buf + off, fd::Cap(len), len, fd::kDiffG);
      off += fd::Cap(len);
    }
    pre_.Init(buf + off, fd::Cap(fd::PreCap(sr_i, predelay_ms)));
    pre_sm_.Init(sr_, 0.05_r);

    ready_ = true;
    size_set_ = -1.0_r;
    decay_set_ = -1.0_r;
    SetParams(p);
    pre_sm_.Snap(p_.predelay * sr_);
    return true;
  }

  /* The JS recomputes the lengths only on a size change and the gains on a
   * size or decay change; so does this, since the prime search is the one
   * costly step and the rest is idempotent. */
  void SetParams(const Params& p) {
    p_ = p;
    p_.size = Clamp(p_.size, fdn_detail::kSizeMin, max_size_);
    p_.decay = Clamp(p_.decay, 0.1_r, 20.0_r);
    const real hz = Clamp(p_.damp, 500.0_r, 20000.0_r);
    for (int k = 0; k < fdn_detail::kLines; ++k) damp_[k].SetLowpass(hz);
    mod_depth_ = Clamp(p_.chorus, 0.0_r, 1.0_r) * fdn_detail::kModSamples;
    p_.predelay = Clamp(p_.predelay, 0.0_r, max_predelay_);
    pre_sm_.SetTarget(p_.predelay * sr_);
    p_.mix = Clamp(p_.mix, 0.0_r, 1.0_r);
    if (!ready_) return;
    bool gains = p_.decay != decay_set_;
    if (p_.size != size_set_) {
      UpdateLengths();
      size_set_ = p_.size;
      gains = true;
    }
    if (gains) {
      UpdateGains();
      decay_set_ = p_.decay;
    }
  }

  bool Ready() const { return ready_; }

  void Process(float* l, float* r, int from, int to) {
    if (!ready_) return;
    const real mix = p_.mix;
    const real dry = 1.0_r - mix;
    float s[fdn_detail::kLines];
    for (int i = from; i < to; ++i) {
      pre_.Write(0.5_r * (static_cast<real>(l[i]) + r[i]));
      real x = pre_.ReadLinear(pre_sm_.Process());
      x = diff_[3].Process(diff_[2].Process(diff_[1].Process(diff_[0].Process(x))));
      /* Read every line, damp and scale, then reflect and write back.
       * Alternating signs across the L and R sums decorrelate the outputs. */
      real wl = 0.0_r;
      real wr = 0.0_r;
      for (int k = 0; k < fdn_detail::kLines; ++k) {
        /* The Lfos stand still while chorus is 0, as in the JS. */
        const real mod = mod_depth_ == 0.0_r ? 0.0_r : mod_depth_ * lfo_[k].Process();
        const real out = line_[k].ReadCubic(len_f_[k] - 1.0_r + mod);
        s[k] = damp_[k].Process(out) * gain_[k];
        if (k & 1) wr += (k & 2) ? -out : out;
        else wl += (k & 2) ? -out : out;
      }
      /* Householder reflection for v = ones: s -= (2 / N) sum(s). */
      real sum = 0.0_r;
      for (int k = 0; k < fdn_detail::kLines; ++k) sum += s[k];
      sum *= 2.0_r / static_cast<real>(fdn_detail::kLines);
      /* The JS reflects in its Float32Array scratch and then writes s + x, two roundings; the
       * double build takes both, the float build folds them into one. */
      for (int k = 0; k < fdn_detail::kLines; ++k) {
        if constexpr (kRealIsDouble) line_[k].Write(static_cast<float>(s[k] - sum) + x);
        else line_[k].Write(s[k] - sum + x);
      }
      l[i] = dry * l[i] + mix * 0.35_r * wl;
      r[i] = dry * r[i] + mix * 0.35_r * wr;
    }
  }

  void Reset() {
    if (!ready_) return;
    for (int k = 0; k < fdn_detail::kLines; ++k) {
      line_[k].Clear();
      damp_[k].Reset();
      lfo_[k].Reset(static_cast<real>(k) / static_cast<real>(fdn_detail::kLines));
    }
    for (int k = 0; k < 4; ++k) diff_[k].Reset();
    pre_.Clear();
    pre_sm_.Snap(p_.predelay * sr_);
  }

 private:
  void UpdateLengths() {
    for (int k = 0; k < fdn_detail::kLines; ++k) {
      const real target = (fdn_detail::kBaseMs[k] / 1000.0_r) * sr_ * p_.size;
      /* Math.round, then the prime search. */
      const uint32_t n = fdn_detail::NearestPrime(static_cast<uint32_t>(target + 0.5_r));
      /* Room for the chorus excursion and the cubic window, as in the JS. */
      const uint32_t max = line_[k].MaxDelay();
      const uint32_t lim = max > 9u ? max - 9u : 0u;
      len_[k] = n < lim ? n : lim;
      len_f_[k] = static_cast<real>(len_[k]);
    }
  }

  void UpdateGains() {
    for (int k = 0; k < fdn_detail::kLines; ++k) {
      gain_[k] = fm::Pow(10.0_r, (-3.0_r * len_f_[k]) / (p_.decay * sr_));
    }
  }

  Params p_;
  DelayLineExt line_[fdn_detail::kLines];
  OnePole damp_[fdn_detail::kLines];
  Lfo lfo_[fdn_detail::kLines];
  fdn_detail::Allpass diff_[4];
  DelayLineExt pre_;
  Smoother pre_sm_;
  uint32_t len_[fdn_detail::kLines] = {};
  real len_f_[fdn_detail::kLines] = {};
  real gain_[fdn_detail::kLines] = {};
  real sr_ = 48000.0_r, max_size_ = 3.0_r, max_predelay_ = 0.25_r;
  real mod_depth_ = 0.0_r;
  real size_set_ = -1.0_r, decay_set_ = -1.0_r;
  bool ready_ = false;
};

/*
 * Owning form. kMaxSizePct is the largest size in hundredths and
 * kMaxPredelayMs the predelay ceiling; the defaults are the JS ones.
 */
template <int kSampleRate = BELLOWS_SAMPLE_RATE, int kMaxSizePct = 300, int kMaxPredelayMs = 250>
class Fdn : public FdnExt {
 public:
  static constexpr uint32_t kStoreSamples = fdn_detail::TotalSamples(
      static_cast<uint32_t>(kSampleRate), static_cast<uint32_t>(kMaxSizePct),
      static_cast<uint32_t>(kMaxPredelayMs));

  bool Init(real sample_rate) {
    Params d;
    return Init(sample_rate, d);
  }

  bool Init(real sample_rate, const Params& p) {
    return FdnExt::Init(sample_rate, store_, kStoreSamples, kMaxSizePct, kMaxPredelayMs, p);
  }

 private:
  float store_[kStoreSamples];
};

}  // namespace bellows
