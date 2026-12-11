/* Transcription of src/engines/modal.ts.
 *
 * A bank of up to 24 exponentially decaying two pole resonators,
 * y = 2 r cos(w) y1 - r^2 y2 + g x, excited by a short strike burst.
 * The radius comes from the T60: r = exp(-ln(1000) / (T60 * fs)), which
 * is the definition of a 60 dB decay in T60 seconds, and ln(1000) is
 * where the 6.907755 comes from. Mode gains are multiplied by sin(w) to
 * normalize the two pole's resonant gain, so the table gain sets the
 * ring amplitude directly rather than being tilted by frequency.
 *
 * The material param picks a preset mode table (frequency ratios, per
 * mode gains, per mode decay scaling): 0 bar (free-free ratios),
 * 1 membrane (Bessel ratios), 2 bell (with the minor third partial at
 * 2.4), 3 glass, 4 wood. strike_hardness shortens and sharpens the
 * strike pulse (harder = brighter), decay scales every mode's T60,
 * brightness tilts mode gains around the fundamental, and the NoteOn
 * frequency scales the whole bank. Modes that would land above 0.45 fs
 * are muted rather than aliased.
 *
 * The five tables do not have the same standing, and each one says which
 * it is. Bar and membrane are physical: their ratios reproduce the
 * free-free beam roots and the Bessel zero ratios to three decimals.
 * Bell is the classical tuned-bell series through the quint. Glass and
 * wood were voiced by ear and match no plate, bar or shell family, so
 * they are choices about the sound rather than measurements of a thing.
 * Changing either of those two changes rendered audio.
 *
 * Two departures from the JS, both for memory. The material tables are
 * ragged there and fixed width here: every material carries a count plus
 * padded arrays of eight, since the widest shipped material (membrane)
 * has eight modes. A count plus fixed rows beats an array of pointers
 * because it stays one contiguous .rodata blob with no relocations.
 * Second, the JS precomputes the strike pulse into a Float32Array at
 * NoteOn (about 1.1 KB per voice at 48 kHz); here the raised cosine is
 * evaluated as it is consumed. The rng draw order inside a note is
 * unchanged, so the excitation is identical, and a voice costs no strike
 * buffer at all.
 */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/fastmath.h"
#include "bellows/core/prng.h"

