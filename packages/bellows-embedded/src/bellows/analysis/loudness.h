/* Transcription of src/analysis/loudness.ts.
 *
 * EBU R128 / ITU-R BS.1770-4 loudness metering.
 *
 * K-weighting is two biquads: a +4 dB high shelf near 1681.97 Hz followed
 * by a high-pass near 38.13 Hz. BS.1770 publishes only the 48 kHz table,
 * but the table is the bilinear transform of a fixed analog prototype, so
 * the coefficients for any rate follow from the prototype parameters (De
 * Man 2014) with K = tan(pi f0 / fs) prewarping; at 48 kHz they reproduce
 * the published coefficients. The formulas are in loudness.ts.
 *
 * Measurement follows BS.1770-4 and EBU Tech 3341/3342: mean square of the
 * K-weighted signal per channel with unit channel weights, 400 ms momentary
 * and 3 s short-term windows at 75 percent overlap, integrated loudness with
 * absolute (-70 LUFS) then relative (-10 LU) gating over 400 ms blocks,
 * loudness range from short-term values with a -20 LU relative gate between
 * the 10th and 95th percentiles, and true peak from a 4x oversampled
 * absolute maximum. Energy is accumulated in 50 ms segments, which divide
 * every window and hop exactly.
 *
 * Departures, none of which changes a value:
 *
 * The JS feeds the filters and the oversampler in chunks of 1024; here in
 * chunks of kLoudnessChunk, 128. Both are streaming units and the segment
 * sums run sample by sample, so the chunk only sizes the scratch: about
 * 4 KB a channel, where chunks of 1024 would take 28 KB.
 *
 * The block powers and short-term powers are growing lists in the JS. Here
 * they are the caller's: Init takes one real buffer of Samples(blocks,
 * short_terms), room for that many 400 ms gating blocks (ten a second) and
 * 3 s short-term values (one every 750 ms), plus the sort scratch Range
 * needs. When either fills, later values are counted by Dropped() and left
 * out of Integrated and Range; size the buffer for the longest programme.
 * Integrated walks the blocks twice instead of copying the ones that pass
 * the absolute gate, which visits the same values in the same order.
 *
 * Push of a stereo meter with no right channel does nothing, where the JS
 * throws.
 *
 * The double build gives the TypeScript's coefficients, levels and peaks
 * exactly when the TypeScript runs on the module's libm (test/analysis.mjs in
 * bellows-wasm). On V8's own Math, Math.tan, Math.pow and Math.log10 move 597
 * of 235884 level readings by at most 3.4e-16 relative; the true peak calls
 * none of them and matches either way.
 */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/oversample.h"

namespace bellows {

struct BiquadCoeffs {
  real b0, b1, b2, a1, a2;
};

struct KWeighting {
  BiquadCoeffs shelf;
  BiquadCoeffs highpass;
};

/* Samples the meter filters and oversamples at a time. */
inline constexpr int kLoudnessChunk = 128;

namespace loudness_detail {

inline double Log10(double x) { return log10(x); }
#if BELLOWS_FAST_MATH
inline float Log10(float x) { return fm::Log2(x) * 0.30102999566398120f; }
#else
inline float Log10(float x) { return log10f(x); }
#endif

/* Math.round: the nearest integer, halves toward plus infinity. */
inline real JsRound(real x) {
  const real f = fm::Floor(x);
  return (x - f >= 0.5_r) ? f + 1.0_r : f;
}

inline constexpr int kSegmentsMomentary = 8; /* 400 ms of 50 ms segments */
inline constexpr int kSegmentsShort = 60;    /* 3 s */
inline constexpr int kBlockHop = 2;          /* 100 ms gating block hop, 75 percent overlap */
inline constexpr int kLraHop = 15;           /* 750 ms short-term hop, 75 percent overlap */
inline constexpr real kAbsGate = -70.0_r;    /* LUFS */
inline constexpr real kRelGate = -10.0_r;    /* LU below the abs-gated mean, integrated */
inline constexpr real kLraRelGate = -20.0_r; /* LU below the abs-gated mean, LRA */

inline real LufsOf(real power) {
  return power > 0.0_r ? -0.691_r + 10.0_r * Log10(power) : -static_cast<real>(INFINITY);
}

/* Linear interpolation percentile over a sorted array, p in [0, 1]. */
inline real Percentile(const real* sorted, uint32_t n, real p) {
  const real idx = static_cast<real>(n - 1u) * p;
  const real lo = fm::Floor(idx);
  const real hi = fm::Ceil(idx);
  const real a = sorted[static_cast<uint32_t>(lo)];
  return a + (sorted[static_cast<uint32_t>(hi)] - a) * (idx - lo);
}

/* Ascending heapsort. Any correct sort yields the same sequence of values. */
inline void SiftDown(real* v, uint32_t root, uint32_t n) {
  for (;;) {
    uint32_t child = 2u * root + 1u;
    if (child >= n) return;
    if (child + 1u < n && v[child] < v[child + 1u]) ++child;
    if (!(v[root] < v[child])) return;
    const real t = v[root];
    v[root] = v[child];
    v[child] = t;
    root = child;
  }
}
inline void SortAscending(real* v, uint32_t n) {
  if (n < 2u) return;
  for (uint32_t i = n / 2u; i-- > 0u;) SiftDown(v, i, n);
  for (uint32_t end = n - 1u; end > 0u; --end) {
    const real t = v[0];
    v[0] = v[end];
    v[end] = t;
    SiftDown(v, 0u, end);
  }
}

/* Direct form II transposed biquad over a float buffer in place, state in real. */
class Biquad {
 public:
  void Set(const BiquadCoeffs& c) { c_ = c; }
  void Process(float* buf, int from, int to) {
    real z1 = z1_, z2 = z2_;
    for (int i = from; i < to; ++i) {
      const real x = buf[i];
      const real y = c_.b0 * x + z1;
      z1 = c_.b1 * x - c_.a1 * y + z2;
      z2 = c_.b2 * x - c_.a2 * y;
      buf[i] = y;
    }
    z1_ = z1;
    z2_ = z2;
  }
  void Reset() {
    z1_ = 0.0_r;
    z2_ = 0.0_r;
  }

