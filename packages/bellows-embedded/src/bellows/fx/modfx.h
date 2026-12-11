/* Transcription of src/fx/modfx.ts: Chorus, Flanger, Phaser, Tremolo,
 * AutoPan, RingMod.
 *
 * All are stereo in-place effects. Sweep positions come from Lfo
 * instances offset in phase for stereo width; the delay based ones read a
 * DelayLine with cubic interpolation.
 *
 * Six independent classes, no base class, no virtuals, no registry. The
 * two that need delay memory take their sample rate as a template
 * parameter so the line is sized at compile time and the caller pays for
 * the one they use: Phaser, Tremolo, AutoPan and RingMod carry no buffers
 * at all. The frequency shifter is in fx/freqshift.h.
 */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/core/prng.h"
#include "bellows/dsp/delayline.h"
#include "bellows/dsp/lfo.h"

namespace bellows {

namespace detail {

/* The ring modulator's carrier. This is SineOsc from dsp/oscillators.h in
 * all but name, and it is repeated here on purpose: that header also
 * declares BlepOsc, which pulls in the 16 KB of BLEP residual tables, and
 * nothing in this file wants them. Six lines beats making every sketch
 * that only uses a tremolo carry that include. It also goes through
 * fm::Sin, so the whole file honours one math switch. */
class SineCarrier {
 public:
  void Init(real sample_rate) { sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE)); }
  /* Fixed point phase for the same reason Lfo uses it: see the note on
   * PhaseIncrement in config.h. The carrier runs at audio rate here, so a
   * drifting accumulator costs more than it does on a control rate Lfo. */
  void SetFreq(real hz) { phase_.SetIncrement(Clamp(hz / sr_, 0.0_r, 0.5_r)); }
  void Reset(real phase = 0.0_r) { phase_.Set(phase); }
  inline real Process() {
    const real y = fm::Sin(kTwoPi * phase_.Value());
    phase_.Advance();
    return y;
  }

 private:
  real sr_ = 48000.0_r;
  CyclePhase phase_;
};

}  // namespace detail

/* ------------------------------------------------------------------ */
/* Chorus                                                              */
/* ------------------------------------------------------------------ */

inline constexpr int kChorusTaps = 3;
/* Tap centers sit inside the 5..30 ms window with 5 ms of sweep room
 * each way, which is what sets the 31 ms line length. */
inline constexpr real kChorusCenterMs[kChorusTaps] = {10.0_r, 17.5_r, 25.0_r};
inline constexpr real kChorusModMs = 5.0_r;

/*
 * Three modulated delay taps per channel, averaged. Each tap has its own
 * sine Lfo; taps are spread a third of a cycle apart and the right
 * channel runs a quarter cycle (90 degrees) ahead of the left for stereo
 * width.
 */
template <int kSampleRate = BELLOWS_SAMPLE_RATE>
class Chorus {
 public:
  static constexpr uint32_t kLineSamples = (31u * kSampleRate + 999u) / 1000u;

  struct Params {
    real rate = 0.5_r;
    real depth = 0.5_r;
    real mix = 0.5_r;
    real feedback = 0.0_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    line_l_.Init();
    line_r_.Init();
    mod_scale_ = kChorusModMs * 0.001_r * sample_rate;
    for (int t = 0; t < kChorusTaps; ++t) {
      centers_[t] = kChorusCenterMs[t] * 0.001_r * sample_rate;
      lfo_l_[t].Init(sample_rate);
      lfo_r_[t].Init(sample_rate);
      lfo_l_[t].Reset(static_cast<real>(t) / kChorusTaps);
      lfo_r_[t].Reset(static_cast<real>(t) / kChorusTaps + 0.25_r);
    }
    SetParams(p);
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.depth = Clamp(p_.depth, 0.0_r, 1.0_r);
    p_.mix = Clamp(p_.mix, 0.0_r, 1.0_r);
    p_.feedback = Clamp(p_.feedback, 0.0_r, 0.5_r);
    const real hz = Clamp(p_.rate, 0.0_r, 20.0_r);
    for (int t = 0; t < kChorusTaps; ++t) {
      lfo_l_[t].SetFreq(hz);
      lfo_r_[t].SetFreq(hz);
    }
    mod_amp_ = p_.depth * mod_scale_;
  }

