/* Transcription of src/engines/drums.ts. Kick, Snare, Hat, Clap, Tom.
 *
 * Each is a standalone voice class with no base class and no virtuals,
 * so including this header and using only Kick leaves the other four
 * unreferenced and the linker drops them. Params are a plain struct, not
 * a string-keyed map. */
#pragma once
#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/core/prng.h"
#include "bellows/dsp/envelopes.h"
#include "bellows/dsp/filters.h"
#include "bellows/dsp/noise.h"
#include "bellows/dsp/oscillators.h"
#include "bellows/dsp/waveshaper.h"

namespace bellows {

class Kick {
 public:
  struct Params {
    real click_tune = 6.0_r;
    real pitch_decay = 0.05_r;
    real decay = 0.4_r;
    real drive = 2.0_r;
  };

  void Init(real sample_rate) { Params d; Init(sample_rate, d); }

  void Init(real sample_rate, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    p_ = p;
    amp_.Init(sample_rate);
    pitch_.Init(sample_rate);
    Apply();
  }

  void SetParams(const Params& p) { p_ = p; Apply(); }

  void NoteOn(real freq, real vel) {
    base_ = freq;
    vel_ = vel;
    phase_ = 0.0_r;
    Apply();
    amp_.Trigger();
    pitch_.Trigger();
  }

  void NoteOff() { amp_.SetTime(0.03_r); }

  void Process(float* l, float* r, int from, int to) {
    if (!Active()) return;
    real span = p_.click_tune - 1.0_r;
    for (int i = from; i < to; ++i) {
      real f = base_ * (1.0_r + span * pitch_.Process());
      phase_ += f / sr_;
      if (phase_ >= 1.0_r) phase_ -= 1.0_r;
      real y = TanhShape(fm::Sin(kTwoPi * phase_), p_.drive) * amp_.Process() * vel_;
      l[i] += y * kSqrtHalf;
      r[i] += y * kSqrtHalf;
    }
  }

  bool Active() const { return amp_.Level() > 1e-4_r; }

 private:
  void Apply() {
    amp_.SetTime(p_.decay);
    pitch_.SetTime(p_.pitch_decay);
  }
  real sr_ = 48000.0_r, base_ = 50.0_r, vel_ = 1.0_r, phase_ = 0.0_r;
  Params p_;
  ExpDecay amp_, pitch_;
};

class Snare {
 public:
  struct Params {
    real tone = 0.5_r;
    real decay = 0.18_r;
    real snap = 0.15_r;
#if BELLOWS_BOUNDED_HIGH_FREQ
    /* boundedHighFreq: not a param but a choice the JS reads from the params
     * record once, at construction (dsp/oscillators.ts). Nonzero turns on the
     * oscillators' bounded high frequency path; read at Init only. Only with
     * BELLOWS_BOUNDED_HIGH_FREQ (bellows/config.h). */
    real bounded_high_freq = 0.0_r;
#endif
  };

  void Init(real sample_rate, Rng* rng) { Params d; Init(sample_rate, rng, d); }

  void Init(real sample_rate, Rng* rng, const Params& p) {
    p_ = p;
    osc1_.Init(sample_rate);
#if BELLOWS_BOUNDED_HIGH_FREQ
    osc1_.SetHighFreq(BlepHighFreqFrom(p.bounded_high_freq));
#endif
    osc1_.SetShape(BlepShape::kTriangle);
    osc2_.Init(sample_rate);
#if BELLOWS_BOUNDED_HIGH_FREQ
    osc2_.SetHighFreq(BlepHighFreqFrom(p.bounded_high_freq));
#endif
    osc2_.SetShape(BlepShape::kTriangle);
    noise_.Init(sample_rate, NoiseColor::kWhite, rng);
    hp_.Init(sample_rate);
    hp_.SetMode(SvfMode::kHp);
    hp_.Set(1800.0_r, 0.7071_r);
    body_.Init(sample_rate);
    snap_.Init(sample_rate);
    Apply();
  }

  /* Live change, as setParam does in the JS: both decay times follow at once. */
  void SetParams(const Params& p) { p_ = p; Apply(); }

  void NoteOn(real freq, real vel) {
    vel_ = vel;
    osc1_.SetFreq(freq);
    osc2_.SetFreq(freq * 1.6_r);
    osc1_.Reset(0.0_r);
    osc2_.Reset(0.25_r);
    hp_.Reset();
    Apply();
    body_.Trigger();
    snap_.Trigger();
  }

  void NoteOff() {
    body_.SetTime(0.03_r);
    snap_.SetTime(0.03_r);
  }

  void Process(float* l, float* r, int from, int to) {
    if (!Active()) return;
    /* Equal-power crossfade between shell and noise, as in the JS. */
    real bg = fm::Cos((p_.tone * kPi) * 0.5_r) * vel_;
    real ng = fm::Sin((p_.tone * kPi) * 0.5_r) * vel_;
    for (int i = from; i < to; ++i) {
      real body = (osc1_.ProcessTriangle() + osc2_.ProcessTriangle()) * 0.5_r * body_.Process();
      real nz = hp_.Process(noise_.Process()) * snap_.Process();
      real y = body * bg + nz * ng;
      l[i] += y * kSqrtHalf;
      r[i] += y * kSqrtHalf;
    }
  }

