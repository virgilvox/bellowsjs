/* Transcription of src/dsp/stft.ts: StftProcessor, Stft, Istft and
 * colaNorm.
 *
 * StftProcessor is streaming analysis, modify, resynthesis: one sample in,
 * one sample out, and every hop samples a windowed frame goes through the
 * forward transform, a spectral callback that edits the size/2 + 1 bins in
 * place, the inverse transform and overlap-add. Synthesis divides by the
 * exact per-position sum of analysis window times synthesis window
 * (ColaNorm), so an unmodified frame reconstructs at unity gain. Hann on
 * both sides unless the caller passes a window, as in the JS, and the
 * window is copied into the caller's buffer, so it need not outlive Init.
 *
 * Same timing as the JS, sample for sample: latency is one full window,
 * the first frame runs after the first hop samples with the rest of the
 * window still zero, and the first hop outputs are silence. Measured
 * against stft.ts at 1024/256 and 2048/512 on a sine plus noise, with and
 * without half the bins zeroed: within 3.6e-7 of full scale at every
 * sample, 1.9e-7 relative RMS (test/spectral-dsp.mjs in bellows-wasm).
 *
 * StftExt is the analysis half alone and IstftExt the synthesis half, as
 * Stft and Istft are in the JS. Stft delivers each frame to a callback, or
 * queues it for NextFrame; the JS queue is a list that grows, and this one
 * is a ring of frames sized by the caller, which drops its oldest frame
 * when a push overruns it and counts the drop (see StftExt).
 *
 * Storage is split in two. StftCommon is what any number of processors of
 * one size and hop can share: the window, the reciprocal COLA sum, the
 * transform tables and the frame scratch, safe to share because a frame
 * runs to completion inside Tick. StftProcessorExt is one channel's
 * state: the input window, the finished output and the overlap-add
 * accumulator. Every class carves a caller buffer sized by its Samples()
 * (8-byte aligned in the double build, for the transform's tables), and a
 * short buffer or an impossible size and hop makes Init return false.
 */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/dsp/fft.h"

namespace bellows {

/*
 * Steady-state overlap-add gain at each offset j in [0, hop): the sum over
 * frame offsets k of win_a[j + k hop] * win_s[j + k hop]. For Hann on both
 * sides at hop = n/4 this is the constant 1.5.
 */
inline void ColaNorm(const float* win_a, const float* win_s, uint32_t n, uint32_t hop,
                     float* norm) {
  for (uint32_t j = 0; j < hop; ++j) {
    real s = 0.0_r;
    for (uint32_t k = j; k < n; k += hop) s += static_cast<real>(win_a[k]) * win_s[k];
    norm[j] = s;
  }
}

namespace stft_detail {

/* Below this the analysis contributed essentially nothing at an offset, and
 * the JS refuses the window and hop (COLA_GUARD in stft.ts). */
inline constexpr real kColaGuard = 1e-6_r;

/* invColaNorm: the reciprocal COLA sum into inv[0 .. hop), or false where
 * a sum is at or below the guard and the JS throws. */
inline bool InvColaNorm(const float* win_a, const float* win_s, uint32_t n, uint32_t hop, float* inv) {
  ColaNorm(win_a, win_s, n, hop, inv);
  for (uint32_t j = 0; j < hop; ++j) {
    if (!(inv[j] > kColaGuard)) return false;
    inv[j] = 1.0_r / inv[j];
  }
  return true;
}

/* The JS window argument: the caller's n samples copied, or Hann. */
inline void TakeWindow(float* dst, const float* window, uint32_t n) {
  if (window == nullptr) {
    Hann(dst, n);
    return;
  }
  for (uint32_t i = 0; i < n; ++i) dst[i] = window[i];
}

inline constexpr uint32_t Saturate(uint64_t x) { return x < 0xffffffffu ? static_cast<uint32_t>(x) : 0xffffffffu; }

inline bool ValidSizes(uint32_t n, uint32_t hop) {
  return n >= 2u && fft_detail::IsPow2(n) && n <= fft_detail::kMaxPoints && hop >= 1u && hop <= n;
}

}  // namespace stft_detail

class StftCommon {
 public:
  /* Transform, window, reciprocal COLA sum, frame scratch, the two bin
   * arrays. The transform comes first so its tables are aligned whatever
   * the hop. */
  static constexpr uint32_t Samples(uint32_t n, uint32_t hop) {
    return RealFft::Samples(n) + n + hop + n + 2u * (n / 2u + 1u);
  }

