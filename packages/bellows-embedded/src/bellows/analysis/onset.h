/* Transcription of src/analysis/onset.ts.
 *
 * Spectral flux onset detection and inter-onset tempo estimation.
 *
 * The detector slides a windowed STFT (frame 1024, hop 256 by default)
 * over the input, computes half-wave rectified spectral flux between
 * consecutive magnitude frames, and marks a frame as an onset when its flux
 * is a local maximum above an adaptive threshold: the median of the
 * trailing flux window times a multiplier plus an absolute floor. A
 * refractory period suppresses doubles. Flux is normalized by the bin count
 * so thresholds do not depend on the frame size.
 *
 * Onset times are the start time of the peak frame, frame * hop / rate.
 * The local-maximum test needs one frame of lookahead, so a candidate is
 * confirmed when the following frame arrives.
 *
 * EstimateTempo builds a histogram of inter-onset intervals (spans of one
 * to four onsets, weighted by 1 / span), folds each candidate tempo into
 * [75, 150) bpm by doubling or halving, and reads the peak. Tempi outside
 * that band report a factor-of-two fold: 60 and 240 bpm both land on 120.
 *
 * Departures, none of which changes a value. The JS keeps a magnitude
 * array and copies it to the previous one after each frame; here each
 * magnitude goes straight into the previous array once its rise is taken,
 * which is the only place the JS reads either. The JS's pending onsets are
 * a growing list; here they are a queue of kOnsetPending times, at most one
 * per frame, drained by Poll into the caller's array (a push of n samples
 * finishes at most ceil(n / hop) frames, so polling every block never
 * overflows it; Dropped() counts any that did). DetectOnsets feeds the
 * buffer in hop-sized pieces and drains after each, so its output has no
 * limit but the caller's capacity. EstimateTempo takes onset times; for
 * audio, run DetectOnsets first, which is what the JS overload does.
 *
 * Only sqrt and the Hann window's cos, so the double build gives the
 * TypeScript's onset times and tempi exactly (test/analysis.mjs in
 * bellows-wasm).
 */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/fft.h"

namespace bellows {

struct OnsetOptions {
  /* STFT frame length, a power of two. */
  uint32_t frame_size = 1024;
  /* STFT hop in samples, in [1, frame_size]. */
  uint32_t hop = 256;
  /* Trailing frames in the median filter. */
  uint32_t median_window = 21;
  /* The threshold is multiplier * median + floor. */
  real multiplier = 1.5_r;
  real floor = 0.01_r;
  /* Minimum time between reported onsets, seconds. */
  real refractory = 0.08_r;
};

struct TempoEstimate {
  real bpm;
  /* Fraction of histogram mass under the winning peak, 0 to 1. */
  real confidence;
};

/* Onsets the detector holds between polls. */
inline constexpr uint32_t kOnsetPending = 16;

/*
 * Streaming spectral flux onset detector. Storage, sized by Samples(opts),
 * holds the flux history and its sort scratch (real, so 8-byte aligned in a
 * double build), the transform, the window, the ring, the windowed frame,
 * the bins and the previous magnitudes.
 */
class OnsetDetector {
 public:
  static constexpr uint32_t Samples(const OnsetOptions& opts) {
    /* past 2^26 a term no longer fits uint32_t arithmetic: no storage is that long, so Init refuses it */
    if (opts.frame_size > (1u << 26) || opts.median_window > (1u << 26)) return 0xffffffffu;
    return kRealFloats * 2u * opts.median_window + RealFft::Samples(opts.frame_size) + 3u * opts.frame_size +
           3u * (opts.frame_size / 2u + 1u);
  }

  /* False for a frame size that is not a power of two of at least 2, a hop outside [1, frame_size]
   * (the JS throws for both), or short or misaligned storage. */
  bool Init(real sample_rate, float* buf, uint32_t len, const OnsetOptions& opts = OnsetOptions()) {
    size_ = 0;
    const uint32_t n = opts.frame_size;
    if (!fft_detail::IsPow2(n) || n < 2u || opts.hop < 1u || opts.hop > n) return false;
    if (buf == nullptr || len < Samples(opts) || !TwiddleAligned(buf)) return false;
    const uint32_t bins = n / 2u + 1u;
    history_ = reinterpret_cast<real*>(buf);
    sorted_ = history_ + opts.median_window;
    float* fft_buf = buf + kRealFloats * 2u * opts.median_window;
    if (!fft_.Init(n, fft_buf, RealFft::Samples(n))) return false;
    window_ = fft_buf + RealFft::Samples(n);
    ring_ = window_ + n;
    fft_in_ = ring_ + n;
    re_ = fft_in_ + n;
    im_ = re_ + bins;
    prev_mag_ = im_ + bins;
    Hann(window_, n);
    sr_ = sample_rate;
    hop_ = opts.hop;
    median_window_ = opts.median_window;
    multiplier_ = opts.multiplier;
    floor_ = opts.floor;
    refractory_ = opts.refractory;
    size_ = n;
    Reset();
    return true;
  }