  bool Active() const { return body_.Level() > 1e-4_r || snap_.Level() > 1e-4_r; }

 private:
  void Apply() {
    body_.SetTime(p_.decay);
    snap_.SetTime(p_.snap);
  }
  Params p_;
  real vel_ = 1.0_r;
  BlepOsc osc1_, osc2_;
  NoiseGen noise_;
  Svf hp_;
  ExpDecay body_, snap_;
};

class Hat {
 public:
  struct Params {
    real decay = 0.08_r;
    real tone = 1.0_r;
#if BELLOWS_BOUNDED_HIGH_FREQ
    /* boundedHighFreq: not a param but a choice the JS reads from the params
     * record once, at construction (dsp/oscillators.ts). Nonzero turns on the
     * oscillators' bounded high frequency path; read at Init only. Only with
     * BELLOWS_BOUNDED_HIGH_FREQ (bellows/config.h). */
    real bounded_high_freq = 0.0_r;
#endif
  };

  void Init(real sample_rate) { Params d; Init(sample_rate, d); }

  void Init(real sample_rate, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    p_ = p;
    for (int i = 0; i < 6; ++i) {
      oscs_[i].Init(sample_rate);
#if BELLOWS_BOUNDED_HIGH_FREQ
      oscs_[i].SetHighFreq(BlepHighFreqFrom(p.bounded_high_freq));
#endif
      oscs_[i].SetShape(BlepShape::kSquare);
    }
    hp_.Init(sample_rate);
    hp_.SetMode(SvfMode::kHp);
    amp_.Init(sample_rate);
    Apply();
  }

  /* Live change, as setParam does in the JS: decay and the highpass follow at once. */
  void SetParams(const Params& p) { p_ = p; Apply(); }

  void NoteOn(real freq, real vel) {
    vel_ = vel;
    for (int i = 0; i < 6; ++i) {
      oscs_[i].SetFreq(freq * kRatios[i]);
      oscs_[i].Reset(0.0_r);
    }
    hp_.Reset();
    Apply();
    amp_.Trigger();
  }

  void NoteOff() { amp_.SetTime(0.03_r); }

  void Process(float* l, float* r, int from, int to) {
    if (!Active()) return;
    for (int i = from; i < to; ++i) {
      real m = 0.0_r;
      for (int o = 0; o < 6; ++o) m += oscs_[o].ProcessSquare();
      real y = hp_.Process(m / 6.0_r) * amp_.Process() * vel_;
      l[i] += y * kSqrtHalf;
      r[i] += y * kSqrtHalf;
    }
  }

  bool Active() const { return amp_.Level() > 1e-4_r; }

 private:
  static constexpr real kRatios[6] = {1.0_r, 1.4831_r, 1.8004_r, 2.5459_r, 2.6303_r, 3.8971_r};
  void Apply() {
    amp_.SetTime(p_.decay);
    real cut = 7000.0_r * p_.tone;
    real lim = sr_ * 0.45_r;
    hp_.Set(cut < lim ? cut : lim, 0.7071_r);
  }
  real sr_ = 48000.0_r, vel_ = 1.0_r;
  Params p_;
  BlepOsc oscs_[6];
  Svf hp_;
  ExpDecay amp_;
};

/*
 * Three bursts of bandpassed white noise, spread apart in time. The first
 * two decay in 6 ms and the third carries the decay param's tail. tone is
 * the bandpass center when played at 220 Hz and tracks the note from there.
 *
 * The burst time is latched at NoteOn and moved forward from the current
 * count on each retrigger, as in the JS, so changing spread mid-burst can
 * never put the target behind the counter and strand the voice active.
 * decay is read when the third burst fires, so a change after that point
 * waits for the next note, which is also what the JS does.
 */
class Clap {
 public:
  struct Params {
    real decay = 0.25_r;
    real spread = 0.012_r;
    real tone = 1200.0_r;
  };

  void Init(real sample_rate, Rng* rng) { Params d; Init(sample_rate, rng, d); }

  void Init(real sample_rate, Rng* rng, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    p_ = p;
    noise_.Init(sr_, NoiseColor::kWhite, rng);
    bp_.Init(sr_);
    bp_.SetMode(SvfMode::kBp);
    env_.Init(sr_);
    Apply();
  }

  /* Live change, as setParam does in the JS: the bandpass follows at once. */
  void SetParams(const Params& p) { p_ = p; Apply(); }

  void NoteOn(real freq, real vel) {
    base_ = freq;
    vel_ = vel;
    t_ = 0;
    bp_.Reset();
    Apply();
    env_.SetTime(kBurstTime);
    env_.Trigger();
    burst_ = 1;
    next_burst_ = SpreadSamples();
  }

  void NoteOff() { env_.SetTime(0.03_r); }

