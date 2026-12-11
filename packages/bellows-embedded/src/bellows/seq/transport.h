/* Transcription of src/seq/transport.ts. Musical position against a wall
 * clock, with no timers inside.
 *
 * The TypeScript transport is already pure logic: callers pass absolute
 * times in seconds (performance.now, an AudioContext, a fake clock) and it
 * answers beat and position questions through its TempoMap and meter map.
 * So the whole of it is here. What stays TypeScript is what calls it: the
 * scheduler's timer loop and the facade, which are browser integration.
 *
 * The running origin is a pair (origin_seconds, origin_beat): the absolute
 * time at which the transport sat at origin_beat. A tempo edit while
 * running re-anchors the origin at the current moment first, so the beat
 * stays continuous across the change.
 *
 * Swing: with SetSwing(amount, subdivision), every odd subdivision step
 * lands late by amount * subdivision * 0.5 beats. For a beat b on the
 * grid, step n = floor(b / subdivision + 1e-9); SwungBeat(b) is b for
 * even n and b + amount * subdivision * 0.5 for odd n. amount = 1 puts
 * off-steps on the triplet-feel two-thirds point of the pair.
 *
 * Times and beats are TempoScalar, the tempo map's type (double unless
 * BELLOWS_TEMPO_SCALAR says otherwise), for the reason seq/tempomap.h
 * gives: these are timestamps everything downstream trusts. In double the
 * arithmetic is the TypeScript's, operation for operation; the only
 * operations not exact by construction are the tempo map's log and exp
 * inside a ramp.
 *
 * Where the TypeScript throws, the C++ returns false and, as the
 * TypeScript does, keeps whatever it had already changed (a re-anchored
 * origin, which moves no beat). The tempo map and the meter map are fixed
 * size: kMaxTempoPoints and kMaxMeters; an edit that does not fit returns
 * false. ScheduleHorizon is a generator in the TypeScript and a cursor
 * here: Horizon(from, to, subdivision) and then Next(&tick) until false.
 * Nothing allocates. */
#pragma once
#include <math.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/seq/tempomap.h"
#include "bellows/seq/time.h"

namespace bellows {

enum class TransportState : uint8_t { kStopped, kRunning, kPaused };

/* One subdivision tick from a Horizon. */
struct TransportTick {
  /* Swung beat of the tick. The unswung grid beat is step * subdivision. */
  TempoScalar beat = 0;
  /* Absolute time of the tick in seconds. */
  TempoScalar seconds = 0;
  /* Subdivision index from beat 0. */
  int64_t step = 0;
};

struct TransportPosition {
  /* Zero-based bar. */
  int64_t bar = 0;
  /* Zero-based whole beat within the bar. */
  int64_t beat = 0;
  /* Fraction of the current beat, in [0, 1). */
  TempoScalar phase = 0;
};

namespace transport_detail {

inline double Floor(double x) { return floor(x); }
inline float Floor(float x) { return floorf(x); }

inline bool Finite(TempoScalar v) { return v - v == static_cast<TempoScalar>(0); }

/* 1e-9, built by division: the library compiles with
 * -fsingle-precision-constant, which would make the literal a float. */
inline constexpr TempoScalar kEps = static_cast<TempoScalar>(1) / static_cast<TempoScalar>(1000000000);

/* Math.floor(x) as an integer for the parity test (n & 1) and the step
 * count. The TypeScript's `n & 1` takes the low bit of ToInt32, which for
 * a NaN, an infinity or anything at or past 2^53 (all even there) is 0. */
inline int64_t FloorToInt(TempoScalar x, bool* ok) {
  const TempoScalar f = Floor(x);
  const TempoScalar lim = static_cast<TempoScalar>(9007199254740992.0); /* 2^53 */
  *ok = f == f && f < lim && f > -lim;
  return *ok ? static_cast<int64_t>(f) : 0;
}

}  // namespace transport_detail

template <int kMaxTempoPoints = 8, int kMaxMeters = 8>
class Transport {
 public:
  static_assert(kMaxMeters >= 1, "Transport needs room for the meter at bar 0");
  using Tempo = TempoMap<kMaxTempoPoints>;

