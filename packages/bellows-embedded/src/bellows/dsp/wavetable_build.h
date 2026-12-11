/* Transcription of the building half of src/dsp/wavetable.ts:
 * WavetableSet.fromFrames and classicWavetables.
 *
 * FromFrames band limits a set of single cycle frames into the mipmap
 * dsp/wavetable.h reads: level 0 keeps every harmonic below the table
 * Nyquist, each level below halves the highest kept harmonic down to 1,
 * and each level is made by zeroing the harmonics above its limit in the
 * frame's spectrum (the Nyquist bin always) and transforming back. The
 * transform is the JS module's own private radix-2 FFT, transcribed here
 * as it is written there (a twiddle advanced by complex multiplication
 * through each block, and a division by the size on the way back), rather
 * than dsp/fft.h's: wavetable.ts keeps its FFT apart from src/dsp/fft.ts
 * on purpose, and a different transform is a different table.
 *
 * Where it runs. The default morph table is generated into flash by
 * tools/gen-tables.mjs, which calls the JS fromFrames, and this file is
 * not needed for it. This is for a set the program makes itself, from
 * frames it computes or loads, which is what makeWavetableEngine(set) is
 * for in the JS: Wavetable::Init takes the result. It is a setup-time
 * cost, one forward transform per frame and one inverse per frame per
 * level: 44 transforms for four frames at 2048 points (ten levels).
 *
 * Storage is the caller's: the mipmap is WavetableSetExt::Samples floats
 * ([level][frame][sample], what WavetableMip points at), and the transform
 * works in Scratch reals, the two spectra the JS holds as Float64Array.
 * The JS keeps every frame's spectrum until every level is built; this
 * builds all of one frame's levels from its spectrum before taking the
 * next frame, which writes the same values with one spectrum of scratch
 * instead of one per frame.
 *
 * A set remembers the sample rate it was built at, as the JS one does, and
 * passing SampleRate() with the mip to WavetableOsc or Wavetable has the
 * double build choose mip levels by it, as the JS does; see
 * dsp/wavetable.h for the float build.
 */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/wavetable.h"

namespace bellows {

namespace wavetable_build_detail {

/* fftInPlace from wavetable.ts: n a power of two, inverse divides by n. */
inline void Fft(real* re, real* im, int n, bool inverse) {
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; (j & bit) != 0; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) {
      real t = re[i];
      re[i] = re[j];
      re[j] = t;
      t = im[i];
      im[i] = im[j];
      im[j] = t;
    }
  }
  for (int len = 2; len <= n; len <<= 1) {
    const real ang = ((inverse ? 2.0_r : -2.0_r) * kPi) / static_cast<real>(len);
    const real wr = fm::Cos(ang);
    const real wi = fm::Sin(ang);
    const int half = len >> 1;
    for (int i = 0; i < n; i += len) {
      real cr = 1.0_r;
      real ci = 0.0_r;
      for (int k = 0; k < half; ++k) {
        const real ur = re[i + k];
        const real ui = im[i + k];
        const real vr = re[i + k + half] * cr - im[i + k + half] * ci;
        const real vi = re[i + k + half] * ci + im[i + k + half] * cr;
        re[i + k] = ur + vr;
        im[i + k] = ui + vi;
        re[i + k + half] = ur - vr;
        im[i + k + half] = ui - vi;
        const real ncr = cr * wr - ci * wi;
        ci = cr * wi + ci * wr;
        cr = ncr;
      }
    }
  }
  if (inverse) {
    for (int i = 0; i < n; ++i) {
      re[i] /= static_cast<real>(n);
      im[i] /= static_cast<real>(n);
    }
  }
}

inline constexpr bool UsableLength(int n) { return n >= 4 && (n & (n - 1)) == 0; }

inline constexpr uint32_t Saturate(uint64_t x) { return x < 0xffffffffu ? static_cast<uint32_t>(x) : 0xffffffffu; }

}  // namespace wavetable_build_detail

/* Mip levels of a table `length` points long: one per harmonic limit,
 * length/2 - 1 halved down to 1. */
inline constexpr int WavetableLevels(int length) {
  int c = 0;
  for (int h = (length >> 1) - 1; h >= 1; h >>= 1) ++c;
  return c;
}

/*
 * The JS WavetableSet in caller storage: the mipmap, the harmonic limits
 * and the sample rate, with Mip() the view dsp/wavetable.h reads. Not
 * copyable, since the view points at the limits inside this object.
 */
class WavetableSetExt {
 public:
  /* A 2^31 point table has 30 levels. */
  static constexpr int kMaxLevels = 30;

  WavetableSetExt() = default;
  WavetableSetExt(const WavetableSetExt&) = delete;
  WavetableSetExt& operator=(const WavetableSetExt&) = delete;