  void Process(float* l, float* r, int from, int to) {
    const real dry = 1.0_r - p_.mix;
    const real wet = p_.mix / kChorusTaps;
    const real fb = p_.feedback;
    for (int i = from; i < to; ++i) {
      const real xl = l[i];
      const real xr = r[i];
      line_l_.Write(xl + fb * fb_l_);
      line_r_.Write(xr + fb * fb_r_);
      real wl = 0.0_r;
      real wr = 0.0_r;
      for (int t = 0; t < kChorusTaps; ++t) {
        wl += line_l_.ReadCubic(centers_[t] + mod_amp_ * lfo_l_[t].Process());
        wr += line_r_.ReadCubic(centers_[t] + mod_amp_ * lfo_r_[t].Process());
      }
      fb_l_ = wl / kChorusTaps;
      fb_r_ = wr / kChorusTaps;
      l[i] = dry * xl + wet * wl;
      r[i] = dry * xr + wet * wr;
    }
  }

  void Reset() {
    line_l_.Clear();
    line_r_.Clear();
    fb_l_ = 0.0_r;
    fb_r_ = 0.0_r;
    for (int t = 0; t < kChorusTaps; ++t) {
      lfo_l_[t].Reset(static_cast<real>(t) / kChorusTaps);
      lfo_r_[t].Reset(static_cast<real>(t) / kChorusTaps + 0.25_r);
    }
  }

 private:
  Params p_;
  DelayLine<kLineSamples> line_l_, line_r_;
  Lfo lfo_l_[kChorusTaps], lfo_r_[kChorusTaps];
  real centers_[kChorusTaps] = {};
  /* Sweep amplitude in samples at depth 1. */
  real mod_scale_ = 0.0_r, mod_amp_ = 0.0_r;
  real fb_l_ = 0.0_r, fb_r_ = 0.0_r;
};

/* ------------------------------------------------------------------ */
/* Flanger                                                             */
/* ------------------------------------------------------------------ */

inline constexpr real kFlangerMinMs = 0.5_r;
inline constexpr real kFlangerMaxMs = 10.0_r;

/*
 * Single short modulated delay per channel with feedback. One shared Lfo
 * sweeps both channels. manual places the center delay inside the
 * 0.5..10 ms window, depth scales the sweep, and the swept delay is
 * clamped back into the window.
 */
template <int kSampleRate = BELLOWS_SAMPLE_RATE>
class Flanger {
 public:
  static constexpr uint32_t kLineSamples = (11u * kSampleRate + 999u) / 1000u;

  struct Params {
    real rate = 0.25_r;
    real depth = 0.7_r;
    real manual = 0.25_r;
    real feedback = 0.4_r;
    real mix = 0.5_r;
    bool invert = false;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    line_l_.Init();
    line_r_.Init();
    lfo_.Init(sample_rate);
    ms_to_samples_ = 0.001_r * sample_rate;
    min_s_ = kFlangerMinMs * ms_to_samples_;
    max_s_ = kFlangerMaxMs * ms_to_samples_;
    lfo_.Reset();
    SetParams(p);
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.depth = Clamp(p_.depth, 0.0_r, 1.0_r);
    p_.manual = Clamp(p_.manual, 0.0_r, 1.0_r);
    p_.feedback = Clamp(p_.feedback, 0.0_r, 0.9_r);
    p_.mix = Clamp(p_.mix, 0.0_r, 1.0_r);
    lfo_.SetFreq(Clamp(p_.rate, 0.0_r, 20.0_r));
    amp_s_ = p_.depth * 0.5_r * (kFlangerMaxMs - kFlangerMinMs) * ms_to_samples_;
    center_s_ =
        (kFlangerMinMs + p_.manual * (kFlangerMaxMs - kFlangerMinMs)) * ms_to_samples_;
  }

