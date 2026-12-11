/* Transcription of src/analysis/descriptors.ts.
 *
 * Spectral and time-domain descriptors. Every spectral function takes a
 * magnitude spectrum of size/2 + 1 bins (the RealFft layout) and its bin
 * count; the transform size is (bins - 1) * 2 and bin k sits at
 * k * sample_rate / size Hz.
 *
 * Mfcc uses the HTK mel scale, mel(f) = 2595 log10(1 + f / 700), a
 * triangular filterbank from 0 Hz to Nyquist over the power spectrum, log
 * energies, and a DCT-II. The first coefficient is the plain sum of log
 * energies, so it tracks overall level.
 *
 * Where the JS returns a new Float32Array, MfccFromSpectrum and Mfcc write
 * the caller's and take their scratch from the caller too (MfccSpectrumScratch
 * and MfccScratch say how much). The filter edges are recomputed per filter
 * rather than kept in a table: the same function of the same index, so the
 * same values. Mfcc reads its Hann window as it goes rather than storing it,
 * the value Hann() in dsp/fft.h would have written.
 *
 * The double build gives the TypeScript's values exactly, the flatness's
 * Math.log and Math.exp and the MFCC's Math.log10, Math.pow, Math.log and
 * Math.cos included, when the TypeScript runs on the module's libm
 * (test/analysis.mjs in bellows-wasm). On V8's own Math one flatness value in
 * 123 parted by 2.7e-16; the MFCC matched.
 */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/fft.h"