  /*
   * False for a size that is not a power of two of at least 2, a hop
   * outside [1, n], a short buffer, or a window and hop that cannot
   * reconstruct: the JS throws in each of those cases. The last is an
   * overlap-add sum at or below 1e-6 at some offset, which is where the
   * JS draws the line (COLA_GUARD in stft.ts); Hann reaches it at
   * hop = n, where the window is zero at its first sample.
   *
   * window, when given, is n samples used for analysis and synthesis
   * both, as the JS StftProcessor uses its one window argument; it is
   * copied. nullptr is Hann.
   */
  bool Init(uint32_t n, uint32_t hop, float* buf, uint32_t len, const float* window = nullptr) {
    n_ = 0;
    if (!stft_detail::ValidSizes(n, hop)) return false;
    if (buf == nullptr || len < Samples(n, hop)) return false;
    const uint32_t bins = n / 2u + 1u;
    float* fft_buf = buf;
    win_ = fft_buf + RealFft::Samples(n);
    inv_norm_ = win_ + n;
    scratch_ = inv_norm_ + hop;
    re_ = scratch_ + n;
    im_ = re_ + bins;
    if (!fft_.Init(n, fft_buf, RealFft::Samples(n))) return false;
    stft_detail::TakeWindow(win_, window, n);
    if (!stft_detail::InvColaNorm(win_, win_, n, hop, inv_norm_)) return false;
    n_ = n;
    hop_ = hop;
    bins_ = bins;
    return true;
  }

  uint32_t Size() const { return n_; }
  uint32_t Hop() const { return hop_; }
  uint32_t Bins() const { return bins_; }

 private:
  friend class StftProcessorExt;
  RealFft fft_;
  float* win_ = nullptr;
  float* inv_norm_ = nullptr;
  float* scratch_ = nullptr;
  float* re_ = nullptr;
  float* im_ = nullptr;
  uint32_t n_ = 0, hop_ = 0, bins_ = 0;
};

class StftProcessorExt {
 public:
  /* Input window, finished output, overlap-add accumulator. */
  static constexpr uint32_t Samples(uint32_t n, uint32_t hop) { return n + hop + n; }

  /* common must be initialised and outlive this. Clears the state. */
  bool Init(StftCommon* common, float* buf, uint32_t len) {
    c_ = nullptr;
    if (common == nullptr || common->Size() == 0u || buf == nullptr) return false;
    const uint32_t n = common->Size();
    const uint32_t hop = common->Hop();
    if (len < Samples(n, hop)) return false;
    in_ = buf;
    out_ = in_ + n;
    acc_ = out_ + hop;
    c_ = common;
    rover_start_ = n - hop;
    Reset();
    return true;
  }

  /* Input to output delay in samples: one full window. */
  uint32_t Latency() const { return c_ ? c_->n_ : 0u; }

  /*
   * Feed one sample, get one sample delayed by Latency(). Every hop
   * samples, spectral(re, im) is called with the bins of the frame that
   * just completed and edits them in place.
   */
  template <class F>
  real Tick(real x, F&& spectral) {
    if (c_ == nullptr) return 0.0_r;
    const real y = out_[rover_ - rover_start_];
    in_[rover_] = x;
    if (++rover_ == c_->n_) {
      Frame(spectral);
      rover_ = rover_start_;
    }
    return y;
  }

  void Reset() {
    if (c_ == nullptr) return;
    const uint32_t n = c_->n_;
    for (uint32_t i = 0; i < n; ++i) in_[i] = 0.0_r;
    for (uint32_t i = 0; i < c_->hop_; ++i) out_[i] = 0.0_r;
    for (uint32_t i = 0; i < n; ++i) acc_[i] = 0.0_r;
    rover_ = rover_start_;
  }

 private:
  template <class F>
  void Frame(F& spectral) {
    StftCommon& c = *c_;
    const uint32_t n = c.n_;
    const uint32_t hop = c.hop_;
    float* sc = c.scratch_;
    const float* w = c.win_;
    for (uint32_t j = 0; j < n; ++j) sc[j] = in_[j] * w[j];
    c.fft_.Forward(sc, c.re_, c.im_);
    spectral(c.re_, c.im_);
    c.fft_.Inverse(c.re_, c.im_, sc);
    float* acc = acc_;
    for (uint32_t j = 0; j < n; ++j) acc[j] += static_cast<real>(sc[j]) * w[j];
    for (uint32_t j = 0; j < hop; ++j) out_[j] = acc[j] * c.inv_norm_[j];
    for (uint32_t j = 0; j + hop < n; ++j) acc[j] = acc[j + hop];
    for (uint32_t j = n - hop; j < n; ++j) acc[j] = 0.0_r;
    for (uint32_t j = 0; j + hop < n; ++j) in_[j] = in_[j + hop];
  }

