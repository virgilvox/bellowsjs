/* Transcription of src/analysis/formants.ts.
 *
 * Formant estimation by linear prediction: the vowel resonances of a voiced
 * sound, for measuring a voice against published vowel data. Around sample
 * `center` (an index, not seconds): decimate by `decim` with a windowed-sinc
 * low-pass, pre-emphasis, a Hamming window of `win_sec`, autocorrelation and
 * Levinson-Durbin of `order`, then the roots of the predictor polynomial by
 * Durand-Kerner. Frequencies and bandwidths in Hz, ascending; poles wider
 * than 700 Hz are dropped. The defaults suit an adult voice at 44.1 or
 * 48 kHz: 14 poles over 0 to about 5.5 kHz.
 *
 * The JS allocates per call; here the caller passes real scratch of
 * FormantScratch(sr, win_sec, decim, order, len) and an array for the
 * result.
 * Departures, none of which changes a value: the low-pass taps are divided
 * by their sum once and kept, where the JS divides inside the loop (the same
 * quotient); the pre-emphasis and window run in place over the decimated
 * signal, last sample first, so each reads the sample before it unchanged;
 * and the candidates collect in that same scratch before an insertion sort,
 * stable as the JS's sort is.
 *
 * Math.hypot is V8's algorithm in the double build (scale by the larger
 * magnitude, Kahan-summed squares, sqrt, rescale: test/analysis.mjs checks
 * it against Math.hypot), since libm's hypot rounds differently. With that,
 * the double build gives the TypeScript's formants exactly when the
 * TypeScript runs on the module's libm. On V8's own Math, the last bits of
 * Math.sin, Math.cos, Math.atan2 and Math.log, carried through Durand-Kerner,
 * move the results by up to 6.8e-11 relative over windows of tens of
 * milliseconds, and 6.4e-10 over a window of a whole 0.3 s signal (both
 * measured by test/analysis.mjs in bellows-wasm). The float build stops at the
 * same 1e-12 step, which float never reaches, so it always runs the 500
 * iterations, and divides its steps by Smith's method (Quotient below).
 */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"