namespace bellows {

/* State is sized for 24 modes so a user can extend the tables without
 * touching the voice; the shipped materials use at most eight. */
inline constexpr int kModalMaxModes = 24;
inline constexpr int kModalTableModes = 8;

struct ModalMaterial {
  uint8_t count;
  /* Overall decay multiplier for the material. */
  real decay_base;
  real ratios[kModalTableModes];
  real gains[kModalTableModes];
  /* Per mode T60 multiplier relative to the base decay. */
  real decays[kModalTableModes];
};

inline constexpr ModalMaterial kModalMaterials[] = {
    /* Free-free bar transverse modes. Physical: the squared roots of
       cos(x)cosh(x) = 1 (the Euler-Bernoulli beam), normalised to the
       first, which gives 1, 2.757, 5.404, 8.933, 13.344, 18.638. */
    {6,
     1.0_r,
     {1.0_r, 2.756_r, 5.404_r, 8.933_r, 13.345_r, 18.638_r, 0.0_r, 0.0_r},
     {1.0_r, 0.7_r, 0.45_r, 0.3_r, 0.18_r, 0.1_r, 0.0_r, 0.0_r},
     {1.0_r, 0.7_r, 0.5_r, 0.35_r, 0.25_r, 0.18_r, 0.0_r, 0.0_r}},
    /* Circular membrane, Bessel zero ratios. Physical: the first eight
       zeros of J(m) by magnitude over the first, 1, 1.593, 2.136,
       2.295, 2.653, 2.917, 3.155, 3.500. */
    {8,
     0.4_r,
     {1.0_r, 1.594_r, 2.136_r, 2.296_r, 2.653_r, 2.918_r, 3.156_r, 3.501_r},
     {1.0_r, 0.8_r, 0.65_r, 0.5_r, 0.4_r, 0.32_r, 0.25_r, 0.2_r},
     {1.0_r, 0.85_r, 0.7_r, 0.65_r, 0.55_r, 0.5_r, 0.45_r, 0.4_r}},
    /* Bell partials with the minor third at 2.4. The first four are the
       hum, prime, tierce and quint of a tuned bell with the prime placed
       at 2; the upper two are voiced, not the nominal (which would be 4). */
    {6,
     1.8_r,
     {1.0_r, 2.0_r, 2.4_r, 3.0_r, 4.5_r, 5.33_r, 0.0_r, 0.0_r},
     {1.0_r, 0.85_r, 0.6_r, 0.5_r, 0.3_r, 0.25_r, 0.0_r, 0.0_r},
     {1.0_r, 0.8_r, 0.7_r, 0.55_r, 0.4_r, 0.35_r, 0.0_r, 0.0_r}},
    /* Glass: sparse, nearly undamped upper modes. Voiced by ear, not a
       measured or textbook mode family. */
    {5,
     1.3_r,
     {1.0_r, 2.32_r, 4.25_r, 6.63_r, 9.38_r, 0.0_r, 0.0_r, 0.0_r},
     {1.0_r, 0.55_r, 0.3_r, 0.18_r, 0.1_r, 0.0_r, 0.0_r, 0.0_r},
     {1.0_r, 0.75_r, 0.5_r, 0.35_r, 0.25_r, 0.0_r, 0.0_r, 0.0_r}},
    /* Wood: fast decay, faster still in the upper modes. Voiced by ear,
       not a measured or textbook mode family. */
    {5,
     0.12_r,
     {1.0_r, 2.572_r, 4.644_r, 6.984_r, 9.723_r, 0.0_r, 0.0_r, 0.0_r},
     {1.0_r, 0.6_r, 0.35_r, 0.2_r, 0.12_r, 0.0_r, 0.0_r, 0.0_r},
     {1.0_r, 0.35_r, 0.18_r, 0.1_r, 0.06_r, 0.0_r, 0.0_r, 0.0_r}},
};

inline constexpr int kModalMaterialCount =
    static_cast<int>(sizeof(kModalMaterials) / sizeof(kModalMaterials[0]));

class Modal {
 public:
  struct Params {
    real material = 0.0_r;
    real decay = 2.0_r;
    real brightness = 0.5_r;
    real strike_hardness = 0.6_r;
    real level = 0.6_r;
  };

  void Init(real sample_rate, Rng* rng) {
    Params d;
    Init(sample_rate, rng, d);
  }

  void Init(real sample_rate, Rng* rng, const Params& p) {
    sr_ = SafeRate(sample_rate, static_cast<real>(BELLOWS_SAMPLE_RATE));
    rng_ = rng;
    p_ = p;
    track_coef_ = fm::Exp(-1.0_r / (kTrackTau * sample_rate));
  }

  void SetParams(const Params& p) {
    p_ = p;
    if (live_) UpdateModes();
  }

  void NoteOn(real freq, real vel) {
    /* The JS draws the whole strike's jitter at note on and this draws it a
     * sample at a time, so a note that steals the voice before its strike has
     * played out (a chord wider than the polyphony) leaves draws here that the
     * JS has already taken. Take them now, unused, so the stream stays where
     * the JS's is. */
    for (; strike_pos_ < strike_len_; ++strike_pos_) (void)rng_->Next();
    freq_ = Clamp(freq, 20.0_r, sr_ * 0.4_r);
    vel_ = Clamp(vel, 0.0_r, 1.0_r);
    gate_ = true;
    live_ = true;
    for (int k = 0; k < kModalMaxModes; ++k) {
      y1_[k] = 0.0_r;
      y2_[k] = 0.0_r;
    }
    UpdateModes();

    /* Raised cosine strike pulse, unit area, so mode amplitudes stay
     * comparable across hardness. Softer = longer = darker. */
    real hard = Clamp(p_.strike_hardness, 0.0_r, 1.0_r);
    real dur_sec = 0.004_r * fm::Pow(kRealIsDouble ? 0.0004_r / 0.004_r : 0.1_r, hard); /* 0.0004 / 0.004 */
    int len = static_cast<int>(dur_sec * sr_ + 0.5_r);
    if (len < 2) len = 2;
    strike_len_ = len;
    strike_pos_ = 0;
    strike_amp_ = (2.0_r * vel_) / static_cast<real>(len);
    strike_w_ = kTwoPi / static_cast<real>(len);
    tracker_ = vel_ > 0.01_r ? vel_ : 0.01_r;
  }

