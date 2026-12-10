/* Transcription of the TubeVoice half of src/engines/waveguide.ts.
 *
 * Cylindrical bore after the STK clarinet: a half period delay line, a
 * two point average reflection filter with gain -0.95 (inverting, which
 * is the open end), and a memoryless reed table
 * clamp(0.7 - 0.3 * pressure_diff, -1, 1) driven by breath pressure plus
 * rng noise. The bore length subtracts 1.5 samples from the half period:
 * one sample of write-to-read latency and the half sample of group delay
 * the two point average adds. It sounds while the gate is held and
 * releases on NoteOff.
 *
 * True legato: Glide(hz) on an active voice moves the sounding
 * fundamental to hz over the glide time, equal cents per second,
 * retuning the bore once per block rather than per sample (the bore
 * delay only has to be right at audio rates, and a pow per sample buys
 * nothing). The breath envelope keeps running, so the transition never
 * re-attacks; only a small legato_scratch noise cue, scaled by the
 * interval and decaying over 30 ms, marks the move. The JS reaches this
 * through setParam('freq', hz); a named method is clearer and costs no
 * string compare.
 *
 * The bore is the only large allocation, so the class is templated on
 * the lowest note it must reach, the same way Pluck is. Tube<> at 20 Hz
 * is 8 KB of delay line; Tube<80> is 2 KB. The caller pays for the range
 * they actually play.
 */
#pragma once
#include <math.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/core/prng.h"
#include "bellows/dsp/delayline.h"
#include "bellows/dsp/envelopes.h"
#include "bellows/dsp/noise.h"

namespace bellows {

template <int kMinFreqHz = 20, int kSampleRate = BELLOWS_SAMPLE_RATE>
class Tube {
 public:
  /* Half period at the lowest note, plus room for the read offset. */
  static constexpr uint32_t kMaxSamples = kSampleRate / (2 * kMinFreqHz) + 5;

  struct Params {
    real breath = 0.85_r;
    real noise = 0.1_r;
    real level = 0.7_r;
    /* Legato params, same contract as the string engine. */
    real glide = 0.03_r;
    real legato_scratch = 0.15_r;
  };

  void Init(real sample_rate, Rng* rng) {
    Params d;
    Init(sample_rate, rng, d);
  }

  void Init(real sample_rate, Rng* rng, const Params& p) {
    /* Same guard Pluck::Init carries, and for the same reason: a rate that
     * is not finite and positive reaches every coefficient below and comes
     * back out as NaN audio on the mix bus. An SDK query that failed is how
     * a caller gets here. Falls back to the rate this instance was sized
     * for. */
    sr_ = (sample_rate > 0.0_r && isfinite(sample_rate)) ? sample_rate
                                                        : static_cast<real>(kSampleRate);
    p_ = p;
    delay_.Init();
    /* Everything below takes sr_, never the raw argument: guarding the member
     * and then seeding the coefficients from the unguarded parameter leaves
     * exactly the fault the guard was added for. */
    noise_.Init(sr_, NoiseColor::kWhite, rng);
    env_.Init(sr_);
    env_.Set(0.02_r, 0.03_r, 1.0_r, 0.12_r);
    track_coef_ = fm::Exp(-1.0_r / (kTrackTau * sr_));
    /* 30 ms one shot cue for the legato transition, like the string bite */
    scratch_coef_ = fm::Exp(-1.0_r / (0.03_r * sr_));
  }

  void SetParams(const Params& p) { p_ = p; }

  void NoteOn(real freq, real vel) {
    real f = Clamp(freq, static_cast<real>(kMinFreqHz), sr_ / 12.0_r);
    freq_ = f;
    vel_ = Clamp(vel, 0.0_r, 1.0_r);
    delay_.Clear();
    pr_z_ = 0.0_r;
    env_.Reset();
    env_.Trigger();
    read_delay_ = BoreDelay(f);
    /* a fresh note owns its pitch: cancel any legato glide in flight */
    glide_left_ = 0;
    scratch_env_ = 0.0_r;
    live_ = true;
    tracker_ = 0.01_r;
  }

  void NoteOff() { env_.Release(); }

