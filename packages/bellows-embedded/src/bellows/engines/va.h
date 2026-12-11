/* Transcription of src/engines/va.ts: two BLEP oscillators plus a square
 * sub, ladder or SVF lowpass with its own ADSR, amp ADSR, control-rate
 * drift walk. */
#pragma once
#include <math.h>
#include "bellows/core/prng.h"
#include "bellows/dsp/envelopes.h"
#include "bellows/dsp/filters.h"
#include "bellows/dsp/oscillators.h"
#include "bellows/core/fastmath.h"

namespace bellows {

class Va {
 public:
  struct Params {
    real shape = 0.0_r;
    real detune = 7.0_r;
    real sub = 0.0_r;
    real cutoff = 9000.0_r;
    real resonance = 0.2_r;
    real filter_type = 0.0_r;
    real env_amount = 0.0_r;
    real attack = 0.005_r, decay = 0.1_r, sustain = 0.8_r, release = 0.2_r;
    real f_attack = 0.003_r, f_decay = 0.15_r, f_sustain = 0.5_r, f_release = 0.2_r;
    real drift = 0.0_r;
    real pan = 0.0_r;
    real vel_level = 0.5_r;
    real vel_filter = 0.0_r;
#if BELLOWS_BOUNDED_HIGH_FREQ
    /* boundedHighFreq: not a param but a choice the JS reads from the params
     * record once, at construction (dsp/oscillators.ts). Nonzero turns on the
     * oscillators' bounded high frequency path; read at Init only. Only with
     * BELLOWS_BOUNDED_HIGH_FREQ (bellows/config.h). */
    real bounded_high_freq = 0.0_r;
#endif
  };

  void Init(real sample_rate, Rng* rng) {
    Params d;
    Init(sample_rate, rng, d);
  }

  void Init(real sample_rate, Rng* rng, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    rng_ = rng;
    p_ = p;
    osc1_.Init(sample_rate);
    osc2_.Init(sample_rate);
    sub_.Init(sample_rate);
#if BELLOWS_BOUNDED_HIGH_FREQ
    const BlepHighFreq hf = BlepHighFreqFrom(p.bounded_high_freq);
    osc1_.SetHighFreq(hf);
    osc2_.SetHighFreq(hf);
    sub_.SetHighFreq(hf);
#endif
    sub_.SetShape(BlepShape::kSquare);
    ladder_.Init(sample_rate);
    svf_.Init(sample_rate);
    svf_.SetMode(SvfMode::kLp);
    amp_env_.Init(sample_rate);
    filt_env_.Init(sample_rate);
    Apply();
  }

  void SetParams(const Params& p) { p_ = p; Apply(); }

  /* Retune a sounding voice without restarting it. UpdateControl derives
   * every oscillator frequency from freq_ on the next control tick, 16
   * samples away at most, so the new pitch lands there and no envelope,
   * filter state or oscillator phase is disturbed. That is what a pitch
   * wheel and a glide both need, and NoteOn was the only writer of freq_.
   * `!(freq > 0)` rather than `freq <= 0` so a NaN is rejected too: both
   * comparisons are false for NaN, and a NaN freq_ turns every sample from
   * here on into a NaN with no way back. */
  void SetFreq(real freq) {
    if (!(freq > 0.0_r)) return;
    freq_ = freq;
  }

  void NoteOn(real freq, real vel) {
    freq_ = freq;
    vel_ = vel;
    amp_vel_gain_ = 1.0_r - p_.vel_level * (1.0_r - vel);
    d1_ = d2_ = 0.0_r;
    osc1_.Reset(0.0_r);
    osc2_.Reset(rng_->Next());
    sub_.Reset(0.0_r);
    ladder_.Reset();
    svf_.Reset();
    amp_env_.Reset();
    amp_env_.Trigger();
    filt_env_.Reset();
    filt_env_.Trigger();
    ctrl_ = 0;
  }

  void NoteOff() {
    amp_env_.Release();
    filt_env_.Release();
  }

  void Process(float* l, float* r, int from, int to) {
    if (!amp_env_.Active()) return;
    bool use_ladder = p_.filter_type < 0.5_r;
    real sub = p_.sub;
    for (int i = from; i < to; ++i) {
      if (ctrl_ <= 0) {
        UpdateControl();
        ctrl_ = 16;
      }
      --ctrl_;
      filt_env_.Process();
      real y = (osc1_.Process() + osc2_.Process()) * 0.5_r + sub * sub_.Process();
      y = use_ladder ? ladder_.Process(y) : svf_.Process(y);
      y *= amp_env_.Process() * amp_vel_gain_;
      l[i] += y * gain_l_;
      r[i] += y * gain_r_;
    }
  }

  bool Active() const { return amp_env_.Active(); }

 private:
  static real CentsRatio(real c) { return fm::Pow(2.0_r, c / 1200.0_r); }

  void Apply() {
    int si = static_cast<int>(p_.shape + 0.5_r);
    if (si < 0) si = 0;
    if (si > 3) si = 3;
    BlepShape s = static_cast<BlepShape>(si);
    osc1_.SetShape(s);
    osc2_.SetShape(s);
    amp_env_.Set(p_.attack, p_.decay, p_.sustain, p_.release);
    filt_env_.Set(p_.f_attack, p_.f_decay, p_.f_sustain, p_.f_release);
    real pan = p_.pan < -1.0_r ? -1.0_r : (p_.pan > 1.0_r ? 1.0_r : p_.pan);
    real angle = ((pan + 1.0_r) * kPi) / 4.0_r;
    gain_l_ = fm::Cos(angle);
    gain_r_ = fm::Sin(angle);
  }

  void UpdateControl() {
    if (p_.drift > 0.0_r) {
      d1_ = d1_ * 0.999_r + (rng_->Next() - 0.5_r) * 0.05_r;
      d2_ = d2_ * 0.999_r + (rng_->Next() - 0.5_r) * 0.05_r;
    }
    real half = p_.detune * 0.5_r;
    real dc1 = d1_ * p_.drift * 15.0_r;
    real dc2 = d2_ * p_.drift * 15.0_r;
    osc1_.SetFreq(freq_ * CentsRatio(-half + dc1));
    osc2_.SetFreq(freq_ * CentsRatio(half + dc2));
    sub_.SetFreq(freq_ * 0.5_r);
    real oct = p_.env_amount * filt_env_.Level() + p_.vel_filter * vel_;
    /* clamp(cutoff * 2^oct, 20, 0.45 sr) as the JS's. An infinite velocity
     * makes oct NaN through velFilter * vel = 0 * Infinity; clamp() puts the
     * cutoff at 20 Hz, and the two ifs this replaced handed the NaN to the
     * filter, which ignores it and stays where it was. */
    real cut = Clamp(p_.cutoff * fm::Pow(2.0_r, oct), 20.0_r, sr_ * 0.45_r);
    if (p_.filter_type < 0.5_r) ladder_.Set(cut, p_.resonance);
    else svf_.Set(cut, 0.5_r + p_.resonance * 9.5_r);
  }

  real sr_ = 48000.0_r;
  Rng* rng_ = nullptr;
  Params p_;
  BlepOsc osc1_, osc2_, sub_;
  LadderFilter ladder_;
  Svf svf_;
  Adsr amp_env_, filt_env_;
  real freq_ = 440.0_r, vel_ = 1.0_r, amp_vel_gain_ = 1.0_r;
  real d1_ = 0.0_r, d2_ = 0.0_r;
  int ctrl_ = 0;
  real gain_l_ = 0.70710678_r, gain_r_ = 0.70710678_r;
};

}  // namespace bellows