 private:
  BiquadCoeffs c_ = {1.0_r, 0.0_r, 0.0_r, 0.0_r, 0.0_r};
  real z1_ = 0.0_r, z2_ = 0.0_r;
};

}  // namespace loudness_detail

/* Both K-weighting stages for an arbitrary sample rate. */
inline KWeighting KWeightingCoeffs(real sample_rate) {
  KWeighting w;
  {
    const real f0 = 1681.9744509555319_r;
    const real q = 0.7071752369554196_r;
    const real gain_db = 3.999843853973347_r;
    const real k = fm::Tan((kPi * f0) / sample_rate);
    const real vh = fm::Pow(10.0_r, gain_db / 20.0_r);
    const real vb = fm::Pow(vh, 0.4996667741545416_r);
    const real d = 1.0_r + k / q + k * k;
    w.shelf.b0 = (vh + (vb * k) / q + k * k) / d;
    w.shelf.b1 = (2.0_r * (k * k - vh)) / d;
    w.shelf.b2 = (vh - (vb * k) / q + k * k) / d;
    w.shelf.a1 = (2.0_r * (k * k - 1.0_r)) / d;
    w.shelf.a2 = (1.0_r - k / q + k * k) / d;
  }
  {
    const real f0 = 38.13547087602444_r;
    const real q = 0.5003270373238773_r;
    const real k = fm::Tan((kPi * f0) / sample_rate);
    const real d = 1.0_r + k / q + k * k;
    w.highpass.b0 = 1.0_r;
    w.highpass.b1 = -2.0_r;
    w.highpass.b2 = 1.0_r;
    w.highpass.a1 = (2.0_r * (k * k - 1.0_r)) / d;
    w.highpass.a2 = (1.0_r - k / q + k * k) / d;
  }
  return w;
}

/*
 * Streaming loudness meter for one or two channels.
 *
 * Push takes separate per-channel buffers over an index range: a mono meter
 * passes nullptr for the right channel. Momentary and ShortTerm return the
 * loudness of the trailing window in LUFS (positions quantize to the 50 ms
 * segment grid), Integrated applies the two-stage gate over everything since
 * Init or Reset, Range returns the loudness range in LU, TruePeak the largest
 * 4x-oversampled absolute sample value as a linear gain. They return
 * -infinity (0 for Range) until enough audio has arrived.
 */
class LoudnessMeter {
 public:
  /* Reals of storage for room for `blocks` gating blocks and `short_terms` short-term values. */
  static constexpr uint32_t Samples(uint32_t blocks, uint32_t short_terms) { return blocks + 2u * short_terms; }

