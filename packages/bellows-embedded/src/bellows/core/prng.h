/* Direct transcription of src/core/prng.ts. All uint32 ops, so streams
 * are bit-identical to the JS for the same seed.
 *
 * FORKING, and how to match a browser stream exactly.
 *
 * The TypeScript derives child streams by label:
 *
 *   rng(label).fork(child)  ===  rng(label + '::' + child)
 *
 * It is literal string concatenation, nothing more, so there is no fork
 * method here and none is needed. Write the full path and you land on the
 * same stream the browser is on:
 *
 *   JS   b.rng('piece').fork('ch0').fork('snare/noise')
 *   C++  rng.Init("piece::ch0::snare/noise")
 *
 * That is deliberate: storing a label per Rng so Fork() could concatenate
 * would cost a char buffer per voice, and the caller already knows the
 * path at the point of construction.
 *
 * Which labels the engines use is a property of the TypeScript, not of
 * this library. As of the port: snare forks 'snare/noise', clap forks
 * 'clap/noise', tom forks 'tom/noise', the noise synth forks 'noise',
 * va forks 'va', formant forks
 * 'vibrato' for its LFO only, and pluck, modal and tube take the parent
 * stream directly. The C++ voices take one Rng and use it the way the JS
 * uses its own, so passing the correctly labelled stream is what makes
 * the noise match. Nothing enforces this: if you pass an unlabelled Rng
 * you get perfectly good noise that is simply not the browser's noise.
 *
 * LABELS ARE ASCII. The JS hashes str.charCodeAt(i), which is a UTF-16
 * code unit, and str.length, which counts code units. This hashes bytes.
 * The two agree for every character below 0x80 and cannot agree above it,
 * because one U+00E9 is a single 0xE9 code unit in the browser and two
 * bytes (0xC3 0xA9) here. Measured: "cafe" with an acute accent seeds
 * 0x14cad659 in the JS and 0x1ab6029e here. Every label in this tree and
 * every label the engines use is ASCII; keep yours ASCII too, or the
 * stream is simply a different stream from the browser's. */
#pragma once
#include <stdint.h>

#include "bellows/config.h"

namespace bellows {

/*
 * constexpr so the two static_asserts below run on every target this
 * header is compiled for, rather than only where a test happens to run.
 * It is still an ordinary inline function at a runtime call site.
 */
inline constexpr uint32_t Xmur3(const char* s) {
  uint32_t h = 1779033703u;
  uint32_t len = 0;
  for (const char* p = s; *p; ++p) ++len;
  h ^= len;
  for (const char* p = s; *p; ++p) {
    /* Read the byte through unsigned char, never through plain char.
     * Plain char's signedness is implementation defined: signed on the
     * x86-64 host where test/parity/render.cpp is built and where the
     * prng row is proved bit exact, unsigned on ARM EABI, which is every
     * board this library targets. static_cast<uint32_t> of a negative
     * char sign extends, so a byte of 0xE9 entered the mix as
     * 0xFFFFFFE9 on the host and as 0x000000E9 on the board and the two
     * seeds diverged for the rest of the stream. Measured on the label
     * below: 0x33bbfd30 signed against 0x1ab6029e unsigned. The parity
     * harness only ever builds for the host, so it is structurally
     * unable to see that; the asserts below are the gate that is not. */
    h = (h ^ static_cast<uint32_t>(static_cast<unsigned char>(*p))) * 3432918353u;
    h = (h << 13) | (h >> 19);
  }
  h = (h ^ (h >> 16)) * 2246822507u;
  h = (h ^ (h >> 13)) * 3266489909u;
  return h ^ (h >> 16);
}

/* A label whose fourth character is two bytes above 0x7f, so the constant
 * differs between the two signedness choices. Whatever plain char is on
 * the compiler reading this header, one answer has to come out. */
static_assert(Xmur3("caf\xc3\xa9") == 0x1ab6029eu,
              "Xmur3 must hash bytes as unsigned on every target");
/* And an ASCII label, hashed here and in the browser, to pin the half of
 * the contract that the fix must not have moved. Node, same generator:
 * xmur3('bringup')() is 0xe9e81aca. */
static_assert(Xmur3("bringup") == 0xe9e81acau, "Xmur3 must match the JS for ASCII labels");

class Rng {
 public:
  void Init(uint32_t seed) { a_ = seed; }
  void Init(const char* label) { a_ = Xmur3(label); }

