/* Transcription of timeStretch and pitchShiftOffline from
 * src/fx/spectral.ts: the offline phase vocoder.
 *
 * TimeStretch changes a buffer's duration and keeps its pitch, by a ratio
 * of output length to input length clamped to [0.25, 4]. It is a phase
 * vocoder with identity phase locking (Laroche-Dolson), the pitch
 * shifter's algorithm run offline: each analysis frame's spectral peaks are
 * found, each peak's phase is advanced by its measured frequency over the
 * synthesis hop, and every bin in the peak's region is rotated by the one
 * phasor that puts the peak there. Frames are read at a fractional
 * analysis hop of hop / ratio and written at the synthesis hop, then
 * normalised by the summed squared window. PitchShiftOffline stretches by
 * 2^(semitones / 12), clamped to two octaves either way, and reads the
 * result back at the ratio with the JS's Catmull-Rom interpolator, so the
 * output is within one sample of the input's length.
 *
 * The JS returns a new array. These write into the caller's: the output
 * length is TimeStretchLength (PitchShiftOfflineLength), and the working
 * storage TimeStretchScratch (PitchShiftOfflineScratch) floats, 8-byte
 * aligned in the double build for the transform's tables. The overlap-add
 * sums are the length of the output plus a window, kept in `real` as the JS
 * keeps them in a Float64Array, so the scratch is two to three times the
 * output. That is a buffer this library cannot size at compile time, so
 * there is no owning form.
 *
 * Where the JS throws these return false and write nothing: a window size
 * that is not a power of two of at least 2, a hop outside [1, size], and a
 * window and hop whose overlap-add sum touches zero somewhere (the Hann
 * window at hop = size). The JS checks the last only after it has seen
 * that the output is empty, so an empty input or output returns true with
 * nothing written before that test is made, as there. The JS hop option
 * left out is hop 0 here, which means size / 4; the JS's explicit hop 0,
 * which throws, cannot be asked for.
 *
 * The double build computes what the JS computes, and with the same libm,
 * the same samples. The analysis positions and the phase advance are
 * SpectralPhase in the float build too, double unless the build says
 * otherwise, for the reason fx/spectral.h gives the pitch shifter: the
 * advance reaches thousands of radians, where float steps are 5e-4 apart.
 * The transform is still float there, and the phase each frame carries to
 * the next keeps whatever it differs by. Measured in
 * bellows-wasm/test/offline-dsp.mjs: float's samples stay within 1e-5 to
 * 1e-2 of the JS's on steady input and within 1e-6 at ratio 1, but on
 * played notes with silence between them they drift up to a whole cycle
 * apart, while the block RMS stays within 4e-3 (TimeStretch) and 1.4e-2
 * (PitchShiftOffline) of the input's peak. It sounds the same and does not
 * sample-match.
 */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/fft.h"
#include "bellows/dsp/stft.h"
#include "bellows/fx/spectral.h"

