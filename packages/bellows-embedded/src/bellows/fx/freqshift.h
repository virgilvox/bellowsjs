/* Transcription of src/fx/freqshift.ts: FreqShift, a single sideband
 * frequency shifter.
 *
 * Each channel is split into a quadrature pair (dsp/hilbert.h) and
 * heterodyned with a quadrature oscillator: wet = i*cos(wt) + q*sin(wt).
 * That keeps one sideband and cancels the other, so a positive shift moves
 * every component up by the same number of Hz and a negative shift moves
 * it down, unlike ring modulation, which keeps both sidebands. Both
 * channels share one oscillator.
 *
 * No buffers and no template parameters: the same size at every rate. */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/hilbert.h"

namespace bellows {

class FreqShift {
 public:
  struct Params {
    /* Hz, negative shifts down; held inside 0.45 of the rate either way. */
    real shift = 0.0_r;
    real mix = 1.0_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    Reset();
    SetParams(p);
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.mix = Clamp(p_.mix, 0.0_r, 1.0_r);
    const real lim = 0.45_r * sr_;
    p_.shift = Clamp(p_.shift, -lim, lim);
    /* WrappedPhase: in the float build a fixed point counter (see
     * PhaseIncrement in config.h), where a downward shift is the same
     * increment subtracted and the unsigned wrap is the JS
     * phase - floor(phase); in the double build that JS itself. */
    phase_.SetIncrement(p_.shift / sr_);
  }

  void Process(float* l, float* r, int from, int to) {
    const real mix = p_.mix;
    const real dry = 1.0_r - mix;
    for (int i = from; i < to; ++i) {
      const real th = kTwoPi * phase_.Value();
      const real c = fm::Cos(th);
      const real s = fm::Sin(th);
      phase_.Advance();
      const real xl = l[i];
      const real xr = r[i];
      h_l_.Process(xl);
      h_r_.Process(xr);
      l[i] = dry * xl + mix * (h_l_.I() * c + h_l_.Q() * s);
      r[i] = dry * xr + mix * (h_r_.I() * c + h_r_.Q() * s);
    }
  }

  void Reset() {
    h_l_.Reset();
    h_r_.Reset();
    phase_.Reset();
  }

 private:
  Params p_;
  HilbertPair h_l_, h_r_;
  real sr_ = 48000.0_r;
  WrappedPhase phase_;
};

}  // namespace bellows