  void Push(const float* mono, int from, int to) {
    if (size_ == 0u) return;
    for (int i = from; i < to; ++i) PushSample(mono[i]);
  }

  /* One sample, for a caller with no buffer (DetectOnsets' silent tail). */
  void PushSample(float x) {
    if (size_ == 0u) return;
    ring_[write_pos_] = x;
    if (++write_pos_ == size_) write_pos_ = 0;
    if (++total_samples_ == next_frame_at_) {
      ProcessFrame();
      next_frame_at_ += hop_;
    }
  }

  /* Onset times in seconds detected since the last poll, up to cap of them, oldest first. Returns
   * the count written; any beyond cap stay queued for the next poll. */
  uint32_t Poll(real* out, uint32_t cap) {
    const uint32_t n = pending_count_ < cap ? pending_count_ : cap;
    for (uint32_t i = 0; i < n; ++i) out[i] = pending_[i];
    for (uint32_t i = n; i < pending_count_; ++i) pending_[i - n] = pending_[i];
    pending_count_ -= n;
    return n;
  }

  /* Onsets lost because the queue was full when they were found. */
  uint32_t Dropped() const { return dropped_; }

  void Reset() {
    for (uint32_t i = 0; i < size_; ++i) ring_[i] = 0.0f;
    for (uint32_t i = 0; i < size_ / 2u + 1u; ++i) prev_mag_[i] = 0.0f;
    write_pos_ = 0;
    total_samples_ = 0;
    next_frame_at_ = size_;
    frame_index_ = 0;
    history_len_ = 0;
    history_pos_ = 0;
    flux_prev_ = 0.0_r;
    flux_prev_prev_ = 0.0_r;
    last_onset_time_ = -static_cast<real>(INFINITY);
    pending_count_ = 0;
    dropped_ = 0;
  }

 private:
  static constexpr uint32_t kRealFloats = static_cast<uint32_t>(sizeof(real) / sizeof(float));

  void ProcessFrame() {
    const uint32_t n = size_;
    const uint32_t bins = (n >> 1) + 1u;
    const uint32_t start = write_pos_;
    for (uint32_t i = 0; i < n; ++i) {
      uint32_t j = start + i;
      if (j >= n) j -= n;
      fft_in_[i] = static_cast<real>(ring_[j]) * window_[i];
    }
    fft_.Forward(fft_in_, re_, im_);

    real flux = 0.0_r;
    for (uint32_t k = 0; k < bins; ++k) {
      const real m = fm::Sqrt(static_cast<real>(re_[k]) * re_[k] + static_cast<real>(im_[k]) * im_[k]);
      const real rise = m - prev_mag_[k];
      if (rise > 0.0_r) flux += rise;
      prev_mag_[k] = m;
    }
    flux /= static_cast<real>(bins);

    /* This frame just produced flux; the one before is the candidate, with the trailing history
     * holding flux values up to the one before that. */
    const uint32_t f = frame_index_;
    if (f >= 1u) {
      const real cand = flux_prev_;
      const real thr = multiplier_ * MedianOfHistory() + floor_;
      if (cand > thr && cand >= flux_prev_prev_ && cand > flux) {
        const real t = (static_cast<real>(f - 1u) * static_cast<real>(hop_)) / sr_;
        if (t - last_onset_time_ >= refractory_) {
          if (pending_count_ < kOnsetPending) {
            pending_[pending_count_++] = t;
          } else {
            ++dropped_;
          }
          last_onset_time_ = t;
        }
      }
      /* the candidate joins the history only after its own evaluation */
      if (median_window_ > 0u) {
        history_[history_pos_] = cand;
        history_pos_ = (history_pos_ + 1u) % median_window_;
        if (history_len_ < median_window_) ++history_len_;
      }
    }
    flux_prev_prev_ = flux_prev_;
    flux_prev_ = flux;
    ++frame_index_;
  }

  real MedianOfHistory() {
    const uint32_t len = history_len_;
    if (len == 0u) return 0.0_r;
    /* insertion sort into the scratch array */
    for (uint32_t i = 0; i < len; ++i) {
      const real v = history_[i];
      int64_t j = static_cast<int64_t>(i) - 1;
      while (j >= 0 && sorted_[j] > v) {
        sorted_[j + 1] = sorted_[j];
        --j;
      }
      sorted_[j + 1] = v;
    }
    const uint32_t mid = len >> 1;
    return (len % 2u == 1u) ? sorted_[mid] : 0.5_r * (sorted_[mid - 1u] + sorted_[mid]);
  }

