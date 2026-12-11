/* Transcription of src/analysis/pitch.ts.
 *
 * Time-domain pitch detection.
 *
 * Yin: the YIN estimator (de Cheveigne and Kawahara 2002). Difference
 * function over half the buffer, cumulative mean normalized difference,
 * absolute threshold with descent to the local minimum, parabolic
 * interpolation of the lag. probability is 1 minus the normalized
 * difference at the chosen lag.
 *
 * Mpm: the McLeod pitch method (McLeod and Wyvill 2005). Normalized square
 * difference function via autocorrelation, key maxima picked between
 * positive zero crossings, first peak within 93 percent of the highest
 * chosen. clarity is the interpolated NSDF value at the peak.
 *
 * YinDetector wraps Yin as a push-based analyzer over a ring buffer, fed
 * block by block and polled at control rate.
 *
 * Where the JS returns null these return false and leave *out alone. The
 * one-shot functions take their scratch from the caller (YinScratch and
 * MpmScratch say how much, in reals) where the JS allocates. Mpm keeps no
 * list of peaks: it walks the NSDF's positive regions twice, once for the
 * highest peak and once for the first within 93 percent of it, which picks
 * the peak the JS's two arrays pick. No transcendentals anywhere, so the
 * double build gives the TypeScript's values exactly (test/analysis.mjs in
 * bellows-wasm).
 */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"