  /* The cursor ScheduleHorizon's generator becomes. */
  class Horizon {
   public:
    /* Fill *tick with the next tick in the window and return true, or
     * return false when the window is done. */
    bool Next(TransportTick* tick) {
      while (!done_) {
        const TempoScalar beat = t_->SwungBeat(static_cast<TempoScalar>(n_) * sub_);
        const TempoScalar seconds = t_->SecondsAt(beat);
        /* seconds >= to ends it. Written negated so a NaN ends it too,
         * where the TypeScript would loop forever. */
        if (!(seconds < to_)) {
          done_ = true;
          return false;
        }
        const int64_t step = n_++;
        if (seconds >= from_) {
          if (tick != nullptr) {
            tick->beat = beat;
            tick->seconds = seconds;
            tick->step = step;
          }
          return true;
        }
      }
      return false;
    }
    /* False when the subdivision was not positive, where the TypeScript
     * throws. A transport that is not running is Ok and simply empty. */
    bool Ok() const { return ok_; }

   private:
    friend class Transport;
    const Transport* t_ = nullptr;
    TempoScalar from_ = 0, to_ = 0, sub_ = 1;
    int64_t n_ = 0;
    bool done_ = true;
    bool ok_ = true;
  };

  Transport() { Init(); }

  /* bpm and the meter at bar 0. False (and 120 bpm, 4/4) when either is
   * invalid: the TypeScript's TempoMap throws on the bpm, and an invalid
   * meter would throw at the first position() instead. */
  bool Init(TempoScalar bpm = static_cast<TempoScalar>(120), const Meter& meter = kDefaultMeter) {
    const bool bpm_ok = ValidBpm(bpm);
    const bool meter_ok = ValidMeter(meter);
    tempo_.Init(bpm_ok ? bpm : static_cast<TempoScalar>(120));
    meters_[0].bar = 0;
    meters_[0].meter = meter_ok ? meter : kDefaultMeter;
    meters_[0].start_beat = 0;
    meter_count_ = 1;
    state_ = TransportState::kStopped;
    origin_seconds_ = 0;
    origin_beat_ = 0;
    paused_beat_ = 0;
    swing_amount_ = 0;
    swing_subdivision_ = static_cast<TempoScalar>(0.5_r);
    return bpm_ok && meter_ok;
  }

  /* The tempo curve, for edits the transport methods do not make (the
   * TypeScript's public `tempo`). */
  Tempo& TempoCurve() { return tempo_; }
  const Tempo& TempoCurve() const { return tempo_; }

  TransportState State() const { return state_; }

  /* Begin running with beat 0 at the given absolute time. */
  void Start(TempoScalar at_seconds) {
    origin_seconds_ = at_seconds;
    origin_beat_ = 0;
    paused_beat_ = 0;
    state_ = TransportState::kRunning;
  }

  /* Stop and rewind to beat 0. */
  void Stop() {
    state_ = TransportState::kStopped;
    paused_beat_ = 0;
  }

  /* Freeze the beat as of the given absolute time. Ignored unless running. */
  void Pause(TempoScalar at_seconds) {
    if (state_ != TransportState::kRunning) return;
    paused_beat_ = BeatAt(at_seconds);
    state_ = TransportState::kPaused;
  }

  /* Continue from the paused beat, re-anchored at the given time. Ignored
   * unless paused. */
  void Resume(TempoScalar at_seconds) {
    if (state_ != TransportState::kPaused) return;
    origin_beat_ = paused_beat_;
    origin_seconds_ = at_seconds;
    state_ = TransportState::kRunning;
  }