  StftCommon* c_ = nullptr;
  float* in_ = nullptr;
  float* out_ = nullptr;
  float* acc_ = nullptr;
  uint32_t rover_start_ = 0, rover_ = 0;
};

/* ------------------------------------------------------------------ */
/* Analysis alone: Stft                                                 */
/* ------------------------------------------------------------------ */

/*
 * Push-based streaming analysis. Every hop samples, once n have arrived, a
 * windowed frame of the last n samples is transformed and either handed to
 * the callback given to Push or queued for NextFrame, as the JS delivers to
 * onFrame or to its queue. Any hop in [1, n]: analysis alone has no
 * reconstruction to protect, so no COLA test.
 *
 * The queue holds up to `queue` frames, set at Samples and Init. The JS
 * queue grows without bound; this one cannot, so a frame that would
 * overrun it pushes out the oldest queued frame and Dropped() counts it. A
 * caller that drains after every push of at most queue * hop samples never
 * sees a drop. Buffer reuse is the JS contract: a frame NextFrame returns,
 * and the bins a callback sees, stay valid until the next Push.
 */
class StftExt {
 public:
  /* Transform, window, input ring, frame scratch, then frames of
   * 2 * (n/2 + 1): the callback's, and `queue` more for the queue. */
  static constexpr uint32_t Samples(uint32_t n, uint32_t queue = 0) {
    /* in 64 bits and saturated, so a huge queue cannot wrap past the length check */
    return stft_detail::Saturate(static_cast<uint64_t>(RealFft::Samples(n)) + 3u * static_cast<uint64_t>(n) +
                    2u * static_cast<uint64_t>(n / 2u + 1u) * (static_cast<uint64_t>(queue) + 1u));
  }

  /* window, when given, is n samples, copied; nullptr is Hann. False for a
   * size or hop the JS throws on, or a short buffer. */
  bool Init(uint32_t n, uint32_t hop, float* buf, uint32_t len, uint32_t queue = 0,
            const float* window = nullptr) {
    n_ = 0;
    if (!stft_detail::ValidSizes(n, hop)) return false;
    if (buf == nullptr || len < Samples(n, queue)) return false;
    if (!fft_.Init(n, buf, RealFft::Samples(n))) return false;
    win_ = buf + RealFft::Samples(n);
    ring_ = win_ + n;
    scratch_ = ring_ + n;
    frames_ = scratch_ + n;
    stft_detail::TakeWindow(win_, window, n);
    n_ = n;
    hop_ = hop;
    bins_ = n / 2u + 1u;
    queue_cap_ = queue;
    Reset();
    return true;
  }

  uint32_t Size() const { return n_; }
  uint32_t Hop() const { return hop_; }
  uint32_t Bins() const { return bins_; }
  /* Samples from the first of a frame's window to the moment it is emitted. */
  uint32_t Latency() const { return n_; }
  /* Frames pushed out of a full queue since Init or Reset. */
  uint32_t Dropped() const { return dropped_; }
  /* Frames waiting for NextFrame. */
  uint32_t Queued() const { return queued_; }

  /* Feed x[from .. to); each frame completed goes to on_frame(re, im),
   * bins it may read but must not keep past the next Push. */
  template <class F>
  void Push(const float* x, int from, int to, F&& on_frame) {
    for (int i = from; i < to; ++i) {
      if (Feed(x[i])) {
        float* re = frames_;
        float* im = re + bins_;
        Emit(re, im);
        on_frame(static_cast<const float*>(re), static_cast<const float*>(im));
      }
    }
  }

  /* Feed x[from .. to) and queue the frames it completes. */
  void Push(const float* x, int from, int to) {
    for (int i = from; i < to; ++i) {
      if (!Feed(x[i])) continue;
      if (queue_cap_ == 0u) {
        ++dropped_;
        continue;
      }
      if (queued_ == queue_cap_) {
        head_ = (head_ + 1u) % queue_cap_;
        --queued_;
        ++dropped_;
      }
      float* re = Slot((head_ + queued_) % queue_cap_);
      Emit(re, re + bins_);
      ++queued_;
    }
  }

  /* The oldest queued frame, or false when there is none. */
  bool NextFrame(const float** re, const float** im) {
    if (queued_ == 0u) return false;
    const float* f = Slot(head_);
    head_ = (head_ + 1u) % queue_cap_;
    --queued_;
    if (re != nullptr) *re = f;
    if (im != nullptr) *im = f + bins_;
    return true;
  }

  void Reset() {
    if (n_ == 0u) return;
    for (uint32_t i = 0; i < n_; ++i) ring_[i] = 0.0_r;
    ring_pos_ = 0;
    until_ = n_;
    head_ = 0;
    queued_ = 0;
    dropped_ = 0;
  }