  void Process(float* l, float* r, int from, int to) {
    if (!Active()) return;
    for (int i = from; i < to; ++i) {
      if (burst_ > 0 && burst_ < 3 && t_ >= next_burst_) {
        /* Retrigger; the third burst carries the long tail. */
        env_.SetTime(burst_ == 2 ? p_.decay : kBurstTime);
        env_.Trigger();
        ++burst_;
        next_burst_ = t_ + SpreadSamples();
      }
      ++t_;
      real y = bp_.Process(noise_.Process()) * env_.Process() * vel_;
      l[i] += y * kSqrtHalf;
      r[i] += y * kSqrtHalf;
    }
  }

  bool Active() const { return env_.Level() > 1e-4_r || (burst_ > 0 && burst_ < 3); }

 private:
  /* Decay of the first two bursts, seconds. */
  static constexpr real kBurstTime = 0.006_r;

  /* Math.min(f, lim), which passes a NaN on: Svf::Set then ignores the
   * call, as the JS's set does, and the bandpass keeps its last tuning. The
   * ternary this replaced turned a NaN note into a bandpass at lim. */
  void Apply() {
    real f = p_.tone * (base_ / 220.0_r);
    real lim = sr_ * 0.45_r;
    bp_.Set(f < lim || f != f ? f : lim, 2.0_r);
  }

  /* Math.max(1, Math.round(spread * sampleRate)). The low test is negated
   * so a NaN takes it, and the ceiling keeps the cast defined. */
  int32_t SpreadSamples() const {
    real s = p_.spread * sr_ + 0.5_r;
    if (!(s >= 1.0_r)) return 1;
    return s > 1.0e9_r ? 1000000000 : static_cast<int32_t>(s);
  }

  real sr_ = 48000.0_r, base_ = 220.0_r, vel_ = 1.0_r;
  Params p_;
  NoiseGen noise_;
  Svf bp_;
  ExpDecay env_;
  int32_t t_ = 0, next_burst_ = 0;
  int burst_ = 0;
};

/*
 * A sine whose pitch starts 2.5 times the note and sweeps down to it, plus
 * a 20 ms burst of lowpassed noise for the stick. noise sets the level of
 * that burst.
 */
class Tom {
 public:
  struct Params {
    real decay = 0.35_r;
    real sweep = 0.08_r;
    real noise = 0.15_r;
  };

  void Init(real sample_rate, Rng* rng) { Params d; Init(sample_rate, rng, d); }

  void Init(real sample_rate, Rng* rng, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    p_ = p;
    noise_.Init(sr_, NoiseColor::kWhite, rng);
    lp_.Init(sr_);
    lp_.SetMode(SvfMode::kLp);
    lp_.Set(3000.0_r, 0.7071_r);
    amp_.Init(sr_);
    pitch_.Init(sr_);
    noise_env_.Init(sr_);
    noise_env_.SetTime(kNoiseTime);
    Apply();
  }

  /* Live change, as setParam does in the JS: both decay times follow at once. */
  void SetParams(const Params& p) { p_ = p; Apply(); }

  void NoteOn(real freq, real vel) {
    base_ = freq;
    vel_ = vel;
    phase_.Set(0.0_r);
    lp_.Reset();
    Apply();
    noise_env_.SetTime(kNoiseTime);
    amp_.Trigger();
    pitch_.Trigger();
    noise_env_.Trigger();
  }

  void NoteOff() {
    amp_.SetTime(0.03_r);
    noise_env_.SetTime(0.03_r);
  }

  void Process(float* l, float* r, int from, int to) {
    if (!Active()) return;
    const real nz_level = p_.noise;
    for (int i = from; i < to; ++i) {
      real f = base_ * (1.0_r + kSweepSpan * pitch_.Process());
      /* Advance, then read, in the JS order. */
      phase_.Advance(f / sr_);
      real body = fm::Sin(kTwoPi * phase_.Value()) * amp_.Process();
      real nz = lp_.Process(noise_.Process()) * noise_env_.Process() * nz_level;
      real y = (body + nz) * vel_;
      l[i] += y * kSqrtHalf;
      r[i] += y * kSqrtHalf;
    }
  }

  bool Active() const { return amp_.Level() > 1e-4_r || noise_env_.Level() > 1e-4_r; }

 private:
  /* The pitch starts this far above the note, as a multiplier minus 1. */
  static constexpr real kSweepSpan = 1.5_r;
  static constexpr real kNoiseTime = 0.02_r;

  void Apply() {
    amp_.SetTime(p_.decay);
    pitch_.SetTime(p_.sweep);
  }

  real sr_ = 48000.0_r, base_ = 100.0_r, vel_ = 1.0_r;
  /* Fixed point, as config.h argues for any accumulated cycle position.
   * Against the JS it measures the same as Kick's float accumulator,
   * because the float pitch envelope dominates either way; it is here so
   * a long tail does not drift. */
  SweptPhase phase_;
  Params p_;
  NoiseGen noise_;
  Svf lp_;
  ExpDecay amp_, pitch_, noise_env_;
};

}  // namespace bellows