  /* Change tempo from beat 0 (the TypeScript's setBpm without a time). */
  bool SetBpm(TempoScalar bpm) { return ValidBpm(bpm) && tempo_.SetBpm(0, bpm); }

  /* Change tempo now. While running, the origin re-anchors at at_seconds
   * so the beat stays continuous, and the step lands at the current beat;
   * otherwise the change applies from beat 0. */
  bool SetBpm(TempoScalar bpm, TempoScalar at_seconds) {
    if (state_ != TransportState::kRunning) return SetBpm(bpm);
    const TempoScalar beat = BeatAt(at_seconds);
    origin_beat_ = beat;
    origin_seconds_ = at_seconds;
    return transport_detail::Finite(beat) && ValidBpm(bpm) && tempo_.SetBpm(beat, bpm);
  }

  /* Ramp linearly to bpm over over_beats, from beat 0. */
  bool RampBpm(TempoScalar bpm, TempoScalar over_beats) {
    if (!(over_beats > 0)) return false;
    return Ramp(0, bpm, over_beats);
  }

  /* Ramp from now. While running, a step point pins the current
   * instantaneous bpm at the current beat, the origin re-anchors, and the
   * ramp runs from there; otherwise it starts at beat 0. */
  bool RampBpm(TempoScalar bpm, TempoScalar over_beats, TempoScalar at_seconds) {
    if (!(over_beats > 0)) return false;
    if (state_ != TransportState::kRunning) return Ramp(0, bpm, over_beats);
    const TempoScalar beat = BeatAt(at_seconds);
    if (!transport_detail::Finite(beat) || !tempo_.SetBpm(beat, tempo_.BpmAt(beat))) return false;
    origin_beat_ = beat;
    origin_seconds_ = at_seconds;
    return Ramp(beat, bpm, over_beats);
  }

  /* Beat at an absolute time. Paused reports the frozen beat, stopped 0. */
  TempoScalar BeatAt(TempoScalar seconds) const {
    if (state_ == TransportState::kPaused) return paused_beat_;
    if (state_ == TransportState::kStopped) return 0;
    const TempoScalar origin_time = tempo_.BeatToSeconds(origin_beat_);
    return tempo_.SecondsToBeat(origin_time + (seconds - origin_seconds_));
  }

  /* Absolute time at which the transport reaches beat; the inverse of
   * BeatAt while running. */
  TempoScalar SecondsAt(TempoScalar beat) const {
    const TempoScalar origin_time = tempo_.BeatToSeconds(origin_beat_);
    return origin_seconds_ + tempo_.BeatToSeconds(beat) - origin_time;
  }

  /* The meter from bar (zero-based) onward. False for a negative bar, an
   * invalid meter, or a full meter map. */
  bool SetMeter(int bar, const Meter& meter) {
    if (bar < 0 || !ValidMeter(meter)) return false;
    int i = 0;
    while (i < meter_count_ && meters_[i].bar < bar) ++i;
    if (i < meter_count_ && meters_[i].bar == bar) {
      meters_[i].meter = meter;
    } else {
      if (meter_count_ >= kMaxMeters) return false;
      for (int j = meter_count_; j > i; --j) meters_[j] = meters_[j - 1];
      meters_[i].bar = bar;
      meters_[i].meter = meter;
      ++meter_count_;
    }
    meters_[i].start_beat = 0;
    for (int j = 1; j < meter_count_; ++j) {
      const MeterChange& prev = meters_[j - 1];
      meters_[j].start_beat = prev.start_beat + static_cast<TempoScalar>(meters_[j].bar - prev.bar) *
                                                    BeatsPerBar<TempoScalar>(prev.meter);
    }
    return true;
  }

  int MeterCount() const { return meter_count_; }

