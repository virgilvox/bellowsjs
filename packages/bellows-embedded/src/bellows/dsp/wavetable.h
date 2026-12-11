/* Transcription of src/dsp/wavetable.ts, the reading half.
 *
 * A WavetableMip is one or more single cycle frames plus band limited
 * copies per octave: level 0 keeps every harmonic below the table Nyquist,
 * each level below halves the highest kept harmonic down to 1. The
 * oscillator picks the level whose top harmonic stays under the output
 * Nyquist for the current frequency, then interpolates linearly across
 * phase and across frames for position scanning.
 *
 * The BUILDING half of that file is dsp/wavetable_build.h. The default
 * table does not use it: WavetableSet.fromFrames runs a radix-2 FFT per
 * frame per level, 320 KB and about 80 FFTs for the default table, and
 * there is no reason to spend the cycles at boot, so the default mipmap is
 * generated into flash by tools/gen-tables.mjs (which calls the library's
 * own fromFrames) and dsp/wavetable_tables.h carries it, with the
 * generator's comment carrying the measured cost of each table length.
 * wavetable_build.h is for a set a program makes from its own frames, in
 * its own storage, as makeWavetableEngine(set) takes one in the JS.
 *
 * PHASE is a uint32 counter, not a float, for the reason config.h gives:
 * a float accumulator loses part of every increment as it approaches 1.0,
 * systematically, so the error grows with the length of the note. Here it
 * pays twice, because the counter IS the table index: the top log2(length)
 * bits are the sample index and the rest are the interpolation fraction, so
 * a lookup costs a shift and a mask rather than a float multiply, a floor
 * and a subtract.
 *
 * MIP SELECTION RATE. A JS set carries the sample rate it was built at and
 * picks mip levels with that rate, so feeding a set to a voice running at
 * another rate shifts the switch points by the ratio. A table in flash has
 * no rate of its own, so by default mip selection uses the rate the
 * oscillator was initialised with. For the default engine the two agree,
 * since the JS builds and caches one default set per sample rate. A table
 * given with its rate (Init and SetTable with table_rate, as a
 * WavetableSetExt has one) is chosen by that rate in the double build, as
 * the JS chooses, and by the oscillator's rate in the float build, which
 * keeps the bytes per oscillator that would hold it: a board builds its
 * tables at the rate it plays.
 */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#if BELLOWS_WT_RUNTIME
namespace bellows {
/* The default morph table's shape when it is built on first use (config.h, BELLOWS_WT_RUNTIME):
 * the TypeScript's, four frames of 2048 points in ten levels. */
inline constexpr int kWtMorphFrames = 4;
inline constexpr int kWtMorphLength = 2048;
inline constexpr int kWtMorphLevels = 10;
}  // namespace bellows
#else
#include "bellows/dsp/wavetable_tables.h"
#endif

namespace bellows {

/* Frames laid out [level][frame][sample], one contiguous blob. */
struct WavetableMip {
  const float* data;
  /* Highest harmonic kept at each level, strictly decreasing down to 1. */
  const int* max_harm;
  int levels;
  int frames;
  /* Single cycle length, a power of two, at least 4. */
  int length;
};

/* The default morph table: sine, triangle, saw, square. WtMorph() is it in either build: the
 * constant out of flash, or, with BELLOWS_WT_RUNTIME, the table dsp/wavetable_build.h builds the
 * first time it is asked for (that header is included at the end of this one). */
#if BELLOWS_WT_RUNTIME
inline const WavetableMip& WtMorph();
#else
inline constexpr WavetableMip kWtMorph = {&kWtMorphData[0][0][0], kWtMorphMaxHarm, kWtMorphLevels,
                                          kWtMorphFrames, kWtMorphLength};
inline const WavetableMip& WtMorph() { return kWtMorph; }
#endif

/* Index bits of a power of two length. Shifting a uint32 by 32 is
 * undefined, so this is also what keeps an oscillator that was never
 * initialised readable: it seeds index_bits_ from the default table. */
inline constexpr int WtIndexBits(int length) {
  int k = 0;
  while ((1 << k) < length) ++k;
  return k;
}

namespace wavetable_detail {

/* The rate mip levels are chosen by: the oscillator's, or in the double
 * build a table's own when it was given one. Empty in the float build, so
 * as a base it costs no RAM there. */
template <bool kDouble>
struct TableRate {
  void SetTableRate(bool, real) {}
  real SelectionRate(real osc_rate) const { return osc_rate; }
};

template <>
struct TableRate<true> {
  real table_rate = 0.0_r;
  bool has_table_rate = false;
  void SetTableRate(bool has, real rate) {
    has_table_rate = has;
    table_rate = rate;
  }
  real SelectionRate(real osc_rate) const { return has_table_rate ? table_rate : osc_rate; }
};

}  // namespace wavetable_detail

class WavetableOsc : private wavetable_detail::TableRate<kRealIsDouble> {
 public:
  void Init(real sample_rate) { Init(sample_rate, WtMorph()); }

  void Init(real sample_rate, const WavetableMip& table) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    SetTable(table);
  }