  void Process(float* l, float* r, int from, int to) {
    const real dry = 1.0_r - p_.mix;
    const real sign = p_.invert ? -p_.mix : p_.mix;
    const real fb = p_.feedback;
    for (int i = from; i < to; ++i) {
      real d = center_s_ + amp_s_ * lfo_.Process();
      d = Clamp(d, min_s_, max_s_);
      const real xl = l[i];
      const real xr = r[i];
      line_l_.Write(xl + fb * fb_l_);
      line_r_.Write(xr + fb * fb_r_);
      const real yl = line_l_.ReadCubic(d);
      const real yr = line_r_.ReadCubic(d);
      fb_l_ = yl;
      fb_r_ = yr;
      l[i] = dry * xl + sign * yl;
      r[i] = dry * xr + sign * yr;
    }
  }

  void Reset() {
    line_l_.Clear();
    line_r_.Clear();
    fb_l_ = 0.0_r;
    fb_r_ = 0.0_r;
    lfo_.Reset();
  }

 private:
  Params p_;
  DelayLine<kLineSamples> line_l_, line_r_;
  Lfo lfo_;
  real ms_to_samples_ = 48.0_r, min_s_ = 24.0_r, max_s_ = 480.0_r;
  real center_s_ = 24.0_r, amp_s_ = 0.0_r;
  real fb_l_ = 0.0_r, fb_r_ = 0.0_r;
};

/* ------------------------------------------------------------------ */
/* Phaser                                                              */
/* ------------------------------------------------------------------ */

inline constexpr int kPhaserMaxPairs = 8;

/*
 * Cascade of first-order allpass pairs. The stages param counts pairs
 * (4..8, rounded); each pair contributes one notch when wet and dry are
 * mixed. All sections share one coefficient derived from an Lfo-swept
 * center frequency moving exponentially between freqlo and freqhi. The
 * right channel Lfo runs spread cycles ahead of the left.
 *
 * The JS resets the two Lfos whenever spread is set and clears the allpass
 * state whenever the rounded stages count changes. SetParams takes the
 * whole struct, so it does the first when spread differs from the value
 * it had and the second when the count differs, which is what a control
 * moving produces either way (see Tremolo's phase for the same choice).
 */
class Phaser {
 public:
  struct Params {
    real rate = 0.3_r;
    real freqlo = 300.0_r;
    real freqhi = 3000.0_r;
    real feedback = 0.3_r;
    real stages = 6.0_r;
    real spread = 0.25_r;
    real mix = 0.5_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    max_f_ = 0.49_r * sr_;
    lfo_l_.Init(sr_);
    lfo_r_.Init(sr_);
    pairs_ = 6;
    SetParams(p);
    /* Unconditional, so a re-initialised object starts from silence and a
     * known phase however SetParams decided about its guards. */
    Reset();
  }

  void SetParams(const Params& p) {
    const real old_spread = p_.spread;
    p_ = p;
    p_.feedback = Clamp(p_.feedback, 0.0_r, 0.9_r);
    p_.spread = Clamp(p_.spread, 0.0_r, 1.0_r);
    p_.mix = Clamp(p_.mix, 0.0_r, 1.0_r);
    const real hz = Clamp(p_.rate, 0.0_r, 20.0_r);
    lfo_l_.SetFreq(hz);
    lfo_r_.SetFreq(hz);
    freq_lo_ = Clamp(p_.freqlo, 10.0_r, max_f_);
    const real hi_set = Clamp(p_.freqhi, 10.0_r, max_f_);
    const real hi = hi_set > freq_lo_ * 1.01_r ? hi_set : freq_lo_ * 1.01_r;
    log_ratio_ = fm::Log(hi / freq_lo_);
    /* Math.round, then clamp to 4..8. Clamping first gives the same count
     * and keeps a NaN out of the cast. */
    const int pairs =
        static_cast<int>(Clamp(p_.stages, 4.0_r, static_cast<real>(kPhaserMaxPairs)) + 0.5_r);
    if (pairs != pairs_) {
      pairs_ = pairs;
      ClearAllpass();
    }
    if (p_.spread != old_spread) Resync();
  }

