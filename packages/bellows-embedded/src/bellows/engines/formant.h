/* Transcription of src/engines/formant.ts.
 *
 * Source-filter vocal synth: a BLEP saw or pulse source with sine
 * vibrato, mixed with breath noise, through five parallel Svf bandpass
 * formant filters.
 *
 * Vowel tables give frequency, bandwidth, and level for the vowels
 * a e i o u of a bass voice. Values are the bass rows of the "Formant
 * Values" appendix of the Csound manual (the widely copied CLM/Csound
 * formant data). The vowel param 0..4 morphs continuously between
 * adjacent vowels: frequency interpolates in the log domain, bandwidth
 * and level linearly. Levels are stored in dB relative to the first
 * formant, exactly as the appendix prints them, and converted on the
 * control path.
 *
 * The Svf bandpass peaks at gain q, so each formant output is scaled by
 * level / q to land at its table level.
 *
 * The vibrato Lfo takes no rng: only the sample and hold shape draws,
 * and this one is a sine, so passing nullptr keeps the JS behaviour of
 * a forked stream that is never consumed.
 */
#pragma once
#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/core/prng.h"
#include "bellows/dsp/envelopes.h"
#include "bellows/dsp/filters.h"
#include "bellows/dsp/lfo.h"
#include "bellows/dsp/noise.h"
#include "bellows/dsp/oscillators.h"

namespace bellows {

inline constexpr int kFormantCount = 5;
inline constexpr int kFormantVowels = 5;

/* Bass a, e, i, o, u. Row per vowel, column per formant. */
inline constexpr real kFormantFreq[kFormantVowels][kFormantCount] = {
    {600.0_r, 1040.0_r, 2250.0_r, 2450.0_r, 2750.0_r},
    {400.0_r, 1620.0_r, 2400.0_r, 2800.0_r, 3100.0_r},
    {250.0_r, 1750.0_r, 2600.0_r, 3050.0_r, 3340.0_r},
    {400.0_r, 750.0_r, 2400.0_r, 2600.0_r, 2900.0_r},
    {350.0_r, 600.0_r, 2400.0_r, 2675.0_r, 2950.0_r},
};

/* Level in dB relative to the first formant. */
inline constexpr real kFormantDb[kFormantVowels][kFormantCount] = {
    {0.0_r, -7.0_r, -9.0_r, -9.0_r, -20.0_r},
    {0.0_r, -12.0_r, -9.0_r, -12.0_r, -18.0_r},
    {0.0_r, -30.0_r, -16.0_r, -22.0_r, -28.0_r},
    {0.0_r, -11.0_r, -21.0_r, -20.0_r, -40.0_r},
    {0.0_r, -20.0_r, -32.0_r, -28.0_r, -36.0_r},
};

inline constexpr real kFormantBw[kFormantVowels][kFormantCount] = {
    {60.0_r, 70.0_r, 110.0_r, 120.0_r, 130.0_r},
    {40.0_r, 80.0_r, 100.0_r, 120.0_r, 120.0_r},
    {60.0_r, 90.0_r, 100.0_r, 120.0_r, 120.0_r},
    {40.0_r, 80.0_r, 100.0_r, 120.0_r, 120.0_r},
    {40.0_r, 80.0_r, 100.0_r, 120.0_r, 120.0_r},
};

class Formant {
 public:
  struct Params {
    real vowel = 0.0_r;
    real breath = 0.1_r;
    real vibrato_rate = 5.0_r;
    real vibrato_depth = 0.25_r;
    real shape = 0.0_r;
    real level = 1.0_r;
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
    p_ = p;
    osc_.Init(sample_rate);
#if BELLOWS_BOUNDED_HIGH_FREQ
    osc_.SetHighFreq(BlepHighFreqFrom(p.bounded_high_freq));
#endif
    noise_.Init(sample_rate, NoiseColor::kWhite, rng);
    vibrato_.Init(sample_rate, nullptr);
    vibrato_.SetShape(LfoShape::kSine);
    env_.Init(sample_rate);
    env_.Set(0.02_r, 0.08_r, 0.85_r, 0.25_r);
    for (int k = 0; k < kFormantCount; ++k) {
      filters_[k].Init(sample_rate);
      filters_[k].SetMode(SvfMode::kBp);
    }
    UpdateFormants();
  }

