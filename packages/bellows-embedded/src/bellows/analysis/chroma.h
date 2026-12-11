/* Transcription of src/analysis/chroma.ts.
 *
 * Chroma vectors and key estimation.
 *
 * ChromaFromSpectrum folds a magnitude spectrum into twelve pitch class
 * bins. Each bin maps through the equal-tempered log-frequency scale,
 * pc = round(69 + 12 log2(f / 440)) mod 12 with C = 0, and contributes its
 * power (magnitude squared). Bins below 60 Hz are ignored because their
 * pitch class is unreliable at STFT resolution; bins above 5 kHz to keep
 * inharmonic treble out. The result is normalized to unit maximum.
 *
 * KeyEstimate is Krumhansl-Schmuckler: Pearson correlation of the chroma
 * vector against the 24 rotations of the major and minor probe-tone
 * profiles. confidence is the winning correlation coefficient.
 *
 * ChromaAnalyzer computes each frame's magnitudes only over the bins the
 * fold reads, where the JS fills a magnitude array for every bin first: the
 * same float per bin, one buffer fewer. Poll writes the caller's 12 floats
 * where the JS returns a new array. Math.round is the JS's (halves toward
 * plus infinity), not C's.
 *
 * Math.log2 only picks a pitch class here, and no bin frequency lies within
 * a last-bit error of a class boundary, so the double build gives the
 * TypeScript's chroma, analyzer frames and keys exactly (test/analysis.mjs
 * in bellows-wasm).
 */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/fft.h"

namespace bellows {

enum class KeyMode : uint8_t { kMajor, kMinor };

struct KeyResult {
  /* Pitch class of the tonic, 0 = C .. 11 = B. */
  int key;
  KeyMode mode;
  /* Pearson correlation of the winning profile, higher is more certain. */
  real confidence;
};

/* Krumhansl-Kessler major profile, C first. */
inline constexpr real kMajorProfile[12] = {6.35_r, 2.23_r, 3.48_r, 2.33_r, 4.38_r, 4.09_r,
                                           2.52_r, 5.19_r, 2.39_r, 3.66_r, 2.29_r, 2.88_r};
/* Krumhansl-Kessler minor profile, tonic first. */
inline constexpr real kMinorProfile[12] = {6.33_r, 2.68_r, 3.52_r, 5.38_r, 2.60_r, 3.53_r,
                                           2.54_r, 4.75_r, 3.98_r, 2.69_r, 3.34_r, 3.17_r};

namespace chroma_detail {

inline constexpr real kMinHz = 60.0_r;
inline constexpr real kMaxHz = 5000.0_r;

/* Math.round: the nearest integer, halves toward plus infinity. */
inline real JsRound(real x) {
  const real f = fm::Floor(x);
  return (x - f >= 0.5_r) ? f + 1.0_r : f;
}

/* Pitch class of frequency f, C = 0. f is at least 60 Hz here, so midi is positive. */
inline int PitchClass(real f) {
  const real midi = 69.0_r + 12.0_r * fm::Log2(f / 440.0_r);
  const int r = static_cast<int>(JsRound(midi));
  return ((r % 12) + 12) % 12;
}

/*
 * The bins the fold reads: max(1, ceil(60 / bin_hz)) through
 * min(bins - 1, floor(5000 / bin_hz)), or false for none. Worked in real
 * first so a zero rate or an empty spectrum skips the loop, as in the JS.
 */
inline bool FoldRange(real bin_hz, uint32_t bins, uint32_t* lo, uint32_t* hi) {
  const real l = fm::Ceil(kMinHz / bin_hz);
  const real h = fm::Floor(kMaxHz / bin_hz);
  const real top = static_cast<real>(bins) - 1.0_r;
  const real kl = (l != l) ? l : (l > 1.0_r ? l : 1.0_r);
  const real kh = (h != h) ? h : (h < top ? h : top);
  if (!(kl <= kh)) return false;
  *lo = static_cast<uint32_t>(kl);
  *hi = static_cast<uint32_t>(kh);
  return true;
}

/* Pearson correlation of chroma against profile rotated so index rot is the tonic. */
template <class T>
inline real Correlate(const T* chroma, const real* profile, int rot) {
  real mx = 0.0_r;
  real my = 0.0_r;
  for (int i = 0; i < 12; ++i) {
    mx += chroma[i];
    my += profile[i];
  }
  mx /= 12.0_r;
  my /= 12.0_r;
  real cov = 0.0_r;
  real vx = 0.0_r;
  real vy = 0.0_r;
  for (int pc = 0; pc < 12; ++pc) {
    const real x = static_cast<real>(chroma[pc]) - mx;
    const real y = profile[(pc - rot + 12) % 12] - my;
    cov += x * y;
    vx += x * x;
    vy += y * y;
  }
  const real denom = fm::Sqrt(vx * vy);
  return denom > 0.0_r ? cov / denom : 0.0_r;
}

}  // namespace chroma_detail

/*
 * Fold a magnitude spectrum of size/2 + 1 bins into 12 floats of chroma,
 * normalized to unit maximum. The accumulation rounds to float at every
 * add, as the JS's Float32Array does.
 */
inline void ChromaFromSpectrum(const float* mag, uint32_t bins, real sample_rate, float* chroma) {
  for (int i = 0; i < 12; ++i) chroma[i] = 0.0f;
  const real fft_size = (static_cast<real>(bins) - 1.0_r) * 2.0_r;
  const real bin_hz = sample_rate / fft_size;
  uint32_t k_lo, k_hi;
  if (chroma_detail::FoldRange(bin_hz, bins, &k_lo, &k_hi)) {
    for (uint32_t k = k_lo; k <= k_hi; ++k) {
      const int pc = chroma_detail::PitchClass(static_cast<real>(k) * bin_hz);
      chroma[pc] = static_cast<real>(chroma[pc]) + static_cast<real>(mag[k]) * mag[k];
    }
  }
  real max = 0.0_r;
  for (int i = 0; i < 12; ++i) {
    if (chroma[i] > max) max = chroma[i];
  }
  if (max > 0.0_r) {
    for (int i = 0; i < 12; ++i) chroma[i] = static_cast<real>(chroma[i]) / max;
  }
}

/* Krumhansl-Schmuckler key estimation over 12 values of chroma (float or real). */
template <class T>
inline KeyResult KeyEstimate(const T* chroma) {
  KeyResult best = {0, KeyMode::kMajor, -static_cast<real>(INFINITY)};
  for (int key = 0; key < 12; ++key) {
    const real r_maj = chroma_detail::Correlate(chroma, kMajorProfile, key);
    if (r_maj > best.confidence) best = {key, KeyMode::kMajor, r_maj};
    const real r_min = chroma_detail::Correlate(chroma, kMinorProfile, key);
    if (r_min > best.confidence) best = {key, KeyMode::kMinor, r_min};
  }
  return best;
}

struct ChromaOptions {
  /* STFT frame length, a power of two. */
  uint32_t frame_size = 4096;
  /* STFT hop in samples, in [1, frame_size]. */
  uint32_t hop = 2048;
};

/*
 * Push-based chroma. Accumulates unnormalized chroma over every STFT frame
 * since the last poll; Poll writes the normalized mean, or returns false
 * when no frame completed since the last poll. Storage, sized by
 * Samples(frame_size), holds the transform, the window, the ring, the
 * windowed frame and the bins.
 */
class ChromaAnalyzer {
 public:
  static constexpr uint32_t Samples(uint32_t frame_size) {
    return RealFft::Samples(frame_size) + 3u * frame_size + 2u * (frame_size / 2u + 1u);
  }

