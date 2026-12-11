/* Transcription of src/theory/progressions.ts. Seeded functional-harmony
 * progressions over scale degrees 0..6 (I..VII).
 *
 * A weight matrix encodes the usual pulls: predominants lead to
 * dominants, dominants resolve to the tonic, deceptive motion is possible
 * but rare. ChordWalker takes one weighted step per call; BuildProgression
 * writes one degree per bar, starting on the tonic and, by default,
 * closing on a cadence.
 *
 * Randomness goes through bellows::Rng exactly as the TypeScript's
 * rng.weighted does: one draw per step, multiplied by the row total, then
 * subtracted along the row until it reaches zero or below. Seed the Rng
 * with the label the browser used (Rng::Init("prog-a") is rng('prog-a'))
 * and, in the double build, the degrees are the browser's degrees. The
 * float build rounds each draw to float first (see core/prng.h), so a
 * draw that lands within float rounding of a row boundary can pick the
 * neighbouring degree.
 *
 * The weights are `real`: 0.1 is the TypeScript's 0.1 in the double build
 * and the nearest float in the float one. Nothing here allocates; the
 * progression is written to a caller buffer and its length returned. */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/prng.h"

namespace bellows {

/* Degrees per row and per column of the functional matrix. */
inline constexpr int kProgressionDegrees = 7;

/* Transition weights: kFunctionalWeights[from][to]. Rows and columns are
 * scale degrees 0..6 (I ii iii IV V vi viio in major). */
inline constexpr real kFunctionalWeights[kProgressionDegrees][kProgressionDegrees] = {
    /* I: moves anywhere, favours the predominants and dominant */
    {0.5_r, 1.5_r, 1.0_r, 3.0_r, 3.0_r, 2.0_r, 0.5_r},
    /* ii: predominant, pulls to V */
    {0.5_r, 0.25_r, 0.25_r, 0.5_r, 4.0_r, 0.5_r, 1.0_r},
    /* iii: colour chord, drifts to vi or IV */
    {0.5_r, 0.5_r, 0.1_r, 2.0_r, 1.0_r, 3.0_r, 0.1_r},
    /* IV: predominant, pulls to V, also plagal motion home */
    {2.0_r, 1.5_r, 0.25_r, 0.25_r, 4.0_r, 0.5_r, 1.0_r},
    /* V: resolves to I, deceptive to vi */
    {5.0_r, 0.25_r, 0.1_r, 0.5_r, 0.25_r, 1.5_r, 0.25_r},
    /* vi: relative, feeds the predominants */
    {0.5_r, 3.0_r, 0.5_r, 2.5_r, 1.5_r, 0.1_r, 0.25_r},
    /* viio: leading tone chord, resolves to I */
    {4.0_r, 0.25_r, 0.5_r, 0.25_r, 1.0_r, 0.5_r, 0.1_r},
};

/* Weights for the penultimate chord of a cadence: IV, V, or viio. */
inline constexpr real kCadenceWeights[kProgressionDegrees] = {0.0_r, 0.0_r, 0.0_r, 1.0_r,
                                                              5.0_r, 0.0_r, 1.5_r};

namespace progression_detail {

/* rng.weighted from src/core/prng.ts, line for line: the total in order,
 * one draw scaled by it, then subtraction until the remainder is <= 0.
 * The last index is the fallback when rounding leaves a sliver over. */
inline int Weighted(Rng& rng, const real* w, int n) {
  real total = 0.0_r;
  for (int i = 0; i < n; ++i) total += w[i];
  real r = rng.Next() * total;
  for (int i = 0; i < n; ++i) {
    r -= w[i];
    if (r <= 0.0_r) return i;
  }
  return n - 1;
}

}  // namespace progression_detail

/*
 * A step-by-step Markov walker over scale degrees. Each Step() draws the
 * next degree from the weight row of the current one.
 *
 * The matrix is a square size x size table in row-major order, the
 * functional matrix by default. The walker keeps pointers to the Rng and
 * the matrix, as the TypeScript keeps references, so both must outlive
 * it. A degree outside [0, size) has no row; Step() then leaves it where
 * it is and returns -1 rather than reading past the table, where the
 * TypeScript would throw on the missing row.
 */
class ChordWalker {
 public:
  ChordWalker() = default;
  explicit ChordWalker(Rng& rng, const real* matrix = &kFunctionalWeights[0][0],
                       int size = kProgressionDegrees, int start = 0) {
    Init(rng, matrix, size, start);
  }

  void Init(Rng& rng, const real* matrix = &kFunctionalWeights[0][0],
            int size = kProgressionDegrees, int start = 0) {
    rng_ = &rng;
    matrix_ = matrix;
    size_ = size;
    degree_ = start;
  }

  /* Advance to the next degree and return it. */
  int Step() {
    if (rng_ == nullptr || matrix_ == nullptr || degree_ < 0 || degree_ >= size_) return -1;
    degree_ = progression_detail::Weighted(*rng_, matrix_ + degree_ * size_, size_);
    return degree_;
  }

  /* Jump to a degree without consuming randomness. */
  void Reset(int degree = 0) { degree_ = degree; }

  int Degree() const { return degree_; }

 private:
  Rng* rng_ = nullptr;
  const real* matrix_ = &kFunctionalWeights[0][0];
  int size_ = kProgressionDegrees;
  int degree_ = 0;
};

/*
 * One scale degree per bar, starting on the tonic, written to out. With
 * cadence (the default) the last two bars close the phrase: IV, V or viio
 * into I. Two bars cannot hold that shape, because bar 0 is the tonic and
 * the one bar left is both penultimate and last, so it takes the cadence
 * chord and the pair is a half cadence.
 *
 * The walker and the cadence draws share the one Rng, in the order the
 * TypeScript interleaves them, so the stream stays in step with the
 * browser's for whatever is drawn from it next. Returns the number of
 * degrees written: bars, or 0 for bars <= 0. When cap is smaller than
 * bars, the first cap degrees are written and the rest of the draws are
 * still taken, so the Rng ends where the browser's does.
 */
inline int BuildProgression(Rng& rng, int bars, uint8_t* out, int cap, bool cadence = true) {
  if (bars <= 0) return 0;
  ChordWalker walker(rng);
  int written = 0;
  auto put = [&](int d) {
    if (out != nullptr && written < cap) out[written++] = static_cast<uint8_t>(d);
  };
  put(0);
  for (int i = 1; i < bars; ++i) {
    if (cadence && (i == bars - 2 || bars == 2)) {
      const int d = progression_detail::Weighted(rng, kCadenceWeights, kProgressionDegrees);
      put(d);
      walker.Reset(d);
    } else if (cadence && i == bars - 1) {
      put(0);
    } else {
      put(walker.Step());
    }
  }
  return written;
}

}  // namespace bellows