  /* What the JS does on every spread write, changed or not: both Lfos back to their start, the
   * right one spread cycles ahead. A host that sets params one at a time calls this on a spread
   * write; SetParams alone, given a whole struct, only does it when spread changed. */
  void Resync() {
    lfo_l_.Reset(0.0_r);
    lfo_r_.Reset(p_.spread);
  }

  void Process(float* l, float* r, int from, int to) {
    const real mix = p_.mix;
    const real dry = 1.0_r - mix;
    for (int i = from; i < to; ++i) {
      const real xl = l[i];
      const real xr = r[i];
      const real yl = Tick(xl, lfo_l_.Process(), x1_l_, y1_l_, fb_l_);
      const real yr = Tick(xr, lfo_r_.Process(), x1_r_, y1_r_, fb_r_);
      fb_l_ = yl;
      fb_r_ = yr;
      l[i] = dry * xl + mix * yl;
      r[i] = dry * xr + mix * yr;
    }
  }

  void Reset() {
    ClearAllpass();
    fb_l_ = 0.0_r;
    fb_r_ = 0.0_r;
    lfo_l_.Reset(0.0_r);
    lfo_r_.Reset(p_.spread);
  }

 private:
  /* One sample through one channel's allpass chain. */
  inline real Tick(real x, real lfo, real* x1, real* y1, real fb_prev) {
    const real u = 0.5_r * (lfo + 1.0_r);
    real f = freq_lo_ * fm::Exp(log_ratio_ * u);
    if (f > max_f_) f = max_f_;
    const real t = fm::Tan((kPi * f) / sr_);
    const real a = (t - 1.0_r) / (t + 1.0_r);
    real v = x + p_.feedback * fb_prev;
    const int n = pairs_ * 2;
    for (int s = 0; s < n; ++s) {
      const real y = a * v + x1[s] - a * y1[s];
      x1[s] = v;
      y1[s] = y;
      v = y;
    }
    return v;
  }

  void ClearAllpass() {
    for (int s = 0; s < kPhaserMaxPairs * 2; ++s) {
      x1_l_[s] = 0.0_r;
      y1_l_[s] = 0.0_r;
      x1_r_[s] = 0.0_r;
      y1_r_[s] = 0.0_r;
    }
  }

  Params p_;
  Lfo lfo_l_, lfo_r_;
  real sr_ = 48000.0_r, max_f_ = 23520.0_r;
  real freq_lo_ = 300.0_r, log_ratio_ = 2.30258509_r;
  int pairs_ = 6;
  real x1_l_[kPhaserMaxPairs * 2] = {}, y1_l_[kPhaserMaxPairs * 2] = {};
  real x1_r_[kPhaserMaxPairs * 2] = {}, y1_r_[kPhaserMaxPairs * 2] = {};
  real fb_l_ = 0.0_r, fb_r_ = 0.0_r;
};

/* ------------------------------------------------------------------ */
/* Tremolo                                                             */
/* ------------------------------------------------------------------ */

/*
 * Lfo on amplitude. Gain stays at 1 when the Lfo is at its peak and dips
 * to 1 - depth at the trough. phase offsets the right channel Lfo in
 * cycles (0.5 gives anti-phase stereo tremolo). Pass an Rng to put the
 * sample and hold shape in a stream you can fork and follow; leave it out
 * and each Lfo owns an 'lfo/sh' stream, which is what the JS does.
 */
class Tremolo {
 public:
  struct Params {
    real rate = 4.0_r;
    real depth = 0.8_r;
    LfoShape shape = LfoShape::kSine;
    real phase = 0.0_r;
  };

  void Init(real sample_rate, Rng* rng = nullptr) {
    Params d;
    Init(sample_rate, d, rng);
  }

  void Init(real sample_rate, const Params& p, Rng* rng = nullptr) {
    lfo_l_.Init(sample_rate, rng);
    lfo_r_.Init(sample_rate, rng);
    SetParams(p);
    /* Unconditional, so re-initialising a used object starts from a known
     * phase however SetParams decided about the guard below. */
    Reset();
  }

