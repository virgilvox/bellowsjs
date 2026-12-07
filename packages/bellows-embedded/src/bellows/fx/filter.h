/* Transcription of src/fx/filter.ts: the engines' filters as an insert.
 *
 * Types 0 to 8 are the Svf modes (lowpass, highpass, bandpass, notch,
 * peak, allpass, bell, low shelf, high shelf); slope 1 runs two in series
 * for 24 dB per octave. Type 9 is the four stage LadderFilter, a 24 dB
 * lowpass with its own saturation (drive). resonance 0..1 maps to the
 * Svf's Q from 0.5 to 20, and is the ladder's resonance as is. The
 * bandpass is scaled to 0 dB at its centre, so resonance narrows it
 * without making it louder.
 *
 * The cutoff glides: a write moves the target and the filter follows it
 * in the log domain with a time constant of about 8 ms, recomputing
 * coefficients every 16 samples while it moves, so a swept control does
 * not zipper. The value given to Init is applied at once.
 *
 * SetParams takes the whole struct, the way every unit here does, and a
 * field that is not finite is ignored, as the TypeScript setParam ignores
 * a non-finite value: the setting keeps what it had. A change of type
 * clears the filter state, so a switch does not ring with the old
 * filter's energy. A sample that is not finite goes into the filters as
 * 0, as Svf.next and LadderFilter.next take it in the TypeScript, and
 * still reaches the dry path.
 *
 * Six filters, no buffers: 4 Svf and 2 LadderFilter, 320 bytes on a 64 bit host. */
#pragma once
#include <math.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/dsp/filters.h"

namespace bellows {

class Filter {
 public:
  /* type: 0 lowpass, 1 highpass, 2 bandpass, 3 notch, 4 peak, 5 allpass,
   * 6 bell, 7 low shelf, 8 high shelf, 9 ladder lowpass (rounded). */
  static constexpr int kLadder = 9;

  struct Params {
    float type = 0.0f;
    float cutoff = 1000.0f;   /* Hz, 20..20000, glides */
    float resonance = 0.1f;   /* 0..1 */
    float gain = 0.0f;        /* dB, -24..24, bell and shelves */
    float slope = 0.0f;       /* 0: 12 dB per octave, 1: 24 (the ladder is always 24) */
    float drive = 1.0f;       /* 1..10, ladder only */
    float mix = 1.0f;
  };

  void Init(float sample_rate) {
    Params d;
    Init(sample_rate, d);
  }

  void Init(float sample_rate, const Params& p) {
    const float sr = SafeRate(sample_rate, static_cast<float>(BELLOWS_SAMPLE_RATE));
    /* a second Init starts over: lowpass modes and clear state, whatever the first left */
    for (Svf& f : svf_) {
      f.Init(sr);
      f.SetMode(SvfMode::kLp);
    }
    for (LadderFilter& f : ladder_) f.Init(sr);
    Reset();
    glide_ = 1.0f - fm::Exp(-static_cast<float>(kStep) / (kGlideSeconds * sr));
    type_ = 0;
    slope_ = 0;
    target_ = cutoff_ = 1000.0f;
    resonance_ = 0.1f;
    gain_ = 0.0f;
    drive_ = 1.0f;
    mix_ = 1.0f;
    countdown_ = 0;
    bp_scale_ = 1.0f;
    started_ = false;
    SetParams(p);
    started_ = true;
  }

  void SetParams(const Params& p) {
    if (isfinite(p.type)) {
      const int t = static_cast<int>(floorf(Clamp(p.type, 0.0f, static_cast<float>(kLadder)) + 0.5f));
      if (t != type_) {
        type_ = t;
        if (t != kLadder) {
          for (Svf& f : svf_) f.SetMode(static_cast<SvfMode>(t));
        }
        Reset();
      }
    }
    if (isfinite(p.cutoff)) {
      target_ = Clamp(p.cutoff, 20.0f, 20000.0f);
      if (!started_) cutoff_ = target_;
    }
    if (isfinite(p.resonance)) resonance_ = Clamp(p.resonance, 0.0f, 1.0f);
    if (isfinite(p.gain)) gain_ = Clamp(p.gain, -24.0f, 24.0f);
    if (isfinite(p.slope)) {
      const int s = p.slope >= 0.5f ? 1 : 0;
      /* the second stage sat idle at 12 dB with its old state; clear it so 24 dB starts clean */
      if (s == 1 && slope_ == 0) {
        svf_[2].Reset();
        svf_[3].Reset();
      }
      slope_ = s;
    }
    if (isfinite(p.drive)) drive_ = Clamp(p.drive, 1.0f, 10.0f);
    if (isfinite(p.mix)) mix_ = Clamp(p.mix, 0.0f, 1.0f);
    Update();
  }

  void Process(float* l, float* r, int from, int to) {
    const float wet = mix_;
    const float dry = 1.0f - wet;
    const bool ladder = type_ == kLadder;
    const bool two = !ladder && slope_ == 1;
    for (int i = from; i < to; ++i) {
      if (countdown_-- <= 0) {
        countdown_ = kStep - 1;
        if (cutoff_ != target_) {
          const float ratio = target_ / cutoff_;
          const float off = ratio - 1.0f;
          if ((off < 0.0f ? -off : off) < 1e-4f) {
            cutoff_ = target_;
          } else {
            cutoff_ *= fm::Pow(ratio, glide_);
          }
          Update();
        }
      }
      const float xl = l[i];
      const float xr = r[i];
      const float fl = isfinite(xl) ? xl : 0.0f;
      const float fr = isfinite(xr) ? xr : 0.0f;
      float yl;
      float yr;
      if (ladder) {
        yl = ladder_[0].Process(fl);
        yr = ladder_[1].Process(fr);
      } else {
        yl = svf_[0].Process(fl);
        yr = svf_[1].Process(fr);
        if (two) {
          yl = svf_[2].Process(yl);
          yr = svf_[3].Process(yr);
        }
      }
      const float w = wet * (two ? bp_scale_ * bp_scale_ : bp_scale_);
      l[i] = dry * xl + w * yl;
      r[i] = dry * xr + w * yr;
    }
  }

  void Reset() {
    for (Svf& f : svf_) f.Reset();
    for (LadderFilter& f : ladder_) f.Reset();
  }

 private:
  /* Samples between coefficient updates while the cutoff glides. */
  static constexpr int kStep = 16;
  static constexpr float kGlideSeconds = 0.008f;

  void Update() {
    if (type_ == kLadder) {
      for (LadderFilter& f : ladder_) f.Set(cutoff_, resonance_, drive_);
      bp_scale_ = 1.0f;
      return;
    }
    const float q = 0.5f * fm::Pow(40.0f, resonance_);
    /* The Svf's bandpass peaks at Q; this brings the peak to 0 dB. */
    bp_scale_ = type_ == 2 ? 1.0f / q : 1.0f;
    for (Svf& f : svf_) f.Set(cutoff_, q, gain_);
  }

  /* [L stage 1, R stage 1, L stage 2, R stage 2] */
  Svf svf_[4];
  LadderFilter ladder_[2];
  float glide_ = 0.0f;
  int type_ = 0;
  int slope_ = 0;
  float target_ = 1000.0f;
  float cutoff_ = 1000.0f;
  float resonance_ = 0.1f;
  float gain_ = 0.0f;
  float drive_ = 1.0f;
  float mix_ = 1.0f;
  int countdown_ = 0;
  float bp_scale_ = 1.0f;
  bool started_ = false;
};

}  // namespace bellows