namespace bellows {

/* One resonance: centre frequency and bandwidth, Hz. Not `Formant`, which is the formant
 * engine's class (engines/formant.h), so a sketch can include both and Bellows.h. */
struct FormantEstimate {
  real f;
  real bw;
};

namespace formants_detail {

/* Math.round: the nearest integer, halves toward plus infinity. */
inline real JsRound(real x) {
  const real f = fm::Floor(x);
  return (x - f >= 0.5_r) ? f + 1.0_r : f;
}

/* Math.hypot(a, b) as V8 computes it. */
inline double Hypot(double a, double b) {
  a = fabs(a);
  b = fabs(b);
  const bool nan = a != a || b != b;
  double max = 0.0;
  if (a == a && a > max) max = a;
  if (b == b && b > max) max = b;
  if (max == static_cast<double>(INFINITY)) return max;
  if (nan) return static_cast<double>(NAN);
  if (max == 0.0) return 0.0;
  double sum = 0.0;
  double compensation = 0.0;
  const double v[2] = {a, b};
  for (int i = 0; i < 2; ++i) {
    const double n = v[i] / max;
    const double summand = n * n - compensation;
    const double preliminary = sum + summand;
    compensation = (preliminary - sum) - summand;
    sum = preliminary;
  }
  return sqrt(sum) * max;
}
inline float Hypot(float a, float b) { return fm::Sqrt(a * a + b * b); }

/* Math.max(a, b) for a, b >= 0: a NaN in either wins, as in the JS. */
inline real JsMax(real a, real b) {
  if (a != a || b != b) return static_cast<real>(NAN);
  return a > b ? a : b;
}

/*
 * q = p / d for the Durand-Kerner step. The double build divides as the JS does, by
 * dr^2 + di^2 with `|| 1e-300` standing in for a zero or NaN. The float build cannot square: an
 * early step can throw a root out to |z| near 10, where an order-18 polynomial is 1e20 and its
 * square overflows float, and inf / inf turns every root to NaN (measured on the formant engine's
 * vowels at order 18). It divides by Smith's method instead, which never forms the square, and
 * leaves a root where it is when d is exactly zero, as the JS's 0 / 1e-300 does.
 */
inline void Quotient(real pr, real pi, real dr, real di, real* qr, real* qi) {
  if constexpr (kRealIsDouble) {
    real den = dr * dr + di * di;
    if (den == 0.0_r || den != den) den = 1e-300_r;
    *qr = (pr * dr + pi * di) / den;
    *qi = (pi * dr - pr * di) / den;
  } else {
    if (dr == 0.0_r && di == 0.0_r) {
      *qr = 0.0_r;
      *qi = 0.0_r;
    } else if (fm::Abs(dr) >= fm::Abs(di)) {
      const real t = di / dr;
      const real den = dr + di * t;
      *qr = (pr + pi * t) / den;
      *qi = (pi - pr * t) / den;
    } else {
      const real t = dr / di;
      const real den = di + dr * t;
      *qr = (pr * t + pi) / den;
      *qi = (pi * t - pr) / den;
    }
  }
}

/* Half the analysis window in samples, Math.round(winSec * sr / 2): NaN for a NaN window, and an
 * infinity or a huge value kept as the JS keeps it. */
inline real HalfWindow(real sr, real win_sec) { return JsRound((win_sec * sr) / 2.0_r); }

/* Samples past which a centre or a half window is held, 2^61: far past anything a uint32 length
 * indexes, and small enough that the sum of two cannot overflow an int64. */
inline constexpr int64_t kWindowLimit = int64_t{1} << 61;

/* A half window that is not NaN, as an int64 held to [-kWindowLimit, kWindowLimit]. */
inline int64_t HoldHalf(real half) {
  const real lim = static_cast<real>(kWindowLimit);
  if (half >= lim) return kWindowLimit;
  if (half <= -lim) return -kWindowLimit;
  return static_cast<int64_t>(half);
}

/*
 * The window [a0, b0) as the JS bounds it: Math.max(0, center - half) and
 * Math.min(len, center + half). Returns false, where the JS's span is NaN
 * and its result empty, for a NaN half. The bounds are exact whenever the
 * centre is within 2^60 samples of the signal; an infinite or huge half
 * window reaches both ends, so a window of Infinity seconds is the whole
 * signal, as in the JS. This used to treat any half window of 1e9 samples
 * or more as 0, which found nothing where the JS finds the formants of the
 * whole signal.
 */
inline bool WindowBounds(real half, int64_t center, uint32_t len, int64_t* a0, int64_t* b0) {
  if (half != half) return false;
  const int64_t h = HoldHalf(half);
  const int64_t c = center > kWindowLimit ? kWindowLimit : (center < -kWindowLimit ? -kWindowLimit : center);
  const int64_t lo = c - h;
  const int64_t hi = c + h;
  *a0 = lo > 0 ? lo : 0;
  *b0 = static_cast<int64_t>(len) < hi ? static_cast<int64_t>(len) : hi;
  return true;
}

}  // namespace formants_detail

/* Reals of scratch EstimateFormants needs for these settings on a signal of len samples, or 0 for
 * a decimation under 1 or a negative order. The window holds at most min(2 * half, len) samples,
 * so a len bounds what an infinite or huge window needs; without one the figure is for a window
 * of any length, and past 2^32 - 1 it is held there, which no scratch can be. */
inline uint32_t FormantScratch(real sr, real win_sec = 0.04_r, int decim = 4, int order = 14,
                               uint32_t len = 0xffffffffu) {
  if (decim < 1 || order < 0) return 0;
  const real half = formants_detail::HalfWindow(sr, win_sec);
  int64_t span = half > 0.0_r ? 2 * formants_detail::HoldHalf(half) : 0;
  if (span > static_cast<int64_t>(len)) span = static_cast<int64_t>(len);
  const int64_t need = (16 * static_cast<int64_t>(decim) + 1) + span / decim + 4 * (static_cast<int64_t>(order) + 1) +
                       2 * static_cast<int64_t>(order);
  return need > 0xffffffffll ? 0xffffffffu : static_cast<uint32_t>(need);
}

/*
 * Formants of x[0..len) around sample `center`, ascending in frequency. Up
 * to cap of them go to out. Returns the number found, which can exceed cap
 * (the lowest cap are written), 0 when the window is too short for the
 * order or holds silence, and -1 for a decimation under 1, a negative order
 * or short scratch.
 */
inline int32_t EstimateFormants(const float* x, uint32_t len, real sr, int64_t center, FormantEstimate* out, uint32_t cap,
                                real* scratch, uint32_t scratch_len, real win_sec = 0.04_r, int decim = 4,
                                int order = 14) {
  using namespace formants_detail;
  if (decim < 1 || order < 0) return -1;
  if (scratch == nullptr || scratch_len < FormantScratch(sr, win_sec, decim, order, len)) return -1;

  int64_t a0 = 0;
  int64_t b0 = 0;
  if (!WindowBounds(HalfWindow(sr, win_sec), center, len, &a0, &b0)) return 0;
  const int taps = 16 * decim + 1;
  const int64_t mid = (taps - 1) / 2;
  const real fc = 0.45_r / static_cast<real>(decim);

  real* h = scratch;
  real hs = 0.0_r;
  for (int i = 0; i < taps; ++i) {
    const real t = static_cast<real>(i) - static_cast<real>(taps - 1) / 2.0_r;
    h[i] = (t == 0.0_r ? 2.0_r * fc : fm::Sin(2.0_r * kPi * fc * t) / (kPi * t)) *
           (0.54_r - 0.46_r * fm::Cos((2.0_r * kPi * static_cast<real>(i)) / static_cast<real>(taps - 1)));
    hs += h[i];
  }
  for (int i = 0; i < taps; ++i) h[i] = h[i] / hs;

  if (b0 - a0 < 0) return 0;
  const int64_t n = (b0 - a0) / decim;
  if (n < static_cast<int64_t>(order) * 3) return 0;

  real* y = h + taps;
  for (int64_t i = 0; i < n; ++i) {
    real s = 0.0_r;
    for (int k = 0; k < taps; ++k) {
      const int64_t j = a0 + i * decim + k - mid;
      if (j >= 0 && j < static_cast<int64_t>(len)) s += h[k] * x[j];
    }
    y[i] = s;
  }
  /* pre-emphasis and window, in place from the end so y[i - 1] is still the input */
  for (int64_t i = n - 1; i >= 0; --i) {
    y[i] = (y[i] - 0.97_r * (i > 0 ? y[i - 1] : 0.0_r)) *
           (0.54_r - 0.46_r * fm::Cos((2.0_r * kPi * static_cast<real>(i)) / static_cast<real>(n - 1)));
  }
  const real* z = y;

  const int p = order;
  real* r = y + n;
  real* a = r + (p + 1);
  real* prev = a + (p + 1);
  real* c = prev + (p + 1);
  real* zr = c + (p + 1);
  real* zi = zr + p;
  for (int k = 0; k <= p; ++k) {
    real acc = 0.0_r;
    for (int64_t i = k; i < n; ++i) acc += z[i] * z[i - k];
    r[k] = acc;
  }
  if (r[0] <= 0.0_r) return 0;
  r[0] *= 1.0_r + 1e-9_r;

  for (int j = 0; j <= p; ++j) a[j] = 0.0_r;
  a[0] = 1.0_r;
  real e = r[0];
  for (int i = 1; i <= p; ++i) {
    real acc = r[i];
    for (int j = 1; j < i; ++j) acc += a[j] * r[i - j];
    const real k = -acc / e;
    for (int j = 0; j <= p; ++j) prev[j] = a[j];
    for (int j = 1; j < i; ++j) a[j] = prev[j] + k * prev[i - j];
    a[i] = k;
    e *= 1.0_r - k * k;
  }

  /* roots of z^p + a1 z^(p-1) + ... + ap */
  for (int j = 0; j <= p; ++j) c[p - j] = a[j];
  for (int k = 0; k < p; ++k) {
    zr[k] = 0.9_r * fm::Cos((2.0_r * kPi * static_cast<real>(k)) / static_cast<real>(p) + 0.4_r);
    zi[k] = 0.9_r * fm::Sin((2.0_r * kPi * static_cast<real>(k)) / static_cast<real>(p) + 0.4_r);
  }
  for (int it = 0; it < 500; ++it) {
    real move = 0.0_r;
    for (int k = 0; k < p; ++k) {
      real pr = c[p];
      real pi = 0.0_r;
      for (int j = p - 1; j >= 0; --j) {
        const real tr = pr * zr[k] - pi * zi[k] + c[j];
        pi = pr * zi[k] + pi * zr[k];
        pr = tr;
      }
      real dr = c[p];
      real di = 0.0_r;
      for (int j = 0; j < p; ++j) {
        if (j == k) continue;
        const real ar = zr[k] - zr[j];
        const real ai = zi[k] - zi[j];
        const real tr = dr * ar - di * ai;
        di = dr * ai + di * ar;
        dr = tr;
      }
      real qr, qi;
      Quotient(pr, pi, dr, di, &qr, &qi);
      zr[k] -= qr;
      zi[k] -= qi;
      move = JsMax(move, fm::Abs(qr) + fm::Abs(qi));
    }
    /* the TypeScript's 1e-12; a float's moves bottom out near 5e-7, so a float build would
     * run every one of the iterations without this */
    if (move < (kRealIsDouble ? 1e-12_r : 1e-6_r)) break;
  }

  /* candidates collect over the decimated signal, which is no longer needed: n >= 3 order */
  const real fs = sr / static_cast<real>(decim);
  FormantEstimate* found = reinterpret_cast<FormantEstimate*>(y);
  int32_t count = 0;
  for (int k = 0; k < p; ++k) {
    if (zi[k] <= 0.0_r) continue;
    const real f = (fm::Atan2(zi[k], zr[k]) * fs) / (2.0_r * kPi);
    const real bw = (-fm::Log(Hypot(zr[k], zi[k])) * fs) / kPi;
    if (f > 90.0_r && f < fs / 2.0_r - 100.0_r && bw < 700.0_r) {
      /* stable insertion by frequency */
      int32_t at = count;
      while (at > 0 && found[at - 1].f > f) {
        found[at] = found[at - 1];
        --at;
      }
      found[at] = {f, bw};
      ++count;
    }
  }
  for (int32_t i = 0; i < count && static_cast<uint32_t>(i) < cap; ++i) out[i] = found[i];
  return count;
}

}  // namespace bellows