  uint32_t NextU32() {
    a_ += 0x6d2b79f5u;
    uint32_t t = (a_ ^ (a_ >> 15)) * (1u | a_);
    t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
    return t ^ (t >> 14);
  }

  /* The JS `/ 4294967296`: exactly, in the double build; rounded to float in the float one. */
  real Next() { return static_cast<real>(NextU32()) * 2.3283064365386963e-10_r; }
  real Bipolar() { return 2.0_r * Next() - 1.0_r; }

  /*
   * The NamedRng helpers of src/core/prng.ts, one draw each as there unless
   * noted. The double build computes them as the JS does, so a stream gives
   * the browser's integers, picks, shuffles and floats. The float build's
   * Next() rounds to float and reaches 1.0 on the top 128 of the 2^32 values,
   * so Int, Pick and Shuffle there take the index from the integer draw,
   * floor(u * n / 2^32), which is always in range: the same integer the JS
   * gives for every n below 2^21.
   */

  /* rng.int(n): (next() * n) | 0, uniform in [0, n) for n > 0. */
  int32_t Int(int32_t n) {
    if constexpr (kRealIsDouble) {
      /* |next() * n| < 2^31, so truncation is all of ToInt32 */
      return static_cast<int32_t>(Next() * static_cast<real>(n));
    } else {
      const uint64_t m = n < 0 ? static_cast<uint64_t>(-static_cast<int64_t>(n)) : static_cast<uint64_t>(n);
      const int64_t q = static_cast<int64_t>((static_cast<uint64_t>(NextU32()) * m) >> 32);
      return static_cast<int32_t>(n < 0 ? -q : q);
    }
  }

  /* rng.pick(arr): arr[Int(len)]. Draws even for an empty array, as the JS
   * does, and then returns nullptr where the JS returns undefined. */
  template <class T>
  const T* Pick(const T* arr, int32_t len) {
    const int32_t i = Int(len);
    return (arr != nullptr && len > 0) ? &arr[i] : nullptr;
  }

  /* rng.range(lo, hi): lo + next() * (hi - lo). */
  real Range(real lo, real hi) { return lo + Next() * (hi - lo); }

  /* rng.chance(p): next() < p. */
  bool Chance(real p) { return Next() < p; }

  /* rng.shuffle(arr), Fisher-Yates from the top, one draw per position
   * above the first. In place: the JS returns a shuffled copy, so copy
   * first to keep the original. */
  template <class T>
  void Shuffle(T* arr, int32_t len) {
    for (int32_t i = len - 1; i > 0; --i) {
      const int32_t j = Int(i + 1);
      const T t = arr[i];
      arr[i] = arr[j];
      arr[j] = t;
    }
  }

  /* rng.gauss(): four draws, (sum - 2) * SQRT2 * 0.875, so a standard
   * deviation of about 0.714 (src/types.ts says why it is not 1). The
   * draws are sequenced here because C++ leaves the order of a + b's
   * operands open, and the sum depends on which draw lands where. */
  real Gauss() {
    const real a = Next();
    const real b = Next();
    const real c = Next();
    const real d = Next();
    return (a + b + c + d - 2.0_r) * kSqrt2 * 0.875_r;
  }

  /* rng.weighted(weights): the index where next() times the total, less
   * each weight in turn, first reaches zero; the last index if rounding
   * leaves it above. -1 for an empty list, after the draw, as in the JS. */
  template <class W>
  int32_t Weighted(const W* w, int32_t len) {
    real total = 0.0_r;
    for (int32_t i = 0; i < len; ++i) total += static_cast<real>(w[i]);
    real r = Next() * total;
    for (int32_t i = 0; i < len; ++i) {
      r -= static_cast<real>(w[i]);
      if (r <= 0.0_r) return i;
    }
    return len - 1;
  }

 private:
  /* Math.SQRT2 */
  static constexpr real kSqrt2 = 1.4142135623730951_r;
  uint32_t a_ = 0;
};

}  // namespace bellows