  /* Bar, beat in bar and beat phase at an absolute time, through the
   * meter changes. */
  TransportPosition Position(TempoScalar seconds) const {
    const TempoScalar beat = BeatAt(seconds);
    int i = meter_count_ - 1;
    while (i > 0 && meters_[i].start_beat > beat) --i;
    const MeterChange& seg = meters_[i];
    const TempoScalar bpb = BeatsPerBar<TempoScalar>(seg.meter);
    const TempoScalar bars_in = transport_detail::Floor((beat - seg.start_beat) / bpb);
    const TempoScalar beat_in_bar = beat - seg.start_beat - bars_in * bpb;
    const TempoScalar whole = transport_detail::Floor(beat_in_bar);
    TransportPosition p;
    bool ok = false;
    p.bar = seg.bar + transport_detail::FloorToInt(bars_in, &ok);
    p.beat = transport_detail::FloorToInt(whole, &ok);
    p.phase = beat_in_bar - whole;
    return p;
  }

  /* Swing: amount in [0, 1], subdivision in beats (0.5 is eighths). */
  bool SetSwing(TempoScalar amount, TempoScalar subdivision = static_cast<TempoScalar>(0.5_r)) {
    if (!(amount >= 0 && amount <= 1)) return false;
    if (!(subdivision > 0)) return false;
    swing_amount_ = amount;
    swing_subdivision_ = subdivision;
    return true;
  }

  /* A beat with swing applied: odd steps late by amount * subdivision / 2. */
  TempoScalar SwungBeat(TempoScalar beat) const {
    if (swing_amount_ == 0) return beat;
    bool ok = false;
    const int64_t n = transport_detail::FloorToInt(beat / swing_subdivision_ + transport_detail::kEps, &ok);
    if ((n & 1) == 0) return beat;
    return beat + swing_amount_ * swing_subdivision_ * static_cast<TempoScalar>(0.5_r);
  }

  /*
   * Every subdivision tick whose swung time falls in [from, to), through
   * the tempo curve and swing; empty unless running. On each timer wakeup
   * the caller asks for the window it is about to schedule.
   */
  Horizon ScheduleHorizon(TempoScalar from_seconds, TempoScalar to_seconds, TempoScalar subdivision) const {
    Horizon h;
    h.t_ = this;
    h.from_ = from_seconds;
    h.to_ = to_seconds;
    if (state_ != TransportState::kRunning) return h;
    if (!(subdivision > 0)) {
      h.ok_ = false;
      return h;
    }
    h.sub_ = subdivision;
    const TempoScalar start_beat = BeatAt(from_seconds);
    /* Swing delays a tick by at most subdivision / 2, so backing up one
     * step from the window start covers every candidate. */
    const TempoScalar first = transport_detail::Floor(start_beat / subdivision - transport_detail::kEps) - 1;
    bool ok = false;
    const int64_t n = transport_detail::FloorToInt(first, &ok);
    h.n_ = n > 0 ? n : 0;
    h.done_ = false;
    return h;
  }

 private:
  struct MeterChange {
    int bar = 0;
    Meter meter;
    /* Beat where this meter takes effect. Recomputed on edits. */
    TempoScalar start_beat = 0;
  };

  static bool ValidBpm(TempoScalar bpm) { return bpm > 0 && transport_detail::Finite(bpm); }

  bool Ramp(TempoScalar beat, TempoScalar bpm, TempoScalar over_beats) {
    const TempoScalar end = beat + over_beats;
    return transport_detail::Finite(end) && ValidBpm(bpm) && tempo_.RampTo(end, bpm);
  }

  Tempo tempo_;
  MeterChange meters_[kMaxMeters];
  int meter_count_ = 1;
  TransportState state_ = TransportState::kStopped;
  TempoScalar origin_seconds_ = 0;
  TempoScalar origin_beat_ = 0;
  TempoScalar paused_beat_ = 0;
  TempoScalar swing_amount_ = 0;
  TempoScalar swing_subdivision_ = static_cast<TempoScalar>(0.5_r);
};

}  // namespace bellows