  /* False for channels other than 1 or 2, short storage, or a rate with no 50 ms segment (under
   * 10 Hz, or not finite), which the JS would meter as silence forever. */
  bool Init(real sample_rate, int channels, real* buf, uint32_t len, uint32_t blocks, uint32_t short_terms) {
    channels_ = 0;
    if (channels != 1 && channels != 2) return false;
    if ((blocks > 0u || short_terms > 0u) && (buf == nullptr || len < Samples(blocks, short_terms))) return false;
    const real seg = loudness_detail::JsRound(0.05_r * sample_rate);
    if (!(seg >= 1.0_r && seg <= 1.0e9_r)) return false;
    channels_ = channels;
    seg_len_ = static_cast<uint32_t>(seg);
    const KWeighting c = KWeightingCoeffs(sample_rate);
    for (int ch = 0; ch < 2; ++ch) {
      shelf_[ch].Set(c.shelf);
      hp_[ch].Set(c.highpass);
    }
    block_powers_ = buf;
    block_cap_ = blocks;
    st_powers_ = buf + blocks;
    st_cap_ = short_terms;
    st_scratch_ = st_powers_ + short_terms;
    Reset();
    return true;
  }

  int Channels() const { return channels_; }

  /* Feed left[from..to) and, for a stereo meter, right[from..to). Inputs are not modified. */
  void Push(const float* left, const float* right, int from, int to) {
    if (channels_ == 0 || (channels_ == 2 && right == nullptr)) return;
    int i = from;
    while (i < to) {
      const int n = to - i < kLoudnessChunk ? to - i : kLoudnessChunk;
      PushChunk(left, right, i, i + n);
      i += n;
    }
  }

  /* Loudness of the trailing 400 ms in LUFS, -infinity until filled. */
  real Momentary() const {
    if (seg_count_ < static_cast<uint32_t>(loudness_detail::kSegmentsMomentary)) return -static_cast<real>(INFINITY);
    return loudness_detail::LufsOf(TrailingPower(loudness_detail::kSegmentsMomentary));
  }

  /* Loudness of the trailing 3 s in LUFS, -infinity until filled. */
  real ShortTerm() const {
    if (seg_count_ < static_cast<uint32_t>(loudness_detail::kSegmentsShort)) return -static_cast<real>(INFINITY);
    return loudness_detail::LufsOf(TrailingPower(loudness_detail::kSegmentsShort));
  }

  /* Gated integrated loudness in LUFS, -infinity when nothing passes the gates. */
  real Integrated() const {
    using namespace loudness_detail;
    real mean = 0.0_r;
    uint32_t count = 0;
    for (uint32_t i = 0; i < block_len_; ++i) {
      if (LufsOf(block_powers_[i]) > kAbsGate) {
        mean += block_powers_[i];
        ++count;
      }
    }
    if (count == 0u) return -static_cast<real>(INFINITY);
    mean /= static_cast<real>(count);
    const real rel_threshold = LufsOf(mean) + kRelGate;
    real gated_mean = 0.0_r;
    uint32_t gated_count = 0;
    for (uint32_t i = 0; i < block_len_; ++i) {
      const real z = block_powers_[i];
      if (LufsOf(z) > kAbsGate && LufsOf(z) > rel_threshold) {
        gated_mean += z;
        ++gated_count;
      }
    }
    if (gated_count == 0u) return -static_cast<real>(INFINITY);
    return LufsOf(gated_mean / static_cast<real>(gated_count));
  }

  /* Loudness range in LU per EBU Tech 3342. 0 until two gated windows exist. Uses the storage's
   * sort scratch, hence not const. */
  real Range() {
    using namespace loudness_detail;
    real* abs = st_scratch_;
    uint32_t n_abs = 0;
    for (uint32_t i = 0; i < st_len_; ++i) {
      const real l = LufsOf(st_powers_[i]);
      if (l > kAbsGate) abs[n_abs++] = l;
    }
    if (n_abs < 2u) return 0.0_r;
    real mean_z = 0.0_r;
    for (uint32_t i = 0; i < n_abs; ++i) mean_z += fm::Pow(10.0_r, (abs[i] + 0.691_r) / 10.0_r);
    mean_z /= static_cast<real>(n_abs);
    const real rel_threshold = LufsOf(mean_z) + kLraRelGate;
    uint32_t n_gated = 0;
    for (uint32_t i = 0; i < n_abs; ++i) {
      if (abs[i] > rel_threshold) abs[n_gated++] = abs[i];
    }
    if (n_gated < 2u) return 0.0_r;
    SortAscending(abs, n_gated);
    return Percentile(abs, n_gated, 0.95_r) - Percentile(abs, n_gated, 0.1_r);
  }