  /* True legato. Glides the sounding bore to target_hz over the glide
   * time. Ignored on an inactive voice: an idle tube has no pitch to
   * move, so the caller wants NoteOn instead. */
  void Glide(real target_hz) {
    if (!live_) return;
    real target = Clamp(target_hz, static_cast<real>(kMinFreqHz), sr_ / 12.0_r);
    real semis = 12.0_r * fm::Log2(target / freq_);
    if (semis < 0.0_r) semis = -semis;
    scratch_level_ = (semis < kLegatoScratchSemis ? semis : kLegatoScratchSemis) / kLegatoScratchSemis;
    scratch_env_ = 1.0_r;
    int dur = static_cast<int>(Clamp(p_.glide, 0.0_r, kGlideMaxSec) * sr_ + 0.5_r);
    if (dur < 1) {
      glide_left_ = 0;
      freq_ = target;
      read_delay_ = BoreDelay(target);
    } else {
      glide_from_ = freq_;
      glide_to_ = target;
      glide_dur_ = static_cast<real>(dur);
      glide_left_ = dur;
    }
  }

  void Process(float* l, float* r, int from, int to) {
    if (!live_) return;
    if (glide_left_ > 0) {
      /* legato retune at block rate, equal cents per second; the breath
       * envelope keeps running so the transition never re-attacks */
      glide_left_ -= to - from;
      if (glide_left_ <= 0) {
        glide_left_ = 0;
        freq_ = glide_to_;
      } else {
        real t = 1.0_r - static_cast<real>(glide_left_) / glide_dur_;
        freq_ = glide_from_ * fm::Pow(glide_to_ / glide_from_, t);
      }
      read_delay_ = BoreDelay(freq_);
    }
    const real level = p_.level;
    const real max_pressure = Clamp(p_.breath, 0.0_r, 1.0_r) * (0.6_r + 0.4_r * vel_);
    const real n_amt = Clamp(p_.noise, 0.0_r, 1.0_r) * 0.4_r;
    /* legato cue: extra breath noise share for the first 30 ms of a glide */
    const real n_scr_amt = Clamp(p_.legato_scratch, 0.0_r, 1.0_r) * scratch_level_ * 0.3_r;
    for (int i = from; i < to; ++i) {
      real pr = delay_.ReadLinear(read_delay_);
      /* reflection filter: two point average, inverting open end */
      real refl = -0.95_r * 0.5_r * (pr + pr_z_);
      pr_z_ = pr;
      real breath_p = env_.Process() * max_pressure;
      real n_eff = n_amt;
      if (scratch_env_ > 1e-4_r) {
        scratch_env_ *= scratch_coef_;
        n_eff += n_scr_amt * scratch_env_;
      }
      breath_p *= 1.0_r + n_eff * noise_.Process();
      real pdiff = refl - breath_p;
      real reed = Clamp(0.7_r - 0.3_r * pdiff, -1.0_r, 1.0_r);
      real s = breath_p + pdiff * reed;
      delay_.Write(s);
      real o = pr * level;
      l[i] += o;
      r[i] += o;
      real as = pr < 0.0_r ? -pr : pr;
      tracker_ = as > tracker_ ? as : tracker_ * track_coef_;
    }
    if (!env_.Active() && tracker_ < kSilence) live_ = false;
  }

  bool Active() const { return live_; }

 private:
  static constexpr real kTrackTau = 0.05_r;
  static constexpr real kSilence = 1e-4_r;
  static constexpr real kGlideMaxSec = 0.5_r;
  /* Interval, in semitones, at which the legato cue reaches full level. */
  static constexpr real kLegatoScratchSemis = 5.0_r;

  /* Half period bore minus one sample write-to-read latency and the
   * half sample of the two point average reflection filter. */
  real BoreDelay(real f) const {
    real d = sr_ / (2.0_r * f) - 1.5_r;
    return d < 1.0_r ? 1.0_r : d;
  }

  real sr_ = 48000.0_r;
  Params p_;
  DelayLine<kMaxSamples> delay_;
  NoiseGen noise_;
  Adsr env_;

  real read_delay_ = 2.0_r, pr_z_ = 0.0_r;
  real freq_ = 200.0_r, vel_ = 1.0_r;
  bool live_ = false;
  real tracker_ = 0.0_r, track_coef_ = 0.0_r;

  /* legato glide, same block-rate scheme as the string */
  real glide_from_ = 200.0_r, glide_to_ = 200.0_r, glide_dur_ = 1.0_r;
  int glide_left_ = 0;
  real scratch_env_ = 0.0_r, scratch_level_ = 0.0_r, scratch_coef_ = 0.0_r;
};

}  // namespace bellows