 private:
  /* One sample into the ring; true when it completes a frame. */
  bool Feed(float v) {
    if (n_ == 0u) return false;
    ring_[ring_pos_] = v;
    ring_pos_ = (ring_pos_ + 1u) & (n_ - 1u);
    if (--until_ == 0u) {
      until_ = hop_;
      return true;
    }
    return false;
  }

  /* The window over the ring from its oldest sample, transformed. */
  void Emit(float* re, float* im) {
    const uint32_t mask = n_ - 1u;
    const uint32_t start = ring_pos_;
    for (uint32_t j = 0; j < n_; ++j) scratch_[j] = static_cast<real>(ring_[(start + j) & mask]) * win_[j];
    fft_.Forward(scratch_, re, im);
  }

  /* Queue slot k; slot 0 of frames_ is the callback's. */
  float* Slot(uint32_t k) const { return frames_ + 2u * bins_ * (k + 1u); }

  RealFft fft_;
  float* win_ = nullptr;
  float* ring_ = nullptr;
  float* scratch_ = nullptr;
  float* frames_ = nullptr;
  uint32_t n_ = 0, hop_ = 0, bins_ = 0;
  uint32_t ring_pos_ = 0, until_ = 0;
  uint32_t queue_cap_ = 0, head_ = 0, queued_ = 0, dropped_ = 0;
};

/* ------------------------------------------------------------------ */
/* Synthesis alone: Istft                                               */
/* ------------------------------------------------------------------ */

/*
 * Overlap-add synthesis. Each PushFrame takes one spectrum of n/2 + 1
 * bins, inverse transforms it, applies the synthesis window, overlap-adds,
 * and writes the hop samples it completes to out[at .. at + hop). Frames
 * are taken to arrive one hop apart, as from a StftExt of the same size
 * and hop. The COLA sum uses the analysis window (the synthesis window
 * when none is given), so a windowed analysis frame passed through
 * untouched reconstructs at unity gain.
 */
class IstftExt {
 public:
  /* Transform, synthesis window, reciprocal COLA sum, accumulator, scratch. */
  static constexpr uint32_t Samples(uint32_t n, uint32_t hop) {
    return RealFft::Samples(n) + n + hop + n + n;
  }

  /*
   * window is the synthesis window, copied; nullptr is Hann. analysis is
   * the analysis window the frames were made with, read here for the COLA
   * sum and not kept; nullptr means the synthesis window. False for a size
   * or hop the JS throws on, a pair that cannot reconstruct (an overlap-add
   * sum at or below 1e-6, as the JS refuses), or a short buffer.
   */
  bool Init(uint32_t n, uint32_t hop, float* buf, uint32_t len, const float* window = nullptr,
            const float* analysis = nullptr) {
    n_ = 0;
    if (!stft_detail::ValidSizes(n, hop)) return false;
    if (buf == nullptr || len < Samples(n, hop)) return false;
    if (!fft_.Init(n, buf, RealFft::Samples(n))) return false;
    win_ = buf + RealFft::Samples(n);
    inv_norm_ = win_ + n;
    acc_ = inv_norm_ + hop;
    scratch_ = acc_ + n;
    stft_detail::TakeWindow(win_, window, n);
    if (!stft_detail::InvColaNorm(analysis != nullptr ? analysis : win_, win_, n, hop, inv_norm_)) {
      return false;
    }
    n_ = n;
    hop_ = hop;
    Reset();
    return true;
  }

  uint32_t Size() const { return n_; }
  uint32_t Hop() const { return hop_; }

  /* One frame in, out[at .. at + hop) out. */
  void PushFrame(const float* re, const float* im, float* out, int at) {
    if (n_ == 0u) return;
    const uint32_t n = n_;
    const uint32_t hop = hop_;
    fft_.Inverse(re, im, scratch_);
    float* acc = acc_;
    for (uint32_t j = 0; j < n; ++j) acc[j] += static_cast<real>(scratch_[j]) * win_[j];
    for (uint32_t j = 0; j < hop; ++j) out[at + static_cast<int>(j)] = static_cast<real>(acc[j]) * inv_norm_[j];
    for (uint32_t j = 0; j + hop < n; ++j) acc[j] = acc[j + hop];
    for (uint32_t j = n - hop; j < n; ++j) acc[j] = 0.0_r;
  }

  void Reset() {
    if (n_ == 0u) return;
    for (uint32_t j = 0; j < n_; ++j) acc_[j] = 0.0_r;
  }

 private:
  RealFft fft_;
  float* win_ = nullptr;
  float* inv_norm_ = nullptr;
  float* acc_ = nullptr;
  float* scratch_ = nullptr;
  uint32_t n_ = 0, hop_ = 0;
};

}  // namespace bellows
