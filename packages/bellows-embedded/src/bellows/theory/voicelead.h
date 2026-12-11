/* Transcription of src/theory/voicelead.ts. Voice leading, chord
 * inversion, and negative harmony.
 *
 * VoiceLead picks the voicing of the next chord that moves the voices the
 * least: every candidate chord, every rotation of its pitch classes, every
 * bass octave inside [low, high], scored by total motion from the previous
 * voicing (or, with no previous voicing, by distance from the centre of the
 * range). The search order, the strict `<` that lets the first of equal
 * costs win, and the scoring are the TypeScript's, so the voicing chosen is
 * the same one, ties included.
 *
 * Costs are `real` because the penalties and the range centre can be
 * fractional; with the default integer penalties every cost is a small
 * integer or a half and both builds compare them exactly.
 *
 * No heap. The TypeScript builds every candidate voicing as an array and
 * scans them; this scores each one as it is stacked, in one scratch array
 * of kMaxVoices notes, so the search is as long as the TypeScript's and
 * needs no storage for it. kMaxVoices bounds the previous voicing and the
 * voicing returned. Where the TypeScript throws ("no voicing fits the
 * range"), VoiceLead returns 0, and it also returns 0 when the previous
 * voicing or the result would not fit kMaxVoices or the caller's buffer.
 *
 * Notes and the range are integers here. The TypeScript accepts any
 * number for low and high, and a fractional one stacks fractional notes,
 * which no caller does. */
#pragma once
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/theory/notes.h"