  /* Floats of mipmap for frame_count frames of length points. */
  static constexpr uint32_t Samples(int frame_count, int length) {
    /* in 64 bits and saturated, so a huge count cannot wrap past the length check */
    return frame_count < 1 || length < 1
               ? 0u
               : wavetable_build_detail::Saturate(static_cast<uint64_t>(WavetableLevels(length)) * static_cast<uint64_t>(frame_count) *
                          static_cast<uint64_t>(length));
  }

  /* Reals of transform scratch: one frame's spectrum and the working copy. */
  static constexpr uint32_t Scratch(int length) { return 4u * static_cast<uint32_t>(length); }

  /*
   * WavetableSet.fromFrames: frames holds frame_count single cycles of
   * `length` points each, one after another. False where the JS throws (no
   * frames, a length that is not a power of two of at least 4) or for short
   * storage, and the set is then empty.
   */
  bool FromFrames(const float* frames, int frame_count, int length, real sample_rate, float* buf, uint32_t len,
                  real* scratch, uint32_t scratch_len) {
    namespace wb = wavetable_build_detail;
    mip_ = WavetableMip{nullptr, nullptr, 0, 0, 0};
    if (frames == nullptr || frame_count < 1) return false;
    if (!wb::UsableLength(length)) return false;
    if (buf == nullptr || len < Samples(frame_count, length)) return false;
    if (scratch == nullptr || scratch_len < Scratch(length)) return false;

    const int n = length;
    int levels = 0;
    for (int h = (n >> 1) - 1; h >= 1; h >>= 1) max_harm_[levels++] = h;

    real* spec_re = scratch;
    real* spec_im = spec_re + n;
    real* re = spec_im + n;
    real* im = re + n;
    for (int f = 0; f < frame_count; ++f) {
      const float* frame = frames + static_cast<long>(f) * n;
      for (int i = 0; i < n; ++i) {
        spec_re[i] = frame[i];
        spec_im[i] = 0.0_r;
      }
      wb::Fft(spec_re, spec_im, n, false);
      for (int l = 0; l < levels; ++l) {
        const int keep = max_harm_[l];
        for (int k = 0; k < n; ++k) {
          const int harm = k <= (n >> 1) ? k : n - k;
          if (harm > keep || harm == (n >> 1)) {
            re[k] = 0.0_r;
            im[k] = 0.0_r;
          } else {
            re[k] = spec_re[k];
            im[k] = spec_im[k];
          }
        }
        wb::Fft(re, im, n, true);
        float* out = buf + (static_cast<long>(l) * frame_count + f) * n;
        for (int i = 0; i < n; ++i) out[i] = re[i];
      }
    }
    sr_ = sample_rate;
    mip_ = WavetableMip{buf, max_harm_, levels, frame_count, n};
    return true;
  }

  /* The view WavetableOsc and Wavetable read; levels is 0 until built. */
  const WavetableMip& Mip() const { return mip_; }
  bool Ready() const { return mip_.levels > 0; }
  /* The rate the set was built at, which the JS's levelFor divides. */
  real SampleRate() const { return sr_; }
  int FrameCount() const { return mip_.frames; }
  int TableLength() const { return mip_.length; }

  /* levelFor: the smallest level whose top harmonic stays under the
   * Nyquist of the set's rate at hz; the last level above it. */
  int LevelFor(real hz) const {
    if (hz <= 0.0_r) return 0;
    const real allowed = sr_ / (2.0_r * hz);
    const int last = mip_.levels - 1;
    for (int l = 0; l <= last; ++l) {
      if (static_cast<real>(max_harm_[l]) <= allowed) return l;
    }
    return last;
  }

 private:
  int max_harm_[kMaxLevels] = {};
  WavetableMip mip_{nullptr, nullptr, 0, 0, 0};
  real sr_ = 0.0_r;
};

/* ------------------------------------------------------------------ */
/* Classic shapes                                                       */
/* ------------------------------------------------------------------ */

enum class ClassicWave : uint8_t { kSaw = 0, kSquare, kTriangle };

/* The JS builds the classic frames at this length. */
inline constexpr int kClassicWavetableLength = 2048;

/*
 * frameFromSineAmps: one full bandwidth cycle of the shape, summed from its
 * Fourier series by an inverse transform, into out[0 .. 2048). The saw
 * rises as 2t - 1, the square is +1 over the first half cycle, the
 * triangle rises through 0 at t = 0 to +1 at t = 0.25. scratch is
 * 2 * 2048 reals.
 */