namespace bellows {

struct PitchResult {
  real freq;
  /* 1 minus the normalized difference at the chosen lag, in (0, 1]. */
  real probability;
};

struct MpmResult {
  real freq;
  /* Interpolated NSDF peak value, in (0, 1]. */
  real clarity;
};

inline constexpr uint32_t kYinDefaultBuffer = 2048;
inline constexpr real kYinDefaultThreshold = 0.1_r;

namespace pitch_detail {

/* First peak within this fraction of the highest NSDF peak wins. */
inline constexpr real kMpmK = 0.93_r;
/* NSDF peaks below this are treated as unvoiced. */
inline constexpr real kMpmMinClarity = 0.3_r;

/* A non-finite threshold would make every comparison false and the detector silent for good. */
inline real FiniteOr(real v, real fallback) { return isfinite(v) ? v : fallback; }

/* Fractional vertex position of the parabola through v[i-1], v[i], v[i+1]. */
inline real ParabolicShift(real a, real b, real c) {
  const real denom = a - 2.0_r * b + c;
  return denom == 0.0_r ? 0.0_r : (0.5_r * (a - c)) / denom;
}

/*
 * Core YIN over x[0..n) with d and cmnd of n >> 1 reals each. False when
 * nothing dips below the threshold (silence, noise, or a lag range that
 * does not fit the window).
 */
inline bool YinCore(const float* x, uint32_t n, real sample_rate, real threshold, real* d, real* cmnd,
                    PitchResult* out) {
  const uint32_t max_tau = n >> 1;
  if (max_tau < 4u) return false;

  d[0] = 0.0_r;
  for (uint32_t tau = 1; tau < max_tau; ++tau) {
    real sum = 0.0_r;
    for (uint32_t i = 0; i < max_tau; ++i) {
      const real diff = static_cast<real>(x[i]) - x[i + tau];
      sum += diff * diff;
    }
    d[tau] = sum;
  }

  cmnd[0] = 1.0_r;
  real running = 0.0_r;
  for (uint32_t tau = 1; tau < max_tau; ++tau) {
    running += d[tau];
    cmnd[tau] = running > 0.0_r ? (d[tau] * static_cast<real>(tau)) / running : 1.0_r;
  }

  /* First lag below the threshold, then follow the dip to its minimum. */
  uint32_t tau = 2;
  int64_t found = -1;
  while (tau < max_tau - 1u) {
    if (cmnd[tau] < threshold) {
      while (tau + 1u < max_tau - 1u && cmnd[tau + 1u] < cmnd[tau]) ++tau;
      found = tau;
      break;
    }
    ++tau;
  }
  if (found < 0) return false;

  const uint32_t f = static_cast<uint32_t>(found);
  const real shift = ParabolicShift(cmnd[f - 1u], cmnd[f], cmnd[f + 1u]);
  const real better_tau = static_cast<real>(f) + shift;
  if (better_tau <= 0.0_r) return false;
  out->freq = sample_rate / better_tau;
  out->probability = 1.0_r - cmnd[f];
  return true;
}

/*
 * The NSDF's peaks in order: past the initial positive lobe, the maximum of
 * each positive region. Calls visit(position, value) for each and stops
 * when visit returns false.
 */
template <class F>
inline void ForEachNsdfPeak(const real* nsdf, uint32_t max_tau, F&& visit) {
  uint32_t i = 1;
  while (i < max_tau && nsdf[i] > 0.0_r) ++i;
  while (i < max_tau) {
    while (i < max_tau && nsdf[i] <= 0.0_r) ++i;
    int64_t best = -1;
    real best_val = 0.0_r;
    while (i < max_tau && nsdf[i] > 0.0_r) {
      if (nsdf[i] > best_val) {
        best_val = nsdf[i];
        best = i;
      }
      ++i;
    }
    if (best > 0 && !visit(static_cast<uint32_t>(best), best_val)) return;
  }
}

}  // namespace pitch_detail

/* Reals of scratch Yin needs for an n-sample buffer. */
inline constexpr uint32_t YinScratch(uint32_t n) { return 2u * (n >> 1); }

/*
 * One-shot YIN over a whole buffer, lags up to n / 2. False when unvoiced,
 * when n is under 8, or when the scratch is short. A non-finite threshold
 * falls back to 0.1, as in the JS.
 */
inline bool Yin(const float* buffer, uint32_t n, real sample_rate, real threshold, real* scratch,
                uint32_t scratch_len, PitchResult* out) {
  const real t = pitch_detail::FiniteOr(threshold, kYinDefaultThreshold);
  const uint32_t max_tau = n >> 1;
  if (max_tau < 4u) return false;
  if (scratch == nullptr || scratch_len < YinScratch(n)) return false;
  return pitch_detail::YinCore(buffer, n, sample_rate, t, scratch, scratch + max_tau, out);
}

/* Reals of scratch Mpm needs for an n-sample buffer. */
inline constexpr uint32_t MpmScratch(uint32_t n) { return n >> 1; }

/*
 * One-shot McLeod pitch method over a whole buffer. False for silence, when
 * no NSDF peak reaches 0.3, when n is under 8, or when the scratch is short.
 */
inline bool Mpm(const float* buffer, uint32_t n, real sample_rate, real* scratch, uint32_t scratch_len,
                MpmResult* out) {
  const uint32_t max_tau = n >> 1;
  if (max_tau < 4u) return false;
  if (scratch == nullptr || scratch_len < MpmScratch(n)) return false;

  real* nsdf = scratch;
  real power0 = 0.0_r;
  for (uint32_t i = 0; i < n; ++i) power0 += static_cast<real>(buffer[i]) * buffer[i];
  if (power0 < 1e-10_r) return false;

  for (uint32_t tau = 1; tau < max_tau; ++tau) {
    real acf = 0.0_r;
    real m = 0.0_r;
    for (uint32_t i = 0; i + tau < n; ++i) {
      acf += static_cast<real>(buffer[i]) * buffer[i + tau];
      m += static_cast<real>(buffer[i]) * buffer[i] + static_cast<real>(buffer[i + tau]) * buffer[i + tau];
    }
    nsdf[tau] = m > 0.0_r ? (2.0_r * acf) / m : 0.0_r;
  }
  nsdf[0] = 1.0_r;

  real highest = 0.0_r;
  pitch_detail::ForEachNsdfPeak(nsdf, max_tau, [&highest](uint32_t, real v) {
    if (v > highest) highest = v;
    return true;
  });
  if (highest < pitch_detail::kMpmMinClarity) return false;

  const real cutoff = pitch_detail::kMpmK * highest;
  uint32_t chosen = 0;
  pitch_detail::ForEachNsdfPeak(nsdf, max_tau, [&chosen, cutoff](uint32_t pos, real v) {
    if (v >= cutoff) {
      chosen = pos;
      return false;
    }
    return true;
  });
  if (chosen == 0u || chosen >= max_tau - 1u) return false;

  const real a = nsdf[chosen - 1u];
  const real b = nsdf[chosen];
  const real c = nsdf[chosen + 1u];
  const real shift = pitch_detail::ParabolicShift(a, b, c);
  const real better_tau = static_cast<real>(chosen) + shift;
  const real peak = b - 0.25_r * (a - c) * shift;
  out->freq = sample_rate / better_tau;
  /* Math.min(1, peak), which passes a NaN through */
  out->clarity = 1.0_r < peak ? 1.0_r : peak;
  return true;
}

/*
 * Push-based YIN. Feed mono blocks, poll at control rate. Poll runs the
 * detector over the most recent buffer_size samples; it returns false until
 * the window has filled once. Storage, sized by Samples(buffer_size), holds
 * the difference and normalized difference (real, so 8-byte aligned in a
 * double build) and then the ring and the frame.
 */
class YinDetector {
 public:
  static constexpr uint32_t Samples(uint32_t buffer_size) {
    /* past 2^28 the sum no longer fits a uint32_t: no storage is that long, so Init refuses it */
    if (buffer_size > (1u << 28)) return 0xffffffffu;
    return kRealFloats * 2u * (buffer_size >> 1) + 2u * buffer_size;
  }