  /* A table built at table_rate, as a JS set is: see MIP SELECTION RATE. */
  void Init(real sample_rate, const WavetableMip& table, real table_rate) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    SetTable(table, table_rate);
  }

  void SetTable(const WavetableMip& t, real table_rate) {
    SetTableRate(true, table_rate);
    Take(t);
  }

  void SetTable(const WavetableMip& t) {
    SetTableRate(false, 0.0_r);
    Take(t);
  }

 private:
  void Take(const WavetableMip& t) {
    /*
     * The read below indexes with a shift and a mask, so a length that is
     * not a power of two would address outside the blob. The JS throws on
     * one; there is nothing to throw here, so a table that cannot be read
     * safely is replaced by the morph table rather than trusted. The
     * generator only ever emits powers of two, so this costs a handful of
     * bytes and fires only on a hand written mip.
     */
    const bool usable = t.data != nullptr && t.max_harm != nullptr && t.levels > 0 &&
                        t.frames > 0 && t.length >= 4 && (t.length & (t.length - 1)) == 0;
    t_ = usable ? t : WtMorph();
    if (!usable) SetTableRate(false, 0.0_r);
    index_bits_ = WtIndexBits(t_.length);
    mask_ = static_cast<uint32_t>(t_.length - 1);
    level_ = LevelFor(hz_);
  }

 public:
  void SetFreq(real hz) {
    hz_ = hz;
    /* The JS clamps hz / sampleRate into 0..0.5; PhaseIncrement clamps at
     * the same half cycle per sample and returns 0 for anything that is not
     * positive, NaN included. */
    if constexpr (kRealIsDouble) phase_.SetIncrement(Clamp(hz / sr_, 0.0_r, 0.5_r));
    else phase_.SetIncrement(hz / sr_);
    level_ = LevelFor(hz);
  }

  /** 0..1 scan across frames, linear crossfade between neighbours. */
  void SetPosition(real pos) { pos_ = Clamp(pos, 0.0_r, 1.0_r); }

  void Reset(real phase = 0.0_r) { phase_.Set(phase); }

  inline real Process() {
    const float* lvl = t_.data + static_cast<long>(level_) * t_.frames * t_.length;

    /* Top index_bits_ of the counter are the sample index, the rest are the
     * fraction between that sample and the next. Both exact, where the JS
     * multiplies its double phase by the length and floors it. */
    uint32_t i0, i1;
    real xf;
    if constexpr (kRealIsDouble) {
      /* the double build reads as the JS does: phase times the length, floored */
      const real x = phase_.Value() * static_cast<real>(t_.length);
      const real xi = floor(x);
      xf = x - xi;
      i0 = static_cast<uint32_t>(xi) & mask_;
      i1 = (static_cast<uint32_t>(xi) + 1u) & mask_;
    } else {
      i0 = phase_.Bits() >> (32 - index_bits_);
      i1 = (i0 + 1u) & mask_;
      xf = static_cast<real>(phase_.Bits() << index_bits_) * kPhaseToUnit;
    }

    /* pos_ is clamped into 0..1, so fpos lands in 0..frames-1 and the
     * truncation is a floor. ff > 0 therefore implies f0 <= frames - 2,
     * which is what keeps the second frame read in range: at pos_ = 1
     * exactly, fpos is exactly frames - 1 and ff is 0. */
    const real fpos = pos_ * static_cast<real>(t_.frames - 1);
    const int f0 = static_cast<int>(fpos);
    const real ff = fpos - static_cast<real>(f0);

    const float* a = lvl + static_cast<long>(f0) * t_.length;
    const real s0 = static_cast<real>(a[i0]) + (static_cast<real>(a[i1]) - a[i0]) * xf;
    real y = s0;
    if (ff > 0.0_r) {
      const float* b = a + t_.length;
      const real s1 = static_cast<real>(b[i0]) + (static_cast<real>(b[i1]) - b[i0]) * xf;
      y = s0 + (s1 - s0) * ff;
    }

    phase_.Advance();
    return y;
  }

  int Level() const { return level_; }

 private:
  /** Smallest mip level whose top harmonic stays below the output Nyquist. */
  int LevelFor(real hz) const {
    if (hz <= 0.0_r) return 0;
    const real allowed = SelectionRate(sr_) / (2.0_r * hz);
    const int last = t_.levels - 1;
    for (int l = 0; l <= last; ++l) {
      if (static_cast<real>(t_.max_harm[l]) <= allowed) return l;
    }
    /* Reached by a frequency above the Nyquist, and by a NaN one, since
     * every comparison above is false for a NaN. Both give the most band
     * limited level, which is what the JS does, and the index is in range
     * either way. */
    return last;
  }

  WavetableMip t_ = WtMorph();
  real sr_ = 48000.0_r;
  real hz_ = 0.0_r, pos_ = 0.0_r;
  CyclePhase phase_;
  uint32_t mask_ = static_cast<uint32_t>(kWtMorphLength - 1);
  int index_bits_ = WtIndexBits(kWtMorphLength), level_ = 0;
};

}  // namespace bellows

#if BELLOWS_WT_RUNTIME
#include "bellows/dsp/wavetable_build.h"
#endif