namespace bellows {

struct TimeStretchOptions {
  /* Analysis window length, a power of two. */
  uint32_t fft_size = 2048;
  /* Synthesis hop in samples; 0 is fft_size / 4, the JS default. */
  uint32_t hop = 0;
};

namespace stretch_detail {

/* Math.round, exactly: the nearest integer, halves toward +infinity.
 * floor(x + 0.5) is not it, since the addition can round up first. */
inline double JsRound(double x) {
  const double f = floor(x);
  return x - f >= 0.5 ? f + 1.0 : f;
}
inline float JsRound(float x) {
  const float f = fm::Floor(x);
  return x - f >= 0.5f ? f + 1.0f : f;
}

/* Wrap to (-pi, pi], as the JS princarg: x - 2 pi Math.round(x / 2 pi). */
inline SpectralPhase Princarg(SpectralPhase x) {
  const SpectralPhase tp = spectral_detail::kTwoPiPhase;
  return x - tp * JsRound(x / tp);
}

inline uint32_t Hop(const TimeStretchOptions& o) { return o.hop == 0u ? o.fft_size >> 2 : o.hop; }

inline constexpr uint32_t kRealFloats = static_cast<uint32_t>(sizeof(real) / sizeof(float));

/* The JS's two arrays of output length plus a window and a hop. */
inline uint32_t SumLength(uint32_t out_len, uint32_t n, uint32_t hop) { return out_len + n + hop; }

/* Catmull-Rom at pos, indices clamped at both edges: the JS cubicAt. */
inline real CubicAt(const float* buf, uint32_t len, real pos) {
  const int64_t last = static_cast<int64_t>(len) - 1;
  const real fi = fm::Floor(pos);
  const real t = pos - fi;
  const int64_t i = static_cast<int64_t>(fi);
  auto at = [buf, last](int64_t k) -> real { return buf[k < 0 ? 0 : (k > last ? last : k)]; };
  const real xm1 = at(i - 1);
  const real x0 = at(i);
  const real x1 = at(i + 1);
  const real x2 = at(i + 2);
  return 0.5_r * (2.0_r * x0 + (x1 - xm1) * t + (2.0_r * xm1 - 5.0_r * x0 + 4.0_r * x1 - x2) * t * t +
                  (3.0_r * x0 - xm1 - 3.0_r * x1 + x2) * t * t * t);
}

}  // namespace stretch_detail

/* clamp(ratio, 0.25, 4): the ratio TimeStretch applies. */
inline real TimeStretchRatio(real ratio) { return Clamp(ratio, 0.25_r, 4.0_r); }

/* Output samples TimeStretch writes: Math.round(in_len * ratio), the ratio
 * clamped. Worked in double in both builds, as a length, so a float caller
 * sizes the same buffer as the JS for the same ratio. */
inline uint32_t TimeStretchLength(uint32_t in_len, real ratio) {
  const double l = stretch_detail::JsRound(static_cast<double>(in_len) * static_cast<double>(TimeStretchRatio(ratio)));
  /* past 2^29 samples the scratch sums below would not fit a uint32_t; TimeStretch refuses it */
  return l < 536870912.0 ? static_cast<uint32_t>(l) : 0xffffffffu;
}

/* Floats of scratch TimeStretch needs: the transform, the two overlap-add
 * sums as `real`, the window, the frame, and nine arrays of bins. */
inline uint32_t TimeStretchScratch(uint32_t in_len, real ratio, const TimeStretchOptions& opts = TimeStretchOptions()) {
  using namespace stretch_detail;
  const uint32_t n = opts.fft_size;
  const uint32_t out_len = TimeStretchLength(in_len, ratio);
  if (out_len == 0xffffffffu || n > fft_detail::kMaxPoints) return 0xffffffffu;
  const uint64_t sum = static_cast<uint64_t>(out_len) + n + Hop(opts);
  const uint64_t total = static_cast<uint64_t>(RealFft::Samples(n)) + 2u * kRealFloats * sum + 2u * static_cast<uint64_t>(n) +
                         9u * static_cast<uint64_t>(n / 2u + 1u);
  return total < 0xffffffffu ? static_cast<uint32_t>(total) : 0xffffffffu;
}

/*
 * Stretch in[0 .. in_len) to out[0 .. TimeStretchLength(in_len, ratio)).
 * out_cap is the room in out. sample_rate is taken for symmetry with the JS
 * and not used: the algorithm is in samples.
 */
inline bool TimeStretch(const float* in, uint32_t in_len, real sample_rate, real ratio, float* out,
                        uint32_t out_cap, float* scratch, uint32_t scratch_len,
                        const TimeStretchOptions& opts = TimeStretchOptions()) {
  using namespace stretch_detail;
  using P = SpectralPhase;
  (void)sample_rate;
  const uint32_t n = opts.fft_size;
  const uint32_t hs = Hop(opts);
  if (n < 2u || !fft_detail::IsPow2(n)) return false;
  if (hs < 1u || hs > n) return false;
  const uint32_t out_len = TimeStretchLength(in_len, ratio);
  if (in_len == 0u || out_len == 0u) return true;
  if (out_len == 0xffffffffu) return false;
  if (in == nullptr || out == nullptr || out_cap < out_len) return false;
  if (scratch == nullptr || scratch_len < TimeStretchScratch(in_len, ratio, opts)) return false;

  const uint32_t nb = n / 2u + 1u;
  const uint32_t sum_len = SumLength(out_len, n, hs);
  RealFft fft;
  if (!fft.Init(n, scratch, RealFft::Samples(n))) return false;
  real* acc = reinterpret_cast<real*>(scratch + RealFft::Samples(n));
  real* norm = acc + sum_len;
  float* win = reinterpret_cast<float*>(norm + sum_len);
  float* seg = win + n;
  float* re = seg + n;
  float* im = re + nb;
  float* out_re = im + nb;
  float* out_im = out_re + nb;
  float* mag = out_im + nb;
  float* pha = mag + nb;
  float* prev_pha = pha + nb;
  float* syn_pha = prev_pha + nb;
  float* new_syn_pha = syn_pha + nb;

  /* The reconstruction test Istft applies, on the steady-state sum: a hop
   * where the Hann tails meet at zero would leave periodic dropouts. */
  Hann(win, n);
  ColaNorm(win, win, n, hs, seg);
  for (uint32_t j = 0; j < hs; ++j) {
    if (!(seg[j] > stft_detail::kColaGuard)) return false;
  }
  for (uint32_t p = 0; p < sum_len; ++p) acc[p] = norm[p] = 0.0_r;
  for (uint32_t k = 0; k < 7u * nb; ++k) out_re[k] = 0.0_r; /* out_re through new_syn_pha */

  const int inb = static_cast<int>(nb);
  const P r = static_cast<P>(TimeStretchRatio(ratio));
  const P ha = static_cast<P>(hs) / r; /* fractional analysis hop */
  const P hop = static_cast<P>(hs);
  P prev_ana = 0;
  for (uint32_t i = 0;; ++i) {
    const P ana = JsRound(static_cast<P>(i) * ha);
    const uint64_t syn = static_cast<uint64_t>(i) * hs;
    if (i > 0u && (ana >= static_cast<P>(in_len) || syn >= out_len)) break;

    const uint64_t a0 = static_cast<uint64_t>(ana);
    for (uint32_t j = 0; j < n; ++j) {
      const uint64_t s = a0 + j;
      seg[j] = static_cast<real>(s < in_len ? in[s] : 0.0f) * win[j];
    }
    fft.Forward(seg, re, im);
    for (uint32_t k = 0; k < nb; ++k) {
      mag[k] = fm::Sqrt(static_cast<real>(re[k]) * re[k] + static_cast<real>(im[k]) * im[k]);
      pha[k] = fm::Atan2(static_cast<real>(im[k]), static_cast<real>(re[k]));
    }

    if (i == 0u) {
      for (uint32_t k = 0; k < nb; ++k) {
        out_re[k] = re[k];
        out_im[k] = im[k];
        syn_pha[k] = pha[k];
      }
    } else {
      const P d = ana - prev_ana;
      const P dt = d > static_cast<P>(1) ? d : static_cast<P>(1);
      int p = spectral_detail::NextPeak(mag, inb, 2);
      if (p < 0) {
        for (uint32_t k = 0; k < nb; ++k) {
          out_re[k] = re[k];
          out_im[k] = im[k];
          new_syn_pha[k] = pha[k];
        }
      } else {
        /* Peaks in order, each with its neighbours: the region of a peak
         * runs from the midpoint with the one below to the midpoint with
         * the one above, the JS's (prev + p + 1) >> 1 and (p + next) >> 1,
         * so a bin between two even-sum peaks is written twice and the
         * upper region's write is the one that stays, as there. */
        int before = -1;
        while (p >= 0) {
          const int after = spectral_detail::NextPeak(mag, inb, p + 1);
          const int lo = before < 0 ? 0 : (before + p + 1) >> 1;
          const int hi = after < 0 ? inb - 1 : (p + after) >> 1;
          const P omega = (spectral_detail::kTwoPiPhase * static_cast<P>(p)) / static_cast<P>(n);
          const P delta = Princarg(static_cast<P>(pha[p]) - static_cast<P>(prev_pha[p]) - omega * dt);
          const P true_omega = omega + delta / dt;
          /* the peak's synthesis phase advanced by its instantaneous
           * frequency over the synthesis hop, and the region turned with it */
          const P rot = Princarg(static_cast<P>(syn_pha[p]) + true_omega * hop - static_cast<P>(pha[p]));
          const real cr = fm::Cos(static_cast<real>(rot));
          const real ci = fm::Sin(static_cast<real>(rot));
          for (int k = lo; k <= hi; ++k) {
            out_re[k] = static_cast<real>(re[k]) * cr - static_cast<real>(im[k]) * ci;
            out_im[k] = static_cast<real>(re[k]) * ci + static_cast<real>(im[k]) * cr;
            new_syn_pha[k] = static_cast<P>(pha[k]) + rot;
          }
          before = p;
          p = after;
        }
      }
      for (uint32_t k = 0; k < nb; ++k) syn_pha[k] = new_syn_pha[k];
    }
    for (uint32_t k = 0; k < nb; ++k) prev_pha[k] = pha[k];
    prev_ana = ana;

    out_im[0] = 0.0_r;
    out_im[nb - 1u] = 0.0_r;
    fft.Inverse(out_re, out_im, seg);
    real* a = acc + syn;
    real* w2 = norm + syn;
    for (uint32_t j = 0; j < n; ++j) {
      a[j] += static_cast<real>(seg[j]) * win[j];
      w2[j] += static_cast<real>(win[j]) * win[j];
    }
  }

  for (uint32_t p = 0; p < out_len; ++p) out[p] = norm[p] > 1e-3_r ? acc[p] / norm[p] : 0.0_r;
  return true;
}

/* 2^(clamp(semitones, -24, 24) / 12): the stretch PitchShiftOffline makes. */
inline real PitchShiftOfflineRatio(real semitones) {
  return fm::PowTwo(Clamp(semitones, -24.0_r, 24.0_r) / 12.0_r);
}

/* Output samples PitchShiftOffline writes: Math.round(stretched / ratio). */
inline uint32_t PitchShiftOfflineLength(uint32_t in_len, real semitones) {
  if (in_len == 0u) return 0u;
  const real ratio = PitchShiftOfflineRatio(semitones);
  const uint32_t s = TimeStretchLength(in_len, ratio);
  return static_cast<uint32_t>(stretch_detail::JsRound(static_cast<double>(s) / static_cast<double>(ratio)));
}

/* Floats of scratch: the stretch's, then the stretched buffer. */
inline uint32_t PitchShiftOfflineScratch(uint32_t in_len, real semitones) {
  const real ratio = PitchShiftOfflineRatio(semitones);
  const uint64_t total = static_cast<uint64_t>(TimeStretchScratch(in_len, ratio)) + TimeStretchLength(in_len, ratio);
  return total < 0xffffffffu ? static_cast<uint32_t>(total) : 0xffffffffu;
}

/*
 * Shift in[0 .. in_len) by semitones into out[0 .. PitchShiftOfflineLength):
 * a TimeStretch by the ratio at the JS defaults (2048 points, hop 512),
 * then a Catmull-Rom read of the result at the ratio.
 */
inline bool PitchShiftOffline(const float* in, uint32_t in_len, real sample_rate, real semitones, float* out,
                              uint32_t out_cap, float* scratch, uint32_t scratch_len) {
  const real ratio = PitchShiftOfflineRatio(semitones);
  if (in_len == 0u) return true;
  const uint32_t s_len = TimeStretchLength(in_len, ratio);
  const uint32_t ts = TimeStretchScratch(in_len, ratio);
  const uint32_t out_len = PitchShiftOfflineLength(in_len, semitones);
  if (s_len == 0xffffffffu) return false;
  if (out == nullptr || out_cap < out_len || scratch == nullptr || scratch_len < PitchShiftOfflineScratch(in_len, semitones)) return false;
  float* stretched = scratch + ts;
  if (!TimeStretch(in, in_len, sample_rate, ratio, stretched, s_len, scratch, ts)) return false;
  for (uint32_t i = 0; i < out_len; ++i) {
    out[i] = stretch_detail::CubicAt(stretched, s_len, static_cast<real>(i) * ratio);
  }
  return true;
}

}  // namespace bellows