  /* False for a buffer_size under 8 (the JS throws) or short or misaligned storage. A non-finite
   * threshold falls back to 0.1. */
  bool Init(real sample_rate, float* buf, uint32_t len, uint32_t buffer_size = kYinDefaultBuffer,
            real threshold = kYinDefaultThreshold) {
    size_ = 0;
    if (buffer_size < 8u || buf == nullptr || len < Samples(buffer_size)) return false;
    if (reinterpret_cast<uintptr_t>(buf) % alignof(real) != 0u) return false;
    const uint32_t half = buffer_size >> 1;
    d_ = reinterpret_cast<real*>(buf);
    cmnd_ = d_ + half;
    ring_ = buf + kRealFloats * 2u * half;
    frame_ = ring_ + buffer_size;
    sr_ = sample_rate;
    threshold_ = pitch_detail::FiniteOr(threshold, kYinDefaultThreshold);
    size_ = buffer_size;
    Reset();
    return true;
  }

  void Push(const float* mono, int from, int to) {
    if (size_ == 0u) return;
    uint32_t w = write_pos_;
    for (int i = from; i < to; ++i) {
      ring_[w] = mono[i];
      ++w;
      if (w == size_) w = 0;
    }
    write_pos_ = w;
    const uint32_t n = to > from ? static_cast<uint32_t>(to - from) : 0u;
    filled_ = (n >= size_ - filled_) ? size_ : filled_ + n;
  }

  /* Pitch of the latest full window; false before it fills or when unvoiced. */
  bool Poll(PitchResult* out) {
    if (size_ == 0u || filled_ < size_) return false;
    const uint32_t start = write_pos_;
    for (uint32_t i = 0; i < size_; ++i) {
      uint32_t j = start + i;
      if (j >= size_) j -= size_;
      frame_[i] = ring_[j];
    }
    return pitch_detail::YinCore(frame_, size_, sr_, threshold_, d_, cmnd_, out);
  }

  void Reset() {
    for (uint32_t i = 0; i < size_; ++i) ring_[i] = 0.0f;
    write_pos_ = 0;
    filled_ = 0;
  }

 private:
  static constexpr uint32_t kRealFloats = static_cast<uint32_t>(sizeof(real) / sizeof(float));
  real* d_ = nullptr;
  real* cmnd_ = nullptr;
  float* ring_ = nullptr;
  float* frame_ = nullptr;
  real sr_ = 0.0_r, threshold_ = kYinDefaultThreshold;
  uint32_t size_ = 0, write_pos_ = 0, filled_ = 0;
};

}  // namespace bellows