namespace bellows {
namespace descriptors_detail {

inline double Log10(double x) { return log10(x); }
#if BELLOWS_FAST_MATH
inline float Log10(float x) { return fm::Log2(x) * 0.30102999566398120f; }
#else
inline float Log10(float x) { return log10f(x); }
#endif

/* The transform size a spectrum of `bins` bins came from, as the JS computes it: (bins - 1) * 2,
 * which is negative for an empty spectrum. */
inline real FftSizeOf(uint32_t bins) { return (static_cast<real>(bins) - 1.0_r) * 2.0_r; }

inline real MelOf(real hz) { return 2595.0_r * Log10(1.0_r + hz / 700.0_r); }
inline real HzOf(real mel) { return 700.0_r * (fm::Pow(10.0_r, mel / 2595.0_r) - 1.0_r); }

/*
 * The bin range [*lo, *hi] the JS loop `for (k = max(min_k, ceil(lo_hz / bin_hz)); k <= min(bins - 1,
 * floor(hi_hz / bin_hz)); k++)` visits, or false when it visits none. Worked in real first, so an
 * infinite or NaN bound (a zero rate, an empty spectrum) skips the loop as it does in the JS
 * instead of reaching an integer conversion.
 */
inline bool BinRange(real lo_hz, real hi_hz, real bin_hz, real min_k, uint32_t bins, uint32_t* lo,
                     uint32_t* hi) {
  const real l = fm::Ceil(lo_hz / bin_hz);
  const real h = fm::Floor(hi_hz / bin_hz);
  const real top = static_cast<real>(bins) - 1.0_r;
  const real kl = (l != l) ? l : (l > min_k ? l : min_k);
  const real kh = (h != h) ? h : (h < top ? h : top);
  if (!(kl <= kh)) return false;
  *lo = static_cast<uint32_t>(kl);
  *hi = static_cast<uint32_t>(kh);
  return true;
}

}  // namespace descriptors_detail

/* Amplitude-weighted mean frequency in Hz. 0 for an empty spectrum. */
inline real SpectralCentroid(const float* mag, uint32_t bins, real sample_rate) {
  const real bin_hz = sample_rate / descriptors_detail::FftSizeOf(bins);
  real sum = 0.0_r;
  real weighted = 0.0_r;
  for (uint32_t k = 0; k < bins; ++k) {
    sum += mag[k];
    weighted += static_cast<real>(k) * bin_hz * mag[k];
  }
  return sum > 0.0_r ? weighted / sum : 0.0_r;
}

/* Standard deviation of the spectrum around its centroid, in Hz. */
inline real SpectralSpread(const float* mag, uint32_t bins, real sample_rate) {
  const real bin_hz = sample_rate / descriptors_detail::FftSizeOf(bins);
  const real centroid = SpectralCentroid(mag, bins, sample_rate);
  real sum = 0.0_r;
  real variance = 0.0_r;
  for (uint32_t k = 0; k < bins; ++k) {
    const real d = static_cast<real>(k) * bin_hz - centroid;
    sum += mag[k];
    variance += d * d * mag[k];
  }
  return sum > 0.0_r ? fm::Sqrt(variance / sum) : 0.0_r;
}

/*
 * Geometric mean over arithmetic mean of the magnitudes, in [0, 1]. Near 1
 * for noise, near 0 for a tone. The DC bin is skipped.
 */
inline real SpectralFlatness(const float* mag, uint32_t bins) {
  const real eps = 1e-12_r;
  if (bins < 2u) return 0.0_r;
  const uint32_t n = bins - 1u;
  real log_sum = 0.0_r;
  real sum = 0.0_r;
  for (uint32_t k = 1; k < bins; ++k) {
    log_sum += fm::Log(static_cast<real>(mag[k]) + eps);
    sum += mag[k];
  }
  const real arith = sum / static_cast<real>(n);
  if (arith <= eps) return 0.0_r;
  return fm::Exp(log_sum / static_cast<real>(n)) / (arith + eps);
}

/* Frequency below which `fraction` of the total magnitude lies. Cumulates plain magnitudes, not power. */
inline real SpectralRolloff(const float* mag, uint32_t bins, real sample_rate, real fraction = 0.85_r) {
  const real bin_hz = sample_rate / descriptors_detail::FftSizeOf(bins);
  real total = 0.0_r;
  for (uint32_t k = 0; k < bins; ++k) total += mag[k];
  if (total <= 0.0_r) return 0.0_r;
  const real target = fraction * total;
  real cum = 0.0_r;
  for (uint32_t k = 0; k < bins; ++k) {
    cum += mag[k];
    if (cum >= target) return static_cast<real>(k) * bin_hz;
  }
  return (static_cast<real>(bins) - 1.0_r) * bin_hz;
}

/* Root mean square of a buffer. */
inline real Rms(const float* buffer, uint32_t n) {
  if (n == 0u) return 0.0_r;
  real sum = 0.0_r;
  for (uint32_t i = 0; i < n; ++i) sum += static_cast<real>(buffer[i]) * buffer[i];
  return fm::Sqrt(sum / static_cast<real>(n));
}

/* Zero crossing rate as crossings per sample, in [0, 1]. A sine at f gives about 2f / sample_rate. */
inline real Zcr(const float* buffer, uint32_t n) {
  if (n < 2u) return 0.0_r;
  uint32_t crossings = 0;
  for (uint32_t i = 1; i < n; ++i) {
    if ((buffer[i - 1u] >= 0.0f) != (buffer[i] >= 0.0f)) ++crossings;
  }
  return static_cast<real>(crossings) / static_cast<real>(n - 1u);
}

struct MfccOptions {
  /* Number of cepstral coefficients to return. */
  uint32_t coefficients = 13;
  /* Number of mel filters. */
  uint32_t filters = 26;
};

/* Reals of scratch MfccFromSpectrum needs: one log energy per filter. */
inline constexpr uint32_t MfccSpectrumScratch(const MfccOptions& opts) { return opts.filters; }

/*
 * MFCC from a magnitude spectrum: mel filterbank over the power spectrum,
 * log, DCT-II. Writes opts.coefficients values to out; index 0 is the
 * unnormalized sum of log filter energies. Returns the count written, 0 when
 * out or the scratch is short.
 */
inline uint32_t MfccFromSpectrum(const float* mag, uint32_t bins, real sample_rate, float* out, uint32_t out_cap,
                                 real* scratch, uint32_t scratch_len, const MfccOptions& opts = MfccOptions()) {
  using namespace descriptors_detail;
  const uint32_t n_coeff = opts.coefficients;
  const uint32_t n_filters = opts.filters;
  if (out_cap < n_coeff || (n_filters > 0u && (scratch == nullptr || scratch_len < n_filters))) return 0;
  const real bin_hz = sample_rate / FftSizeOf(bins);

  /* Filter edge m: equally spaced in mel from 0 to Nyquist. */
  const real mel_max = MelOf(sample_rate / 2.0_r);
  const real edge_den = static_cast<real>(n_filters + 1u);
  real* log_e = scratch;
  const real eps = 1e-10_r;
  for (uint32_t m = 0; m < n_filters; ++m) {
    const real lo = HzOf((mel_max * static_cast<real>(m)) / edge_den);
    const real center = HzOf((mel_max * static_cast<real>(m + 1u)) / edge_den);
    const real hi = HzOf((mel_max * static_cast<real>(m + 2u)) / edge_den);
    real e = 0.0_r;
    uint32_t k_lo, k_hi;
    if (BinRange(lo, hi, bin_hz, 0.0_r, bins, &k_lo, &k_hi)) {
      for (uint32_t k = k_lo; k <= k_hi; ++k) {
        const real f = static_cast<real>(k) * bin_hz;
        real w;
        if (f < center) {
          w = center > lo ? (f - lo) / (center - lo) : 0.0_r;
        } else {
          w = hi > center ? (hi - f) / (hi - center) : 0.0_r;
        }
        if (w > 0.0_r) e += w * mag[k] * mag[k];
      }
    }
    log_e[m] = fm::Log(e + eps);
  }

  for (uint32_t n = 0; n < n_coeff; ++n) {
    real acc = 0.0_r;
    for (uint32_t m = 0; m < n_filters; ++m) {
      acc += log_e[m] *
             fm::Cos((kPi * static_cast<real>(n) * (static_cast<real>(m) + 0.5_r)) / static_cast<real>(n_filters));
    }
    out[n] = acc;
  }
  return n_coeff;
}

/* The transform size Mfcc pads an n-sample buffer to: the next power of two, at least 2. */
inline constexpr uint32_t MfccFftSize(uint32_t n) {
  uint32_t size = 2;
  while (size < n) size <<= 1;
  return size;
}

/* Floats of scratch Mfcc needs: the transform, the padded input, the bins, then the log energies
 * (real, so the storage must be 8-byte aligned in a double build). */
inline constexpr uint32_t MfccScratch(uint32_t n, const MfccOptions& opts = MfccOptions()) {
  return RealFft::Samples(MfccFftSize(n)) + MfccFftSize(n) + 2u * (MfccFftSize(n) / 2u + 1u) +
         kTwiddleFloats * opts.filters;
}

/*
 * MFCC from a time-domain buffer. The buffer is Hann windowed (a window of
 * its own length), zero padded to the next power of two, and transformed
 * with RealFft. Returns the count written, 0 when out or the scratch is short.
 */
inline uint32_t Mfcc(const float* buffer, uint32_t n, real sample_rate, float* out, uint32_t out_cap, float* scratch,
                     uint32_t scratch_len, const MfccOptions& opts = MfccOptions()) {
  const uint32_t size = MfccFftSize(n);
  if (scratch == nullptr || scratch_len < MfccScratch(n, opts) || !TwiddleAligned(scratch)) return 0;
  const uint32_t bins = (size >> 1) + 1u;
  RealFft fft;
  if (!fft.Init(size, scratch, RealFft::Samples(size))) return 0;
  float* input = scratch + RealFft::Samples(size);
  float* re = input + size;
  float* im = re + bins;
  real* log_e = reinterpret_cast<real*>(im + bins);
  for (uint32_t i = 0; i < n; ++i) {
    const float w = 0.5_r - 0.5_r * fft_detail::CosTurn(i, n);
    input[i] = static_cast<real>(buffer[i]) * w;
  }
  for (uint32_t i = n; i < size; ++i) input[i] = 0.0f;
  fft.Forward(input, re, im);
  /* the magnitudes overwrite re: bin k reads only re[k] and im[k] */
  for (uint32_t k = 0; k < bins; ++k) re[k] = fm::Sqrt(static_cast<real>(re[k]) * re[k] + static_cast<real>(im[k]) * im[k]);
  return MfccFromSpectrum(re, bins, sample_rate, out, out_cap, log_e, opts.filters, opts);
}

}  // namespace bellows