  void SetParams(const Params& p) {
    p_ = p;
    if (live_) {
      osc_.SetShape(p_.shape < 0.5_r ? BlepShape::kSaw : BlepShape::kSquare);
      UpdateFormants();
    }
  }

  void NoteOn(real freq, real vel) {
    f0_ = Clamp(freq, 20.0_r, sr_ * 0.35_r);
    vel_ = Clamp(vel, 0.0_r, 1.0_r);
    live_ = true;
    osc_.SetShape(p_.shape < 0.5_r ? BlepShape::kSaw : BlepShape::kSquare);
    osc_.SetPulseWidth(0.3_r);
    osc_.Reset(0.0_r);
    vibrato_.Reset(0.0_r);
    vibrato_.SetFreq(p_.vibrato_rate);
    for (int k = 0; k < kFormantCount; ++k) filters_[k].Reset();
    env_.Reset();
    env_.Trigger();
    ctrl_ = 0;
    UpdateFormants();
  }

  void NoteOff() { env_.Release(); }

  void Process(float* l, float* r, int from, int to) {
    if (!live_) return;
    real breath = Clamp(p_.breath, 0.0_r, 1.0_r);
    real level = p_.level * vel_;
    real depth = p_.vibrato_depth;
    for (int i = from; i < to; ++i) {
      if (ctrl_ <= 0) {
        vibrato_.SetFreq(p_.vibrato_rate);
        ctrl_ = kCtrl;
      }
      --ctrl_;

      real vib = vibrato_.Process() * depth;
      osc_.SetFreq(f0_ * fm::SemisRatio(vib));
      real src = osc_.Process() * (1.0_r - breath) + noise_.Process() * breath;

      real y = 0.0_r;
      for (int k = 0; k < kFormantCount; ++k) y += filters_[k].Process(src) * scales_[k];

      real o = y * env_.Process() * level;
      l[i] += o;
      r[i] += o;
    }
    if (!env_.Active()) live_ = false;
  }

  bool Active() const { return live_; }

 private:
  /* Filter and vibrato depth refresh divider. */
  static constexpr int kCtrl = 32;

  /* Morph the five filters between the vowel tables adjacent to the
   * vowel param. */
  void UpdateFormants() {
    real v = Clamp(p_.vowel, 0.0_r, static_cast<real>(kFormantVowels - 1));
    int i0 = static_cast<int>(v);
    if (i0 > kFormantVowels - 2) i0 = kFormantVowels - 2;
    real frac = v - static_cast<real>(i0);
    for (int k = 0; k < kFormantCount; ++k) {
      real fa = kFormantFreq[i0][k];
      real fb = kFormantFreq[i0 + 1][k];
      real f = fa * fm::Pow(fb / fa, frac);
      real bw = kFormantBw[i0][k] + (kFormantBw[i0 + 1][k] - kFormantBw[i0][k]) * frac;
      real la = fm::DbToGain(kFormantDb[i0][k]);
      real lb = fm::DbToGain(kFormantDb[i0 + 1][k]);
      real lvl = la + (lb - la) * frac;
      real q = f / bw;
      if (q < 0.5_r) q = 0.5_r;
      filters_[k].Set(f, q);
      scales_[k] = lvl / q;
    }
  }

  real sr_ = 48000.0_r;
  Params p_;
  BlepOsc osc_;
  NoiseGen noise_;
  Lfo vibrato_;
  Adsr env_;
  Svf filters_[kFormantCount];
  float scales_[kFormantCount] = {};

  real f0_ = 220.0_r, vel_ = 1.0_r;
  bool live_ = false;
  int ctrl_ = 0;
};

}  // namespace bellows