  void NoteOff() {
    gate_ = false;
    /* Cap decay so gated playing damps the tail. */
    UpdateModes();
  }

  void Process(float* l, float* r, int from, int to) {
    if (!live_) return;
    const real level = p_.level;
    const int count = mode_count_;
    for (int i = from; i < to; ++i) {
      real x = 0.0_r;
      if (strike_pos_ < strike_len_) {
        /* The JS fills a Float32Array with cos(2 pi i / len) at note on; the double build
         * computes the same value here and rounds it the same way. */
        const real arg = kRealIsDouble ? (kTwoPi * static_cast<real>(strike_pos_)) / static_cast<real>(strike_len_)
                                       : strike_w_ * static_cast<real>(strike_pos_);
        real shape = 0.5_r * (1.0_r - fm::Cos(arg));
        real jitter = 1.0_r + 0.25_r * rng_->Bipolar();
        x = static_cast<float>(shape * jitter * strike_amp_);
        ++strike_pos_;
      }
      real sum = 0.0_r;
      for (int k = 0; k < count; ++k) {
        /* the coefficients and state are stored as float, as in the JS; the products are
         * taken at the compute type, as the JS takes them in double */
        real y = static_cast<real>(c1_[k]) * y1_[k] - static_cast<real>(c2_[k]) * y2_[k] + static_cast<real>(g_[k]) * x;
        y2_[k] = y1_[k];
        y1_[k] = y;
        sum += y;
      }
      real o = sum * level;
      l[i] += o;
      r[i] += o;
      real as = sum < 0.0_r ? -sum : sum;
      tracker_ = as > tracker_ ? as : tracker_ * track_coef_;
    }
    if (tracker_ < kSilence && strike_pos_ >= strike_len_) live_ = false;
  }

  bool Active() const { return live_; }

 private:
  static constexpr real kTrackTau = 0.06_r;
  static constexpr real kSilence = 1e-4_r;
  /* Decay cap applied at NoteOff, seconds. */
  static constexpr real kReleaseT60 = 0.3_r;

  void UpdateModes() {
    const ModalMaterial& mat =
        kModalMaterials[ClampI(static_cast<int>(fm::Floor(p_.material)), 0, kModalMaterialCount - 1)];
    real tilt = 2.0_r * (Clamp(p_.brightness, 0.0_r, 1.0_r) - 0.5_r);
    int count = mat.count < kModalMaxModes ? mat.count : kModalMaxModes;
    mode_count_ = count;
    for (int k = 0; k < count; ++k) {
      real f = freq_ * mat.ratios[k];
      if (f >= sr_ * 0.45_r) {
        c1_[k] = 0.0_r;
        c2_[k] = 0.0_r;
        g_[k] = 0.0_r;
        continue;
      }
      real w = (kTwoPi * f) / sr_;
      real t60 = Clamp(p_.decay, 0.05_r, 30.0_r) * mat.decay_base * mat.decays[k];
      if (!gate_ && t60 > kReleaseT60) t60 = kReleaseT60;
      real r = fm::Exp(-kLn1000 / (t60 * sr_));
      c1_[k] = 2.0_r * r * fm::Cos(w);
      c2_[k] = r * r;
      g_[k] = mat.gains[k] * fm::Pow(mat.ratios[k], tilt) * fm::Sin(w);
    }
  }

  real sr_ = 48000.0_r;
  Rng* rng_ = nullptr;
  Params p_;

  float c1_[kModalMaxModes] = {};
  float c2_[kModalMaxModes] = {};
  float g_[kModalMaxModes] = {};
  float y1_[kModalMaxModes] = {};
  float y2_[kModalMaxModes] = {};
  int mode_count_ = 0;

  int strike_len_ = 0, strike_pos_ = 0;
  real strike_amp_ = 0.0_r, strike_w_ = 0.0_r;

  real freq_ = 220.0_r, vel_ = 1.0_r;
  bool gate_ = false, live_ = false;
  real tracker_ = 0.0_r, track_coef_ = 0.0_r;
};

}  // namespace bellows