  RealFft fft_;
  real* history_ = nullptr;
  real* sorted_ = nullptr;
  float* window_ = nullptr;
  float* ring_ = nullptr;
  float* fft_in_ = nullptr;
  float* re_ = nullptr;
  float* im_ = nullptr;
  float* prev_mag_ = nullptr;
  real sr_ = 0.0_r, multiplier_ = 1.5_r, floor_ = 0.01_r, refractory_ = 0.08_r;
  real flux_prev_ = 0.0_r, flux_prev_prev_ = 0.0_r, last_onset_time_ = 0.0_r;
  real pending_[kOnsetPending] = {};
  uint32_t size_ = 0, hop_ = 0, median_window_ = 0;
  uint32_t write_pos_ = 0, total_samples_ = 0, next_frame_at_ = 0, frame_index_ = 0;
  uint32_t history_len_ = 0, history_pos_ = 0;
  uint32_t pending_count_ = 0, dropped_ = 0;
};

/*
 * One-shot onset detection over a whole buffer, with the detector built in
 * the caller's storage (OnsetDetector::Samples(opts) floats). Onset times in
 * seconds go to out, up to cap of them. Returns the number found, which can
 * exceed cap (only cap are written), or -1 for bad options or storage.
 */
inline int32_t DetectOnsets(const float* buffer, uint32_t n, real sample_rate, real* out, uint32_t cap, float* storage,
                            uint32_t storage_len, const OnsetOptions& opts = OnsetOptions()) {
  OnsetDetector det;
  if (!det.Init(sample_rate, storage, storage_len, opts)) return -1;
  uint32_t found = 0;
  real t;
  const auto drain = [&]() {
    while (det.Poll(&t, 1u) == 1u) {
      /* times past the end of the buffer came from the silent tail */
      if (t * sample_rate < static_cast<real>(n)) {
        if (found < cap) out[found] = t;
        ++found;
      }
    }
  };
  for (uint32_t i = 0; i < n; i += opts.hop) {
    const uint32_t end = (n - i > opts.hop) ? i + opts.hop : n;
    det.Push(buffer, static_cast<int>(i), static_cast<int>(end));
    drain();
  }
  /* flush with silence so the trailing frames get their lookahead */
  const uint32_t tail = opts.frame_size + opts.hop;
  for (uint32_t i = 0; i < tail; ++i) {
    det.PushSample(0.0f);
    drain();
  }
  return static_cast<int32_t>(found);
}

/*
 * Tempo from onset times in seconds. bpm 0 with confidence 0 when there are
 * too few onsets to vote.
 */
inline TempoEstimate EstimateTempo(const real* onsets, uint32_t count) {
  constexpr int kLo = 75;
  constexpr int kHi = 150;
  constexpr int kBins = kHi - kLo;
  if (count < 3u) return {0.0_r, 0.0_r};

  real hist[kBins] = {};
  real total = 0.0_r;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t j_max = (count < i + 5u) ? count : i + 5u;
    for (uint32_t j = i + 1u; j < j_max; ++j) {
      const real d = onsets[j] - onsets[i];
      if (d < 0.15_r || d > 4.0_r) continue;
      real bpm = 60.0_r / d;
      while (bpm < static_cast<real>(kLo)) bpm *= 2.0_r;
      while (bpm >= static_cast<real>(kHi)) bpm /= 2.0_r;
      const real w = 1.0_r / static_cast<real>(j - i);
      const real pos = bpm - static_cast<real>(kLo);
      /* a NaN interval votes nowhere, as a NaN index writes nowhere in a typed array */
      if (pos >= 0.0_r && pos < static_cast<real>(kBins)) {
        const real b0r = fm::Floor(pos);
        const int b0 = static_cast<int>(b0r);
        const real frac = pos - b0r;
        hist[b0] += w * (1.0_r - frac);
        if (b0 + 1 < kBins) hist[b0 + 1] += w * frac;
      }
      total += w;
    }
  }
  if (total <= 0.0_r) return {0.0_r, 0.0_r};

  int peak = 0;
  for (int b = 1; b < kBins; ++b) {
    if (hist[b] > hist[peak]) peak = b;
  }

  /* refine over the peak and its neighbours by centre of mass */
  real mass = 0.0_r;
  real moment = 0.0_r;
  const int lo = peak - 1 > 0 ? peak - 1 : 0;
  const int hi = peak + 1 < kBins - 1 ? peak + 1 : kBins - 1;
  for (int b = lo; b <= hi; ++b) {
    mass += hist[b];
    moment += static_cast<real>(b) * hist[b];
  }
  if (mass <= 0.0_r) return {0.0_r, 0.0_r};
  return {static_cast<real>(kLo) + moment / mass, mass / total};
}

}  // namespace bellows