inline void ClassicWavetableFrame(ClassicWave shape, float* out, real* scratch) {
  const int n = kClassicWavetableLength;
  real* re = scratch;
  real* im = scratch + n;
  for (int i = 0; i < n; ++i) re[i] = im[i] = 0.0_r;
  const real nr = static_cast<real>(n);
  for (int k = 1; k < (n >> 1); ++k) {
    const real kr = static_cast<real>(k);
    real a = 0.0_r;
    if (shape == ClassicWave::kSaw) {
      a = -2.0_r / (kPi * kr);
    } else if (shape == ClassicWave::kSquare) {
      a = k % 2 == 1 ? 4.0_r / (kPi * kr) : 0.0_r;
    } else {
      a = k % 2 == 1 ? ((8.0_r / (kPi * kPi)) * (k % 4 == 1 ? 1.0_r : -1.0_r)) / (kr * kr) : 0.0_r;
    }
    if (a == 0.0_r) continue;
    /* x[n] = sum a_k sin(2 pi k n / N)  <=>  X[k] = -i a_k N/2 */
    im[k] = (-a * nr) / 2.0_r;
    im[n - k] = (a * nr) / 2.0_r;
  }
  wavetable_build_detail::Fft(re, im, n, true);
  for (int i = 0; i < n; ++i) out[i] = re[i];
}

/*
 * One of classicWavetables(sampleRate)'s three sets: the frame, then
 * FromFrames. buf is WavetableSetExt::Samples(1, 2048) floats and scratch
 * WavetableSetExt::Scratch(2048) reals. The frame is made in the last
 * level's place in buf, which FromFrames reads in full before it writes
 * any level.
 */
inline bool ClassicWavetable(ClassicWave shape, real sample_rate, WavetableSetExt* set, float* buf, uint32_t len,
                             real* scratch, uint32_t scratch_len) {
  const int n = kClassicWavetableLength;
  const uint32_t need = WavetableSetExt::Samples(1, n);
  if (set == nullptr || buf == nullptr || len < need || scratch == nullptr ||
      scratch_len < WavetableSetExt::Scratch(n)) {
    return false;
  }
  float* frame = buf + need - static_cast<uint32_t>(n);
  ClassicWavetableFrame(shape, frame, scratch);
  return set->FromFrames(frame, 1, n, sample_rate, buf, len, scratch, scratch_len);
}

#if BELLOWS_WT_RUNTIME
/* ------------------------------------------------------------------ */
/* The default morph table, built on first use                         */
/* ------------------------------------------------------------------ */

static_assert(kRealIsDouble, "BELLOWS_WT_RUNTIME builds the TypeScript's table, in the double build");

namespace wavetable_build_detail {
/* Zero-initialised statics: in WebAssembly they take memory, not bytes of the module. */
inline float g_morph_frames[kWtMorphFrames * kWtMorphLength];
inline float g_morph_data[kWtMorphLevels * kWtMorphFrames * kWtMorphLength];
inline real g_morph_scratch[4 * kWtMorphLength];
inline WavetableSetExt g_morph;

/* buildMorphFrames from src/engines/wavetable.ts: sine, triangle, saw and square at t = i / n,
 * each value computed in double and stored as a float, as the TypeScript's Float32Array does. */
inline void BuildMorphFrames(float* out) {
  const int n = kWtMorphLength;
  float* sine = out;
  float* tri = out + n;
  float* saw = out + 2 * n;
  float* square = out + 3 * n;
  for (int i = 0; i < n; ++i) {
    const real t = static_cast<real>(i) / static_cast<real>(n);
    sine[i] = static_cast<float>(fm::Sin(2.0_r * kPi * t));
    tri[i] = static_cast<float>(t < 0.5_r ? 4.0_r * t - 1.0_r : 3.0_r - 4.0_r * t);
    saw[i] = static_cast<float>(2.0_r * t - 1.0_r);
    square[i] = t < 0.5_r ? 1.0f : -1.0f;
  }
}
}  // namespace wavetable_build_detail

/*
 * The TypeScript's defaultSet(): WavetableSet.fromFrames(buildMorphFrames(), sampleRate). Its
 * samples do not depend on the rate (the rate only picks levels, and a WavetableMip carries none),
 * so one table serves every rate. Built the first time an oscillator or the engine asks for it,
 * about 80 FFTs of 2048 points; every later call returns the same table.
 */
inline const WavetableMip& WtMorph() {
  namespace wb = wavetable_build_detail;
  if (!wb::g_morph.Ready()) {
    wb::BuildMorphFrames(wb::g_morph_frames);
    wb::g_morph.FromFrames(wb::g_morph_frames, kWtMorphFrames, kWtMorphLength, static_cast<real>(BELLOWS_SAMPLE_RATE),
                           wb::g_morph_data, static_cast<uint32_t>(kWtMorphLevels * kWtMorphFrames * kWtMorphLength),
                           wb::g_morph_scratch, static_cast<uint32_t>(4 * kWtMorphLength));
  }
  return wb::g_morph.Mip();
}
static_assert(WavetableLevels(kWtMorphLength) == kWtMorphLevels, "kWtMorphLevels is the level count of kWtMorphLength");
#endif

}  // namespace bellows