  /* Largest observed true-peak absolute value, linear. */
  real TruePeak() const { return peak_; }

  /* Gating blocks and short-term values that did not fit the storage. */
  uint32_t Dropped() const { return dropped_; }

  void Reset() {
    for (int i = 0; i < loudness_detail::kSegmentsShort; ++i) seg_ring_[i] = 0.0_r;
    seg_count_ = 0;
    block_len_ = 0;
    st_len_ = 0;
    dropped_ = 0;
    seg_accum_ = 0.0_r;
    seg_remaining_ = seg_len_;
    peak_ = 0.0_r;
    for (int ch = 0; ch < 2; ++ch) {
      shelf_[ch].Reset();
      hp_[ch].Reset();
      ovs_[ch].Reset();
    }
  }

 private:
  void PushChunk(const float* left, const float* right, int from, int to) {
    const int n = to - from;
    const bool stereo = channels_ == 2;
    for (int ch = 0; ch < (stereo ? 2 : 1); ++ch) {
      const float* in = ch == 0 ? left : right;
      /* true peak on the raw signal, before weighting */
      const float* up = ovs_[ch].Up(in, from, to);
      for (int k = 0; k < n * 4; ++k) {
        const real a = fm::Abs(static_cast<real>(up[k]));
        if (a > peak_) peak_ = a;
      }
      for (int k = from; k < to; ++k) {
        const real a = fm::Abs(static_cast<real>(in[k]));
        if (a > peak_) peak_ = a;
      }
      float* s = scratch_[ch];
      for (int k = 0; k < n; ++k) s[k] = in[from + k];
      shelf_[ch].Process(s, 0, n);
      hp_[ch].Process(s, 0, n);
    }

    const float* s_l = scratch_[0];
    const float* s_r = scratch_[1];
    for (int k = 0; k < n; ++k) {
      real e = static_cast<real>(s_l[k]) * s_l[k];
      if (stereo) e += static_cast<real>(s_r[k]) * s_r[k];
      seg_accum_ += e;
      if (--seg_remaining_ == 0u) FinishSegment();
    }
  }

  void FinishSegment() {
    using namespace loudness_detail;
    seg_ring_[seg_count_ % kSegmentsShort] = seg_accum_;
    ++seg_count_;
    seg_accum_ = 0.0_r;
    seg_remaining_ = seg_len_;
    const uint32_t count = seg_count_;
    if (count >= static_cast<uint32_t>(kSegmentsMomentary) && count % kBlockHop == 0u) {
      if (block_len_ < block_cap_) {
        block_powers_[block_len_++] = TrailingPower(kSegmentsMomentary);
      } else {
        ++dropped_;
      }
    }
    if (count >= static_cast<uint32_t>(kSegmentsShort) && count % kLraHop == 0u) {
      if (st_len_ < st_cap_) {
        st_powers_[st_len_++] = TrailingPower(kSegmentsShort);
      } else {
        ++dropped_;
      }
    }
  }

  /* Mean square per channel sum over the trailing `segments` segments. */
  real TrailingPower(int segments) const {
    real total = 0.0_r;
    for (uint32_t i = seg_count_ - static_cast<uint32_t>(segments); i < seg_count_; ++i) {
      total += seg_ring_[i % loudness_detail::kSegmentsShort];
    }
    return total / (static_cast<real>(segments) * static_cast<real>(seg_len_));
  }

  int channels_ = 0;
  uint32_t seg_len_ = 0;
  loudness_detail::Biquad shelf_[2];
  loudness_detail::Biquad hp_[2];
  Oversampler<4, kLoudnessChunk> ovs_[2];
  float scratch_[2][kLoudnessChunk] = {};

  /* The trailing 60 per-segment sums of squares over all channels: only the last 60 are read. */
  real seg_ring_[loudness_detail::kSegmentsShort] = {};
  uint32_t seg_count_ = 0;
  real* block_powers_ = nullptr;
  real* st_powers_ = nullptr;
  real* st_scratch_ = nullptr;
  uint32_t block_cap_ = 0, block_len_ = 0, st_cap_ = 0, st_len_ = 0, dropped_ = 0;
  real seg_accum_ = 0.0_r;
  uint32_t seg_remaining_ = 0;
  real peak_ = 0.0_r;
};

}  // namespace bellows