  void SetParams(const Params& p) {
    const real old_phase = p_.phase;
    p_ = p;
    p_.depth = Clamp(p_.depth, 0.0_r, 1.0_r);
    p_.phase = Clamp(p_.phase, 0.0_r, 1.0_r);
    const real hz = Clamp(p_.rate, 0.0_r, 100.0_r);
    lfo_l_.SetFreq(hz);
    lfo_r_.SetFreq(hz);
    lfo_l_.SetShape(p_.shape);
    lfo_r_.SetShape(p_.shape);
    /* Only a phase change realigns the two Lfos, matching the JS where
     * the reset lives in the phase branch of setParam. */
    if (p_.phase != old_phase) {
      lfo_l_.Reset(0.0_r);
      lfo_r_.Reset(p_.phase);
    }
  }

  void Process(float* l, float* r, int from, int to) {
    const real half = 0.5_r * p_.depth;
    for (int i = from; i < to; ++i) {
      l[i] *= 1.0_r - half * (1.0_r - lfo_l_.Process());
      r[i] *= 1.0_r - half * (1.0_r - lfo_r_.Process());
    }
  }

  void Reset() { Resync(); }

  /* What the JS does on every phase write, changed or not: both Lfos back to their start, the
   * right one at the phase offset. SetParams sees only a change of value, so a host that passes
   * every write (bellows-wasm) calls this on a phase write itself. */
  void Resync() {
    lfo_l_.Reset(0.0_r);
    lfo_r_.Reset(p_.phase);
  }

 private:
  Params p_;
  Lfo lfo_l_, lfo_r_;
};

/* ------------------------------------------------------------------ */
/* AutoPan                                                             */
/* ------------------------------------------------------------------ */

/*
 * Equal-power pan swept by one Lfo. Left gain cos(theta), right gain
 * sin(theta) with theta in [0, pi/2], so total power is constant and the
 * center position sits 3 dB down per channel.
 */
class AutoPan {
 public:
  struct Params {
    real rate = 1.0_r;
    real depth = 1.0_r;
    LfoShape shape = LfoShape::kSine;
  };

  void Init(real sample_rate, Rng* rng = nullptr) {
    Params d;
    Init(sample_rate, d, rng);
  }

  void Init(real sample_rate, const Params& p, Rng* rng = nullptr) {
    lfo_.Init(sample_rate, rng);
    lfo_.Reset();
    SetParams(p);
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.depth = Clamp(p_.depth, 0.0_r, 1.0_r);
    lfo_.SetFreq(Clamp(p_.rate, 0.0_r, 100.0_r));
    lfo_.SetShape(p_.shape);
  }

  void Process(float* l, float* r, int from, int to) {
    const real quarter_pi = 0.25_r * kPi;
    for (int i = from; i < to; ++i) {
      const real theta = (p_.depth * lfo_.Process() + 1.0_r) * quarter_pi;
      l[i] *= fm::Cos(theta);
      r[i] *= fm::Sin(theta);
    }
  }

  void Reset() { lfo_.Reset(); }

 private:
  Params p_;
  Lfo lfo_;
};

/* ------------------------------------------------------------------ */
/* Ring modulator                                                      */
/* ------------------------------------------------------------------ */

/* Input times a sine carrier. Both channels share one carrier. */
class RingMod {
 public:
  struct Params {
    real freq = 440.0_r;
    real mix = 1.0_r;
  };

  void Init(real sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(real sample_rate, const Params& p) {
    carrier_.Init(sample_rate);
    carrier_.Reset();
    SetParams(p);
  }

  void SetParams(const Params& p) {
    p_ = p;
    p_.mix = Clamp(p_.mix, 0.0_r, 1.0_r);
    carrier_.SetFreq(Clamp(p_.freq, 0.0_r, 20000.0_r));
  }

  void Process(float* l, float* r, int from, int to) {
    const real mix = p_.mix;
    const real dry = 1.0_r - mix;
    for (int i = from; i < to; ++i) {
      const real c = carrier_.Process();
      l[i] = dry * l[i] + mix * l[i] * c;
      r[i] = dry * r[i] + mix * r[i] * c;
    }
  }

  void Reset() { carrier_.Reset(); }

 private:
  Params p_;
  detail::SineCarrier carrier_;
};

}  // namespace bellows
