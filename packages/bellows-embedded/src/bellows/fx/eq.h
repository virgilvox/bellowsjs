/* Parametric EQ, ported from src/fx/eq.ts.
 *
 * The TypeScript is six bands in series: band 0 a low shelf, bands 1
 * through 4 bells, band 5 a high shelf, one Svf per channel per band.
 * Eq6 is that, with the same modes, default frequencies and default Qs,
 * so it is the one parity checks against the source of truth.
 *
 * A band whose gain is exactly 0 dB is skipped, matching the JS. The Svf
 * bell and shelf modes are exact identities at 0 dB anyway, so skipping
 * changes nothing audible and makes 0 gain a bit-transparent bypass.
 * Re-enabling a band (its enabled flag going off to on) clears its filter
 * state so stale integrator energy cannot click in.
 *
 * Eq3 is a deliberate reduction, NOT a port: low shelf, one bell, high
 * shelf, at different default frequencies. It exists because six bands is
 * more tone control than a pedal usually needs and each band costs two
 * Svfs. Do not expect it to match the browser, because it is a different
 * filter. An earlier version of this file was a three band design
 * carrying a "from src/fx/eq.ts" comment, which is the kind of quiet
 * divergence a port accumulates if nobody diffs it.
 */
#pragma once
#include "bellows/config.h"
#include "bellows/dsp/filters.h"

namespace bellows {

/* Transcribed from BAND_MODES, BAND_FREQS and BAND_QS in eq.ts. */
inline constexpr int kEqBands = 6;
inline constexpr real kEqBandFreq[kEqBands] = {80.0_r, 250.0_r, 800.0_r, 2500.0_r, 6000.0_r, 12000.0_r};
inline constexpr real kEqBandQ[kEqBands] = {0.707_r, 1.0_r, 1.0_r, 1.0_r, 1.0_r, 0.707_r};

inline SvfMode EqBandMode(int i) {
  if (i == 0) return SvfMode::kLowShelf;
  if (i == kEqBands - 1) return SvfMode::kHighShelf;
  return SvfMode::kBell;
}

/** One band: a stereo pair of Svfs sharing frequency, gain and q. */
class EqBand {
 public:
  void Init(real sample_rate, SvfMode mode, real freq, real q) {
    for (int c = 0; c < 2; ++c) {
      svf_[c].Init(sample_rate);
      svf_[c].SetMode(mode);
    }
    freq_ = freq;
    q_ = q;
    gain_db_ = 0.0_r;
    enabled_ = true;
    Update();
  }

  /* Clamped as the JS setParam clamps (a NaN lands on the low end). Only `enabled` going from
   * off to on resets the filters, as in the JS: a gain moved to 0 and back resumes the state the
   * band held while it was skipped. */
  void Set(real freq, real gain_db, real q, bool enabled) {
    if (enabled && !enabled_) Reset();
    freq_ = Clamp(freq, 20.0_r, 20000.0_r);
    gain_db_ = Clamp(gain_db, -24.0_r, 24.0_r);
    q_ = Clamp(q, 0.1_r, 12.0_r);
    enabled_ = enabled;
    Update();
  }

  bool Bypassed() const { return !enabled_ || gain_db_ == 0.0_r; }

  inline real Process(int ch, real x) { return svf_[ch].Process(x); }

  void Reset() {
    svf_[0].Reset();
    svf_[1].Reset();
  }

 private:
  void Update() {
    for (int c = 0; c < 2; ++c) svf_[c].Set(freq_, q_, gain_db_);
  }
  Svf svf_[2];
  real freq_ = 1000.0_r, gain_db_ = 0.0_r, q_ = 1.0_r;
  bool enabled_ = true;
};

/** Six band parametric EQ. The faithful port. */
class Eq6 {
 public:
  struct Band {
    real freq;
    real gain_db;
    real q;
    bool enabled;
  };

  struct Params {
    Band band[kEqBands] = {
        {80.0_r, 0.0_r, 0.707_r, true},   {250.0_r, 0.0_r, 1.0_r, true},
        {800.0_r, 0.0_r, 1.0_r, true},    {2500.0_r, 0.0_r, 1.0_r, true},
        {6000.0_r, 0.0_r, 1.0_r, true},   {12000.0_r, 0.0_r, 0.707_r, true},
    };
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    for (int i = 0; i < kEqBands; ++i) {
      bands_[i].Init(sample_rate, EqBandMode(i), kEqBandFreq[i], kEqBandQ[i]);
    }
    SetParams(p);
  }

  void SetParams(const Params& p) {
    for (int i = 0; i < kEqBands; ++i) {
      bands_[i].Set(p.band[i].freq, p.band[i].gain_db, p.band[i].q, p.band[i].enabled);
    }
  }

  /* Bands run in series, and the JS runs each band over the whole span
   * before moving to the next, so the traversal order is band-major here
   * too. It is also the cache-friendly order. */
  void Process(float* l, float* r, int from, int to) {
    for (int i = 0; i < kEqBands; ++i) {
      if (bands_[i].Bypassed()) continue;
      for (int n = from; n < to; ++n) {
        l[n] = bands_[i].Process(0, l[n]);
        r[n] = bands_[i].Process(1, r[n]);
      }
    }
  }

  void Reset() {
    for (int i = 0; i < kEqBands; ++i) bands_[i].Reset();
  }

 private:
  EqBand bands_[kEqBands];
};

/** Three band reduction. See the header comment: not a port. */
class Eq3 {
 public:
  struct Params {
    real low_freq = 120.0_r, low_gain = 0.0_r;
    real mid_freq = 1000.0_r, mid_gain = 0.0_r, mid_q = 0.7_r;
    real high_freq = 6000.0_r, high_gain = 0.0_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    low_.Init(sample_rate, SvfMode::kLowShelf, p.low_freq, 0.7071_r);
    mid_.Init(sample_rate, SvfMode::kBell, p.mid_freq, p.mid_q);
    high_.Init(sample_rate, SvfMode::kHighShelf, p.high_freq, 0.7071_r);
    SetParams(p);
  }

  void SetParams(const Params& p) {
    low_.Set(p.low_freq, p.low_gain, 0.7071_r, true);
    mid_.Set(p.mid_freq, p.mid_gain, p.mid_q, true);
    high_.Set(p.high_freq, p.high_gain, 0.7071_r, true);
  }

  void Process(float* l, float* r, int from, int to) {
    for (int n = from; n < to; ++n) {
      real xl = l[n];
      real xr = r[n];
      if (!low_.Bypassed()) {
        xl = low_.Process(0, xl);
        xr = low_.Process(1, xr);
      }
      if (!mid_.Bypassed()) {
        xl = mid_.Process(0, xl);
        xr = mid_.Process(1, xr);
      }
      if (!high_.Bypassed()) {
        xl = high_.Process(0, xl);
        xr = high_.Process(1, xr);
      }
      l[n] = xl;
      r[n] = xr;
    }
  }

  void Reset() {
    low_.Reset();
    mid_.Reset();
    high_.Reset();
  }

 private:
  EqBand low_, mid_, high_;
};

}  // namespace bellows