  /* False for a frame size that is not a power of two of at least 2, a hop outside [1, frame_size]
   * (the JS throws for both), or short or misaligned storage. */
  bool Init(real sample_rate, float* buf, uint32_t len, const ChromaOptions& opts = ChromaOptions()) {
    size_ = 0;
    const uint32_t n = opts.frame_size;
    if (!fft_detail::IsPow2(n) || n < 2u || opts.hop < 1u || opts.hop > n) return false;
    if (buf == nullptr || len < Samples(n)) return false;
    if (!fft_.Init(n, buf, RealFft::Samples(n))) return false;
    const uint32_t bins = n / 2u + 1u;
    window_ = buf + RealFft::Samples(n);
    ring_ = window_ + n;
    fft_in_ = ring_ + n;
    re_ = fft_in_ + n;
    im_ = re_ + bins;
    Hann(window_, n);
    sr_ = sample_rate;
    hop_ = opts.hop;
    size_ = n;
    Reset();
    return true;
  }

  void Push(const float* mono, int from, int to) {
    if (size_ == 0u) return;
    for (int i = from; i < to; ++i) {
      ring_[write_pos_] = mono[i];
      if (++write_pos_ == size_) write_pos_ = 0;
      if (++total_samples_ == next_frame_at_) {
        ProcessFrame();
        next_frame_at_ += hop_;
      }
    }
  }

  /* Normalized mean chroma over the frames since the last poll into out[12], or false. */
  bool Poll(float* out) {
    if (frames_ == 0u) return false;
    real max = 0.0_r;
    for (int i = 0; i < 12; ++i) {
      if (accum_[i] > max) max = accum_[i];
    }
    for (int i = 0; i < 12; ++i) out[i] = max > 0.0_r ? accum_[i] / max : 0.0_r;
    for (int i = 0; i < 12; ++i) accum_[i] = 0.0_r;
    frames_ = 0;
    return true;
  }

  void Reset() {
    for (uint32_t i = 0; i < size_; ++i) ring_[i] = 0.0f;
    for (int i = 0; i < 12; ++i) accum_[i] = 0.0_r;
    write_pos_ = 0;
    total_samples_ = 0;
    next_frame_at_ = size_;
    frames_ = 0;
  }

 private:
  void ProcessFrame() {
    const uint32_t n = size_;
    const uint32_t start = write_pos_;
    for (uint32_t i = 0; i < n; ++i) {
      uint32_t j = start + i;
      if (j >= n) j -= n;
      fft_in_[i] = static_cast<real>(ring_[j]) * window_[i];
    }
    fft_.Forward(fft_in_, re_, im_);
    const uint32_t bins = (n >> 1) + 1u;
    const real bin_hz = sr_ / static_cast<real>(n);
    uint32_t k_lo, k_hi;
    if (chroma_detail::FoldRange(bin_hz, bins, &k_lo, &k_hi)) {
      for (uint32_t k = k_lo; k <= k_hi; ++k) {
        /* the JS stores the magnitude in a Float32Array before squaring it */
        const float m = fm::Sqrt(static_cast<real>(re_[k]) * re_[k] + static_cast<real>(im_[k]) * im_[k]);
        accum_[chroma_detail::PitchClass(static_cast<real>(k) * bin_hz)] += static_cast<real>(m) * m;
      }
    }
    ++frames_;
  }

  RealFft fft_;
  float* window_ = nullptr;
  float* ring_ = nullptr;
  float* fft_in_ = nullptr;
  float* re_ = nullptr;
  float* im_ = nullptr;
  real accum_[12] = {};
  real sr_ = 0.0_r;
  uint32_t size_ = 0, hop_ = 0;
  uint32_t write_pos_ = 0, total_samples_ = 0, next_frame_at_ = 0, frames_ = 0;
};

}  // namespace bellows