namespace bellows {

/* A chord as the caller holds it: notes and a count, nothing owned. */
struct NoteSpan {
  const int* notes = nullptr;
  int count = 0;
};

struct VoiceLeadOptions {
  /* Lowest allowed midi note. Default 48 (C3). */
  int low = 48;
  /* Highest allowed midi note. Default 84 (C6). */
  int high = 84;
  /* Cost per crossed voice pair when voice counts differ. INERT, as in the
   * TypeScript: a sorted-to-ascending nearest match never crosses, so this
   * changes no output at any setting. Kept because it is published. */
  real cross_penalty = 2.0_r;
  /* Cost per doubled pitch class. */
  real double_penalty = 3.0_r;
};

namespace voicelead_detail {

/* Insertion sort, ascending. Chords are a handful of notes. */
inline void SortAscending(int* a, int n) {
  for (int i = 1; i < n; ++i) {
    const int v = a[i];
    int j = i - 1;
    while (j >= 0 && a[j] > v) {
      a[j + 1] = a[j];
      --j;
    }
    a[j + 1] = v;
  }
}

inline int Abs(int v) { return v < 0 ? -v : v; }

inline real AbsR(real v) { return v < 0.0_r ? -v : v; }

/* Unique pitch classes of a chord in the TypeScript's pcOrder order: sort
 * the notes, keep each class at its first (lowest) note. That is the order
 * of each class's lowest note, which this finds by repeatedly taking the
 * lowest note of a class not yet seen, so the chord needs no sorted copy
 * and may hold any number of notes. At most twelve classes come back. */
inline int PcOrder(const int* chord, int n, int* pcs) {
  bool seen[12] = {false, false, false, false, false, false,
                   false, false, false, false, false, false};
  int count = 0;
  for (;;) {
    int lowest = 0;
    bool found = false;
    for (int i = 0; i < n; ++i) {
      if (seen[Mod12(chord[i])]) continue;
      if (!found || chord[i] < lowest) {
        lowest = chord[i];
        found = true;
      }
    }
    if (!found) return count;
    seen[Mod12(lowest)] = true;
    pcs[count++] = Mod12(lowest);
  }
}

/* motionCost from the TypeScript. prev is sorted ascending, notes ascending. */
inline real MotionCost(const int* prev, int prev_n, const int* notes, int n, real cross_penalty,
                       int* assigned) {
  real c = 0.0_r;
  if (prev_n == n) {
    for (int i = 0; i < n; ++i) c += static_cast<real>(Abs(notes[i] - prev[i]));
    return c;
  }
  for (int k = 0; k < n; ++k) {
    int best_j = 0;
    int best_d = 0;
    bool any = false;
    for (int j = 0; j < prev_n; ++j) {
      const int d = Abs(notes[k] - prev[j]);
      if (!any || d < best_d) {
        best_d = d;
        best_j = j;
        any = true;
      }
    }
    c += static_cast<real>(best_d);
    assigned[k] = best_j;
  }
  for (int i = 0; i < n; ++i) {
    for (int j = i + 1; j < n; ++j) {
      if (assigned[i] > assigned[j]) c += cross_penalty;
    }
  }
  return c;
}

}  // namespace voicelead_detail

/*
 * Invert a chord. The notes are sorted, then each positive step moves the
 * bottom note up an octave to the top and each negative step moves the top
 * note down an octave to the bottom. That is a rotation, not a re-sort, so
 * a chord spanning more than an octave comes back in rotation order, as it
 * does in the TypeScript. Computed in one pass rather than step by step, so
 * a large inversion costs the same as a small one. Returns the count
 * written (min(n, cap)), or 0 for a chord of more than kMaxInvertNotes;
 * the input is left untouched.
 */
inline constexpr int kMaxInvertNotes = 32;

inline int Invert(const int* chord, int n, int inversion, int* out, int cap) {
  if (chord == nullptr || out == nullptr || n <= 0 || cap <= 0 || n > kMaxInvertNotes) return 0;
  int sorted[kMaxInvertNotes];
  for (int i = 0; i < n; ++i) sorted[i] = chord[i];
  voicelead_detail::SortAscending(sorted, n);
  /* After k = q * n + r steps up, the rotation starts at r and every note
   * has risen q octaves, the first r one octave more. Steps down are the
   * same rotation with the octaves negative. */
  const int q = FloorDiv(inversion, n);
  const int r = inversion - q * n;
  const int m = n < cap ? n : cap;
  for (int i = 0; i < m; ++i) {
    const int src = i + r;
    out[i] = src < n ? sorted[src] + 12 * q : sorted[src - n] + 12 * (q + 1);
  }
  return m;
}

/* Negative harmony: reflect a midi note around the axis between the key
 * root and its fifth, 3.5 semitones above the root. In key C (60), C maps
 * to G, E to Eb, and the G major triad to an F minor shape. */
inline constexpr int NegativeHarmony(int midi, int key_root) { return 2 * key_root + 7 - midi; }

/*
 * Choose the voicing with minimal total voice motion from prev, searching
 * every candidate chord over its rotations and bass octaves within the
 * range. Doubling (when prev has more voices than the chord has pitch
 * classes) costs double_penalty per extra voice. With an empty prev the
 * voicing whose mean is closest to the centre of the range wins. Writes an
 * ascending voicing and returns its length, or 0 when nothing fits.
 */
template <int kMaxVoices = 16>
inline int VoiceLead(const int* prev_voicing, int prev_n, const NoteSpan* candidates,
                     int candidate_n, int* out, int cap,
                     const VoiceLeadOptions& opt = VoiceLeadOptions()) {
  static_assert(kMaxVoices >= 1, "VoiceLead needs room for one voice");
  if (prev_n < 0 || prev_n > kMaxVoices || (prev_n > 0 && prev_voicing == nullptr)) return 0;
  const int low = opt.low;
  const int high = opt.high;
  int prev[kMaxVoices];
  for (int i = 0; i < prev_n; ++i) prev[i] = prev_voicing[i];
  voicelead_detail::SortAscending(prev, prev_n);
  const real center = static_cast<real>(low + high) / 2.0_r;

  int best[kMaxVoices];
  int best_n = 0;
  /* Infinity, as the TypeScript starts: a cost that is NaN or infinite
   * (from a penalty that is) never wins, and nothing winning is the throw. */
  real best_cost = static_cast<real>(INFINITY);

  int notes[kMaxVoices];
  int assigned[kMaxVoices];
  int order[12];
  int pcs[12];
  for (int c = 0; c < candidate_n; ++c) {
    const NoteSpan& cand = candidates[c];
    if (cand.notes == nullptr || cand.count <= 0) continue;
    const int n = voicelead_detail::PcOrder(cand.notes, cand.count, pcs);
    if (n == 0) continue;
    const int size = prev_n > n ? prev_n : n;
    if (size > kMaxVoices) return 0;
    for (int r = 0; r < n; ++r) {
      for (int i = 0; i < n; ++i) order[i] = pcs[(r + i) % n];
      for (int bass = low + Mod12(order[0] - low); bass <= high; bass += 12) {
        notes[0] = bass;
        bool ok = true;
        for (int k = 1; k < size; ++k) {
          const int p = notes[k - 1];
          const int next = p + 1 + Mod12(order[k % n] - p - 1);
          if (next > high) {
            ok = false;
            break;
          }
          notes[k] = next;
        }
        if (!ok) continue;
        real cost = static_cast<real>(size - n) * opt.double_penalty;
        if (prev_n == 0) {
          int sum = 0;
          for (int k = 0; k < size; ++k) sum += notes[k];
          cost += voicelead_detail::AbsR(static_cast<real>(sum) / static_cast<real>(size) - center);
        } else {
          cost += voicelead_detail::MotionCost(prev, prev_n, notes, size, opt.cross_penalty,
                                               assigned);
        }
        if (cost < best_cost) {
          best_cost = cost;
          best_n = size;
          for (int k = 0; k < size; ++k) best[k] = notes[k];
        }
      }
    }
  }
  if (best_n == 0 || out == nullptr || best_n > cap) return 0;
  for (int k = 0; k < best_n; ++k) out[k] = best[k];
  return best_n;
}

}  // namespace bellows
