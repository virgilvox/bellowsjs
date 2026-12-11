/*
 * Value parity for the second half of theory and sequencing, the C++ side.
 *
 * theory2.mjs is the list of cases. It writes them as commands, one per
 * line, and this program runs each through the C++ headers and prints one
 * row, in the format the TypeScript side prints, so the two outputs are
 * compared line for line. Reals print as the bits of the value widened to
 * double, so a comparison is of values and never of formatting.
 *
 * Input: a file path natively; the text itself as argv[1] under
 * WebAssembly, where tools/wasm/libc.c has no files.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bellows/seq/arp.h"
#include "bellows/seq/automata.h"
#include "bellows/seq/euclid.h"
#include "bellows/seq/lsystem.h"
#include "bellows/seq/markov.h"
#include "bellows/seq/pattern.h"
#include "bellows/seq/tempomap.h"
#include "bellows/seq/time.h"
#include "bellows/seq/transport.h"
#include "bellows/theory/chords.h"
#include "bellows/theory/scales.h"
#include "bellows/theory/progressions.h"
#include "bellows/theory/scala.h"
#include "bellows/theory/tuning.h"
#include "bellows/theory/voicelead.h"

using bellows::real;
using bellows::operator""_r;

namespace {

/* ---------------------------------------------------------------- */
/* Decoding commands and printing rows.                              */
/* ---------------------------------------------------------------- */

unsigned long long Bits(double v) {
  union {
    double d;
    unsigned long long u;
  } x;
  x.d = v;
  return x.u;
}

void R(double v) {
  if (v != v) {
    printf(" nan");
  } else {
    printf(" x%016llx", Bits(v));
  }
}

int HexDigit(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }

unsigned long long Hex64(const char* s) {
  unsigned long long v = 0;
  for (int i = 0; i < 16; ++i) v = (v << 4) | static_cast<unsigned long long>(HexDigit(s[i]));
  return v;
}

/* x + 16 hex digits: the double with those bits. */
double Num(const char* tok) {
  union {
    unsigned long long u;
    double d;
  } x;
  x.u = Hex64(tok + 1);
  return x.d;
}

long Int(const char* tok) {
  bool neg = *tok == '-';
  if (neg) ++tok;
  long v = 0;
  while (*tok >= '0' && *tok <= '9') v = v * 10 + (*tok++ - '0');
  return neg ? -v : v;
}

/* Text, kept for the life of the run: an SclFile's description points
 * into it. */
char g_arena[1 << 22];
int g_arena_used = 0;

struct Text {
  const char* s;
  int n;
};

Text Decode(const char* tok) {
  const int n = static_cast<int>(strlen(tok + 1)) / 2;
  char* out = g_arena + g_arena_used;
  for (int i = 0; i < n; ++i) out[i] = static_cast<char>(HexDigit(tok[1 + 2 * i]) * 16 + HexDigit(tok[2 + 2 * i]));
  out[n] = '\0';
  g_arena_used += n + 1;
  return {out, n};
}

/* The next draw as printf's %u wants it (uint32_t is long on some targets). */
unsigned U32(bellows::Rng& r) { return static_cast<unsigned>(r.NextU32()); }

/* " : " then the list, as `${a} : ${list.join(' ')}` prints. */
template <class T, class F>
void Join(const T* v, int n, F print) {
  for (int i = 0; i < n; ++i) {
    if (i) printf(" ");
    print(v[i]);
  }
}

/* ---------------------------------------------------------------- */
/* Progressions.                                                      */
/* ---------------------------------------------------------------- */

real g_cycle[7][7];
real g_frac[7][7];
real g_zero[7][7];

void InitMatrices() {
  for (int i = 0; i < 7; ++i) {
    for (int j = 0; j < 7; ++j) {
      g_cycle[i][j] = j == (i + 1) % 7 ? 1.0_r : 0.0_r;
      g_frac[i][j] = static_cast<real>((i * 7 + j) % 5) * 0.1_r + 0.03_r * static_cast<real>(j);
      g_zero[i][j] = i % 2 == 1 && j == (i + 1) % 7 ? 1.0_r : 0.0_r;
    }
  }
}

const real* Matrix(char id) {
  if (id == 'c') return &g_cycle[0][0];
  if (id == 'q') return &g_frac[0][0];
  if (id == 'z') return &g_zero[0][0];
  return &bellows::kFunctionalWeights[0][0];
}

/* ---------------------------------------------------------------- */
/* Patterns.                                                          */
/* ---------------------------------------------------------------- */

const int kBase[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};

bellows::ArrayPattern<int> Base(int len) { return bellows::FromArray(kBase, len); }

void Val(int v) { printf("%d", v); }
template <class T, int N>
void Val(const bellows::Layers<T, N>& l) {
  for (int i = 0; i < N; ++i) {
    if (i) printf("/");
    Val(l[i]);
  }
}

template <class PatT>
void Pat(const PatT& p, const char* err) {
  if (!p.Ok()) {
    printf("pat err %s", err);
    return;
  }
  printf("pat %lld 1 :", static_cast<long long>(p.Length()));
  for (int s = -12; s < 24; ++s) {
    printf(" ");
    Val(p.At(s));
  }
}

struct Plus100 {
  int operator()(int v) const { return v + 100; }
};

template <class F>
void Every(int n, int len, F fn) {
  Pat(bellows::Every(n, fn, Base(len)), "n");
}

void PatCommand(char** a, int n) {
  using namespace bellows;
  const char* r = a[1];
  if (!strcmp(r, "arr")) {
    static int v[16];
    const int k = static_cast<int>(Int(a[2]));
    for (int i = 0; i < k; ++i) v[i] = static_cast<int>(Int(a[3 + i]));
    Pat(FromArray(v, k), "empty");
  } else if (!strcmp(r, "seq")) {
    static const int kTwoThree[] = {2, 3};
    Pat(Seq(1, kTwoThree, 4), "empty");
  } else if (!strcmp(r, "gates")) {
    static int v[16];
    for (int i = 2; i < n; ++i) v[i - 2] = static_cast<int>(Int(a[i]));
    Pat(Gates(v, n - 2), "empty");
  } else if (!strcmp(r, "gatesf")) {
    static double v[16];
    const int k = static_cast<int>(Int(a[2]));
    for (int i = 0; i < k; ++i) v[i] = Num(a[3 + i]);
    Pat(Gates(v, k), "empty");
  } else if (!strcmp(r, "stack2")) {
    static const int a2[] = {1, 2}, a3[] = {10, 20, 30};
    Pat(Stack(FromArray(a2), FromArray(a3)), "empty");
  } else if (!strcmp(r, "stack3")) {
    static const int a2[] = {1, 2}, a3[] = {3, 4, 5}, a4[] = {6, 7, 8, 9};
    Pat(Stack(FromArray(a2), FromArray(a3), FromArray(a4)), "empty");
  } else if (!strcmp(r, "every")) {
    const int k = static_cast<int>(Int(a[2]));
    const int len = static_cast<int>(Int(a[4]));
    const char* fn = a[3];
    if (!strcmp(fn, "rev")) Every(k, len, [](auto q) { return Rev(q); });
    if (!strcmp(fn, "fast2")) Every(k, len, [](auto q) { return Fast(2, q); });
    if (!strcmp(fn, "rot1")) Every(k, len, [](auto q) { return Rotate(q, 1); });
    if (!strcmp(fn, "slow2")) Every(k, len, [](auto q) { return Slow(2, q); });
  } else if (!strcmp(r, "some")) {
    const real prob = static_cast<real>(Num(a[2]));
    const Text label = Decode(a[3]);
    const int len = static_cast<int>(Int(a[4]));
    Rng rng;
    rng.Init(label.s);
    auto p = Sometimes<64>(prob, Plus100(), Base(len), rng);
    Pat(p, "prob");
    if (p.Ok()) printf(" | %u", U32(rng));
  } else if (!strcmp(r, "fast")) {
    Pat(Fast(Int(a[2]), Base(static_cast<int>(Int(a[3])))), "n");
  } else if (!strcmp(r, "slow")) {
    Pat(Slow(Int(a[2]), Base(static_cast<int>(Int(a[3])))), "n");
  } else if (!strcmp(r, "rev")) {
    Pat(Rev(Base(static_cast<int>(Int(a[2])))), "n");
  } else if (!strcmp(r, "rot")) {
    Pat(Rotate(Base(static_cast<int>(Int(a[3]))), Int(a[2])), "n");
  } else if (!strcmp(r, "empty")) {
    Pat(FromArray<int>(nullptr, 0), "empty");
  } else if (!strcmp(r, "comp")) {
    switch (Int(a[2])) {
      case 1: Pat(Fast(3, Slow(3, Base(4))), "n"); break;
      case 2: Pat(Rotate(Rev(Base(4)), 1), "n"); break;
      case 3: Pat(Rev(Rev(Base(5))), "n"); break;
      case 4: Pat(Rotate(Rotate(Base(4), 3), -3), "n"); break;
      case 5: Pat(Every(2, [](auto q) { return Fast(2, q); }, Slow(2, Base(3))), "n"); break;
      case 6: {
        Rng rng;
        rng.Init("st-c");
        auto p = Sometimes<64>(0.5_r, [](int v) { return v * 3; }, Rev(Fast(2, Base(8))), rng);
        Pat(p, "prob");
        printf(" | %u", U32(rng));
        break;
      }
      case 7: Pat(Every(3, [](auto q) { return Rotate(q, 2); }, Stack(Base(2), Base(3))), "n"); break;
      case 8: Pat(Slow(2, Stack(Fast(2, Base(5)), Rev(Base(3)))), "n"); break;
    }
  }
}

/* ---------------------------------------------------------------- */
/* Scala.                                                             */
/* ---------------------------------------------------------------- */

bellows::SclFile<128> g_scl[96];
bool g_scl_ok[96];
int g_scl_n = 0;
bellows::KbmFile<128> g_kbm[64];
bool g_kbm_ok[64];
int g_kbm_n = 0;

const char* ScalaCode(bellows::ScalaError e) {
  using E = bellows::ScalaError;
  switch (e) {
    case E::kSclEofDescription: return "scl-eof-desc";
    case E::kSclEofCount: return "scl-eof-count";
    case E::kSclBadCount: return "scl-count";
    case E::kSclShort: return "scl-short";
    case E::kSclBadCents: return "scl-cents";
    case E::kSclBadPitch: return "scl-pitch";
    case E::kSclBadRatio: return "scl-ratio";
    case E::kKbmEofMapSize: return "kbm-eof-0";
    case E::kKbmEofFirstNote: return "kbm-eof-1";
    case E::kKbmEofLastNote: return "kbm-eof-2";
    case E::kKbmEofMiddleNote: return "kbm-eof-3";
    case E::kKbmEofRefNote: return "kbm-eof-4";
    case E::kKbmEofRefFreq: return "kbm-eof-5";
    case E::kKbmEofOctaveDegree: return "kbm-eof-6";
    case E::kKbmBadMapSize: return "kbm-bad-0";
    case E::kKbmBadFirstNote: return "kbm-bad-1";
    case E::kKbmBadLastNote: return "kbm-bad-2";
    case E::kKbmBadMiddleNote: return "kbm-bad-3";
    case E::kKbmBadRefNote: return "kbm-bad-4";
    case E::kKbmBadOctaveDegree: return "kbm-bad-6";
    case E::kKbmNegativeMapSize: return "kbm-negative";
    case E::kKbmBadRefFreq: return "kbm-freq";
    case E::kKbmBadEntry: return "kbm-entry";
    case E::kNoNotes: return "no-notes";
    case E::kBadPeriod: return "bad-period";
    case E::kOctaveNoCents: return "octave-no-cents";
    case E::kRefUnmapped: return "ref-unmapped";
    case E::kTuningPeriod: return "tuning-period";
    case E::kTuningRefFreq: return "tuning-ref";
    case E::kTuningCents: return "tuning-cents";
    default: return "capacity";
  }
}

void PrintHexBytes(const char* s, int n) {
  if (n == 0) printf("-");
  for (int i = 0; i < n; ++i) printf("%02x", static_cast<unsigned char>(s[i]));
}

/* ---------------------------------------------------------------- */
/* Transport.                                                         */
/* ---------------------------------------------------------------- */

bellows::Transport<16, 8> g_t;

double Arg(const char* tok) {
  if (tok[0] == 'S') {
    const double b = Num(tok);
    const double d = Num(tok + 17);
    return g_t.SecondsAt(b) + d;
  }
  return Num(tok);
}

const char* StateName() {
  switch (g_t.State()) {
    case bellows::TransportState::kRunning: return "running";
    case bellows::TransportState::kPaused: return "paused";
    default: return "stopped";
  }
}

void Ok(const char* group, bool ok, const char* err = "other") {
  if (ok) {
    printf("%s ok", group);
  } else {
    printf("%s err %s", group, err);
  }
}

/* ---------------------------------------------------------------- */
/* One command.                                                       */
/* ---------------------------------------------------------------- */

void Run(char** a, int n) {
  using namespace bellows;
  const char* c = a[0];

  if (!strcmp(c, "progw")) {
    printf("progw");
    for (int i = 0; i < 7; ++i) {
      for (int j = 0; j < 7; ++j) R(kFunctionalWeights[i][j]);
    }
    for (int j = 0; j < 7; ++j) R(kCadenceWeights[j]);
  } else if (!strcmp(c, "prog")) {
    const Text label = Decode(a[1]);
    Rng r;
    r.Init(label.s);
    uint8_t out[64];
    const int k = BuildProgression(r, static_cast<int>(Int(a[2])), out, 64, Int(a[3]) != 0);
    printf("prog %d : ", k);
    Join(out, k, [](uint8_t d) { printf("%d", d); });
    printf(" | %u", U32(r));
  } else if (!strcmp(c, "walk")) {
    const Text label = Decode(a[1]);
    Rng r;
    r.Init(label.s);
    ChordWalker w(r, Matrix(a[4][0]), 7, static_cast<int>(Int(a[2])));
    const int steps = static_cast<int>(Int(a[3]));
    printf("walk");
    for (int i = 0; i < steps; ++i) printf(" %d", w.Step());
    printf(" | %u", U32(r));
  } else if (!strcmp(c, "walkreset")) {
    const Text label = Decode(a[1]);
    Rng r;
    r.Init(label.s);
    ChordWalker w(r);
    const int x = w.Step();
    w.Reset(4);
    const int d = w.Degree();
    const int y = w.Step();
    printf("walkreset %d %d %d | %u", x, d, y, U32(r));
  } else if (!strcmp(c, "walkstats")) {
    const Text label = Decode(a[1]);
    Rng r;
    r.Init(label.s);
    int counts[7] = {0, 0, 0, 0, 0, 0, 0};
    const int k = static_cast<int>(Int(a[2]));
    for (int i = 0; i < k; ++i) {
      ChordWalker w(r, &kFunctionalWeights[0][0], 7, static_cast<int>(Int(a[3])));
      counts[w.Step()]++;
    }
    printf("walkstats %d %d %d %d %d %d %d | %u", counts[0], counts[1], counts[2], counts[3], counts[4],
           counts[5], counts[6], U32(r));
  } else if (!strcmp(c, "inv")) {
    const int k = static_cast<int>(Int(a[1]));
    const int m = static_cast<int>(Int(a[2]));
    int notes[32];
    int out[32];
    for (int i = 0; i < m; ++i) notes[i] = static_cast<int>(Int(a[3 + i]));
    const int got = Invert(notes, m, k, out, 32);
    printf("inv ");
    Join(out, got, [](int v) { printf("%d", v); });
  } else if (!strcmp(c, "neg")) {
    printf("neg %d", NegativeHarmony(static_cast<int>(Int(a[1])), static_cast<int>(Int(a[2]))));
  } else if (!strcmp(c, "vl")) {
    VoiceLeadOptions o;
    o.low = static_cast<int>(Int(a[1]));
    o.high = static_cast<int>(Int(a[2]));
    o.cross_penalty = static_cast<real>(Num(a[3]));
    o.double_penalty = static_cast<real>(Num(a[4]));
    int i = 5;
    const int np = static_cast<int>(Int(a[i++]));
    int prev[16];
    for (int k = 0; k < np; ++k) prev[k] = static_cast<int>(Int(a[i++]));
    const int nc = static_cast<int>(Int(a[i++]));
    static int pool[256];
    int used = 0;
    NoteSpan cands[8];
    for (int k = 0; k < nc; ++k) {
      cands[k].count = static_cast<int>(Int(a[i++]));
      cands[k].notes = pool + used;
      for (int j = 0; j < cands[k].count; ++j) pool[used++] = static_cast<int>(Int(a[i++]));
    }
    int out[16];
    const int got = VoiceLead<16>(prev, np, cands, nc, out, 16, o);
    if (got == 0) {
      printf("vl err no-voicing");
    } else {
      printf("vl ");
      Join(out, got, [](int v) { printf("%d", v); });
    }
  } else if (!strcmp(c, "pat")) {
    PatCommand(a, n);
  } else if (!strcmp(c, "bpb")) {
    const Meter m{static_cast<int>(Int(a[1])), static_cast<int>(Int(a[2]))};
    if (!ValidMeter(m)) {
      printf("bpb err meter");
    } else {
      printf("bpb");
      R(BeatsPerBar<real>(m));
    }
  } else if (!strcmp(c, "ptn") || !strcmp(c, "pt")) {
    real beats = 0.0_r;
    TimeError e;
    if (c[2] == 'n') {
      e = ParseTimeValue(static_cast<real>(Num(a[1])), &beats);
    } else {
      const Meter m{static_cast<int>(Int(a[1])), static_cast<int>(Int(a[2]))};
      const Text s = Decode(a[3]);
      e = ParseTime(s.s, s.n, &beats, m);
    }
    switch (e) {
      case TimeError::kNone: printf("%s", c); R(beats); break;
      case TimeError::kNonFinite: printf("%s err non-finite", c); break;
      case TimeError::kZeroDivision: printf("%s err zero-division", c); break;
      case TimeError::kInvalidMeter: printf("%s err meter", c); break;
      case TimeError::kZeroDenominator: printf("%s err zero-den", c); break;
      default: printf("%s err unparseable", c); break;
    }
  } else if (!strcmp(c, "scl")) {
    const Text t = Decode(a[1]);
    const int i = g_scl_n++;
    const ScalaError e = ParseScl(t.s, t.n, &g_scl[i]);
    g_scl_ok[i] = e == ScalaError::kNone;
    if (!g_scl_ok[i]) {
      printf("scl err %s", ScalaCode(e));
    } else {
      const SclFile<128>& s = g_scl[i];
      printf("scl ok ");
      PrintHexBytes(s.description.data, s.description.size);
      printf(" %d : ", s.size);
      Join(s.notes, s.size, [](real v) { printf("x%016llx", Bits(v)); });
    }
  } else if (!strcmp(c, "kbm")) {
    const Text t = Decode(a[1]);
    const int i = g_kbm_n++;
    const ScalaError e = ParseKbm(t.s, t.n, &g_kbm[i]);
    g_kbm_ok[i] = e == ScalaError::kNone;
    if (!g_kbm_ok[i]) {
      printf("kbm err %s", ScalaCode(e));
    } else {
      const KbmFile<128>& k = g_kbm[i];
      printf("kbm ok %d %d %d %d %d", k.map_size, k.first_note, k.last_note, k.middle_note, k.ref_note);
      R(k.ref_freq);
      printf(" %d : ", k.octave_degree);
      Join(k.mapping, k.map_size, [](int32_t d) {
        if (d == kKbmUnmapped) {
          printf("x");
        } else {
          printf("%d", static_cast<int>(d));
        }
      });
    }
  } else if (!strcmp(c, "tun")) {
    /* tun edo n ref idx MOVE | tun ji count r... period base idx MOVE; MOVE is none, cents c,
     * ratio r or steps k. The TypeScript's transposes return a new tuning; these move in place. */
    static Tuning<64> tu;
    int k;
    if (!strcmp(a[1], "edo")) {
      tu.InitEdo(static_cast<int>(Int(a[2])), static_cast<real>(Num(a[3])), static_cast<int>(Int(a[4])));
      k = 5;
    } else {
      const int cnt = static_cast<int>(Int(a[2]));
      static real ratios[64];
      for (int i = 0; i < cnt; ++i) ratios[i] = static_cast<real>(Num(a[3 + i]));
      tu.InitJi(ratios, cnt, static_cast<real>(Num(a[4 + cnt])), static_cast<int>(Int(a[5 + cnt])),
                static_cast<real>(Num(a[3 + cnt])));
      k = 6 + cnt;
    }
    if (!strcmp(a[k], "cents")) tu.TransposeCents(static_cast<real>(Num(a[k + 1])));
    else if (!strcmp(a[k], "ratio")) tu.TransposeRatio(static_cast<real>(Num(a[k + 1])));
    else if (!strcmp(a[k], "steps")) tu.TransposeSteps(static_cast<int>(Int(a[k + 1])));
    printf("tun %d", tu.Size());
    R(tu.PeriodCents());
    R(tu.RefFreq());
    printf(" %d :", tu.RefIndex());
    for (int m = 0; m < 128; m += 5) R(tu.FreqOf(m));
    static const double kFrac[] = {60.37, 61.5, 33.125, 99.9};
    for (double x : kFrac) R(tu.FreqOf(static_cast<real>(x)));
    R(tu.CentsOf(static_cast<real>(64.25)));
    static const int kMajor[] = {0, 2, 4, 5, 7, 9, 11};
    static const int kDegrees[] = {-9, -1, 0, 3, 7, 15};
    for (int d : kDegrees) R(DegreeFreq(tu, 60, kMajor, 7, d, 1));
  } else if (!strcmp(c, "stu")) {
    const int si = static_cast<int>(Int(a[1]));
    const int ki = static_cast<int>(Int(a[2]));
    if (!g_scl_ok[si] || (ki >= 0 && !g_kbm_ok[ki])) {
      printf("stu skip");
      return;
    }
    static ScalaTuning<128> st;
    const ScalaError e = TuningFromScala(g_scl[si], ki >= 0 ? &g_kbm[ki] : static_cast<const KbmFile<128>*>(nullptr), &st);
    if (e != ScalaError::kNone) {
      printf("stu err %s", ScalaCode(e));
      return;
    }
    printf("stu ok %d", st.size);
    R(st.period_cents);
    R(st.ref_freq);
    printf(" %d : ", st.ref_index);
    Join(st.degree_cents, st.size, [](real v) {
      if (v != v) {
        printf("nan");
      } else {
        printf("x%016llx", Bits(v));
      }
    });
    if (Int(a[3]) != 0) {
      static Tuning<128> tu;
      st.ApplyTo(&tu);
      printf(" |");
      for (int m = 0; m < 128; m += 3) R(tu.FreqOf(m));
    }
  } else if (!strcmp(c, "tnew")) {
    const Meter m{static_cast<int>(Int(a[2])), static_cast<int>(Int(a[3]))};
    Ok("tnew", g_t.Init(Num(a[1]), m));
  } else if (!strcmp(c, "tramp")) {
    Ok("tramp", g_t.TempoCurve().RampTo(Num(a[1]), Num(a[2])));
  } else if (!strcmp(c, "tstep")) {
    Ok("tstep", g_t.TempoCurve().SetBpm(Num(a[1]), Num(a[2])));
  } else if (!strcmp(c, "start")) {
    g_t.Start(Arg(a[1]));
    printf("start %s", StateName());
  } else if (!strcmp(c, "stop")) {
    g_t.Stop();
    printf("stop %s", StateName());
  } else if (!strcmp(c, "pause")) {
    g_t.Pause(Arg(a[1]));
    printf("pause %s", StateName());
  } else if (!strcmp(c, "resume")) {
    g_t.Resume(Arg(a[1]));
    printf("resume %s", StateName());
  } else if (!strcmp(c, "setbpm")) {
    Ok("setbpm", n > 2 ? g_t.SetBpm(Num(a[1]), Arg(a[2])) : g_t.SetBpm(Num(a[1])));
  } else if (!strcmp(c, "rampbpm")) {
    Ok("rampbpm", n > 3 ? g_t.RampBpm(Num(a[1]), Num(a[2]), Arg(a[3])) : g_t.RampBpm(Num(a[1]), Num(a[2])));
  } else if (!strcmp(c, "meter")) {
    const Meter m{static_cast<int>(Int(a[2])), static_cast<int>(Int(a[3]))};
    Ok("meter", g_t.SetMeter(static_cast<int>(Int(a[1])), m), "meter");
  } else if (!strcmp(c, "swing")) {
    Ok("swing", g_t.SetSwing(Num(a[1]), Num(a[2])));
  } else if (!strcmp(c, "beat")) {
    printf("beat");
    R(g_t.BeatAt(Arg(a[1])));
  } else if (!strcmp(c, "sec")) {
    printf("sec");
    R(g_t.SecondsAt(Num(a[1])));
  } else if (!strcmp(c, "pos")) {
    const TransportPosition p = g_t.Position(Arg(a[1]));
    printf("pos %lld %lld", static_cast<long long>(p.bar), static_cast<long long>(p.beat));
    R(p.phase);
  } else if (!strcmp(c, "swung")) {
    printf("swung");
    R(g_t.SwungBeat(Num(a[1])));
  } else if (!strcmp(c, "bpmat")) {
    printf("bpmat");
    R(g_t.TempoCurve().BpmAt(Num(a[1])));
  } else if (!strcmp(c, "hor")) {
    auto h = g_t.ScheduleHorizon(Num(a[1]), Arg(a[2]), Num(a[3]));
    if (!h.Ok()) {
      printf("hor err other");
      return;
    }
    static TransportTick ticks[4096];
    int k = 0;
    while (k < 4096 && h.Next(&ticks[k])) ++k;
    printf("hor %d : ", k);
    Join(ticks, k, [](const TransportTick& t) {
      printf("x%016llx x%016llx %lld", Bits(t.beat), Bits(t.seconds), static_cast<long long>(t.step));
    });
  } else if (!strcmp(c, "det")) {
    /* det pf count pcs... */
    const bool pf = Int(a[1]) != 0;
    const int k = static_cast<int>(Int(a[2]));
    int pcs[32];
    for (int i = 0; i < k; ++i) pcs[i] = static_cast<int>(Int(a[3 + i]));
    char buf[32];
    const int len = DetectChordName(pcs, k, buf, sizeof buf, pf);
    printf("det %s", len > 0 ? buf : "null");
  } else if (!strcmp(c, "ctr") || !strcmp(c, "ctrd")) {
    /* ctr scale root chordRoot typeHex | ctrd scale root degree notes */
    Scale s;
    s.Init(static_cast<int>(Int(a[2])), static_cast<ScaleType>(Int(a[1])));
    Chord ch;
    if (c[3] == 'd') {
      ch = DiatonicChord(s, static_cast<int>(Int(a[3])), static_cast<int>(Int(a[4])));
    } else {
      ChordType t = kChordUnknown;
      ChordTypeFromName(Decode(a[4]).s, &t);
      ch = MakeChord(static_cast<int>(Int(a[3])), t);
    }
    char buf[32];
    const int len = ChordToRoman(ch, s, buf, sizeof buf);
    printf("%s ", c);
    if (len == 0) {
      printf("err");
    } else {
      PrintHexBytes(buf, len);
    }
  } else if (!strcmp(c, "rtc")) {
    /* rtc scale root numeralHex */
    Scale s;
    s.Init(static_cast<int>(Int(a[2])), static_cast<ScaleType>(Int(a[1])));
    Chord ch;
    if (!RomanToChord(Decode(a[3]).s, s, &ch)) {
      printf("rtc err");
    } else {
      printf("rtc %d %s", ch.root, ChordTypeName(ch.type));
    }
  } else if (!strcmp(c, "mkv") || !strcmp(c, "mkvx")) {
    /* mkv label order then ops: t n s.. (train), a len c.. to w (addTransition), s n c.. (seed),
     * n count (next, count times) */
    static Markov<8, 512, 3> chain;
    const Text label = Decode(a[1]);
    Rng r;
    r.Init(label.s);
    chain.Init(static_cast<int>(Int(a[2])));
    printf("%s", c);
    uint8_t seq[128];
    for (int i = 3; i < n;) {
      const char op = a[i++][0];
      if (op == 'n') {
        const int k = static_cast<int>(Int(a[i++]));
        for (int j = 0; j < k; ++j) {
          uint8_t v = 0;
          if (chain.Next(r, &v)) {
            printf(" %d", v);
          } else {
            printf(" err");
          }
        }
        continue;
      }
      const int k = static_cast<int>(Int(a[i++]));
      for (int j = 0; j < k; ++j) seq[j] = static_cast<uint8_t>(Int(a[i++]));
      if (op == 't') {
        chain.Train(seq, k);
        printf(" t");
      } else if (op == 's') {
        chain.Seed(seq, k);
        printf(" s");
      } else {
        const uint8_t to = static_cast<uint8_t>(Int(a[i++]));
        const real w = static_cast<real>(Num(a[i++]));
        printf(chain.AddTransition(seq, k, to, w) ? " ok" : " err");
      }
    }
    printf(" | %u", U32(r));
  } else if (!strcmp(c, "sw") || !strcmp(c, "swd")) {
    /* sw n label leap repeat | swd n label */
    static real m[16 * 16];
    const int k = static_cast<int>(Int(a[1]));
    const Text label = Decode(a[2]);
    Rng r;
    r.Init(label.s);
    const bool ok = c[2] == 'd' ? BuildStepwiseMatrix(k, r, m)
                                : BuildStepwiseMatrix(k, r, m, static_cast<real>(Num(a[3])), static_cast<real>(Num(a[4])));
    printf("%s", c);
    if (!ok) {
      printf(" err");
    } else {
      for (int i = 0; i < k * k; ++i) R(m[i]);
    }
    printf(" | %u", U32(r));
  } else if (!strcmp(c, "ww") || !strcmp(c, "wwm") || !strcmp(c, "wwmx")) {
    /* ww n label leap repeat start steps gravity gain | wwm label n cells.. start steps gravity
     * gain; gravity is -1 for none or a count and the columns, gain is d for the default */
    static real m[16 * 16];
    int i = 1;
    int k;
    Rng r;
    if (c[2] == '\0') {
      k = static_cast<int>(Int(a[i++]));
      r.Init(Decode(a[i++]).s);
      const real leap = static_cast<real>(Num(a[i++]));
      const real repeat = static_cast<real>(Num(a[i++]));
      BuildStepwiseMatrix(k, r, m, leap, repeat);
    } else {
      r.Init(Decode(a[i++]).s);
      k = static_cast<int>(Int(a[i++]));
      for (int j = 0; j < k * k; ++j) m[j] = static_cast<real>(Num(a[i++]));
    }
    int s = static_cast<int>(Int(a[i++]));
    const int steps = static_cast<int>(Int(a[i++]));
    const int gc = static_cast<int>(Int(a[i++]));
    int gravity[16];
    for (int j = 0; j < gc; ++j) gravity[j] = static_cast<int>(Int(a[i++]));
    const bool def = a[i][0] == 'd';
    const real gain = def ? 2.0_r : static_cast<real>(Num(a[i]));
    const int* g = gc < 0 ? nullptr : gravity;
    printf("%s", c);
    for (int j = 0; j < steps; ++j) {
      s = def ? WeightedWalk(m, k, s, r, g, gc < 0 ? 0 : gc) : WeightedWalk(m, k, s, r, g, gc < 0 ? 0 : gc, gain);
      if (s < 0) {
        printf(" err");
        break;
      }
      printf(" %d", s);
    }
    printf(" | %u", U32(r));
  } else if (!strcmp(c, "rot") || !strcmp(c, "roti")) {
    /* rot n len values..: Rotate into a second array; roti: in place */
    const int k = static_cast<int>(Int(a[1]));
    const int len = static_cast<int>(Int(a[2]));
    int in[16];
    int out[16];
    for (int j = 0; j < len; ++j) in[j] = static_cast<int>(Int(a[3 + j]));
    int* dst = c[3] == 'i' ? in : out;
    const int got = Rotate(in, len, k, dst);
    printf("%s", c);
    for (int j = 0; j < got; ++j) printf(" %d", dst[j]);
  } else if (!strcmp(c, "lsys") || !strcmp(c, "lsysx")) {
    /* lsys label gens axiomHex rules, each p symHex outHex or s symHex count (outHex w)... */
    static LSystem<4096, 8> ls;
    static const char* outs[8][8];
    static real weights[8][8];
    const Text label = Decode(a[1]);
    Rng r;
    r.Init(label.s);
    const int gens = static_cast<int>(Int(a[2]));
    ls.Init();
    ls.SetAxiom(Decode(a[3]).s);
    const int rules = static_cast<int>(Int(a[4]));
    int i = 5;
    for (int k = 0; k < rules; ++k) {
      const char kind = a[i++][0];
      const char sym = Decode(a[i++]).s[0];
      if (kind == 'p') {
        ls.AddRule(sym, Decode(a[i++]).s);
      } else {
        const int count = static_cast<int>(Int(a[i++]));
        for (int j = 0; j < count; ++j) {
          outs[k][j] = Decode(a[i++]).s;
          weights[k][j] = static_cast<real>(Num(a[i++]));
        }
        ls.AddRule(sym, outs[k], weights[k], count);
      }
    }
    const bool ok = ls.Grow(gens, r);
    printf("%s ", c);
    if (!ok) {
      printf("trunc");
    } else {
      PrintHexBytes(ls.Result(), ls.Length());
    }
    printf(" | %u", U32(r));
  } else if (!strcmp(c, "arp") || !strcmp(c, "arpx")) {
    /* arp mode octaves label then ops: n count notes.. (setNotes), x count (next), r (reset) */
    static Arp<64> arp;
    Arp<64>::Params p;
    p.mode = static_cast<ArpMode>(Int(a[1]));
    p.octaves = static_cast<int>(Int(a[2]));
    arp.Init(p);
    const Text label = Decode(a[3]);
    Rng r;
    r.Init(label.s);
    printf("%s", c);
    static real notes[64];
    for (int i = 4; i < n;) {
      const char op = a[i++][0];
      if (op == 'n') {
        const int k = static_cast<int>(Int(a[i++]));
        for (int j = 0; j < k; ++j) notes[j] = static_cast<real>(Num(a[i++]));
        printf(arp.SetNotes(notes, k) ? " ok" : " err");
      } else if (op == 'x') {
        const int k = static_cast<int>(Int(a[i++]));
        for (int j = 0; j < k; ++j) {
          if (arp.Empty()) {
            printf(" err");
          } else {
            R(arp.Next(r));
          }
        }
      } else {
        arp.Reset();
        printf(" r");
      }
    }
    printf(" | %u", U32(r));
  } else if (!strcmp(c, "ca") || !strcmp(c, "cax")) {
    /* ca rule label: a random first row, then five generations */
    const Text label = Decode(a[2]);
    Rng r;
    r.Init(label.s);
    ElementaryCa<32> ca;
    ca.Init(static_cast<uint8_t>(Int(a[1])), r);
    printf("%s", c);
    for (int g = 0; g < 6; ++g) {
      printf(" ");
      for (int i = 0; i < 32; ++i) printf("%d", ca.Cell(i));
      ca.Step();
    }
    printf(" | %u", U32(r));
  } else if (!strcmp(c, "tm")) {
    /* tm bpm then ops: s beat bpm, r beat bpm, b beat, t sec, p beat */
    static TempoMap<16> tmap;
    if (!tmap.Init(Num(a[1]))) {
      printf("tm err");
      return;
    }
    printf("tm ok");
    for (int i = 2; i < n;) {
      const char op = a[i++][0];
      if (op == 's' || op == 'r') {
        const double beat = Num(a[i++]);
        const double bpm = Num(a[i++]);
        printf((op == 's' ? tmap.SetBpm(beat, bpm) : tmap.RampTo(beat, bpm)) ? " ok" : " err");
      } else if (op == 'b') {
        R(tmap.BeatToSeconds(Num(a[i++])));
      } else if (op == 't') {
        R(tmap.SecondsToBeat(Num(a[i++])));
      } else {
        R(tmap.BpmAt(Num(a[i++])));
      }
    }
  } else {
    printf("unknown %s", c);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: theory2 <commands>\n");
    return 2;
  }
  InitMatrices();
#if defined(__wasm__)
  char* text = argv[1];
#else
  FILE* f = fopen(argv[1], "rb");
  if (f == nullptr) {
    fprintf(stderr, "theory2: cannot open %s\n", argv[1]);
    return 2;
  }
  fseek(f, 0, SEEK_END);
  const long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  char* text = static_cast<char*>(malloc(static_cast<size_t>(size) + 1));
  if (fread(text, 1, static_cast<size_t>(size), f) != static_cast<size_t>(size)) return 2;
  text[size] = '\0';
  fclose(f);
#endif
  static char* toks[4096];
  for (char* line = text; *line != '\0';) {
    char* end = line;
    while (*end != '\0' && *end != '\n') ++end;
    const bool last = *end == '\0';
    *end = '\0';
    int n = 0;
    for (char* p = line; *p != '\0';) {
      while (*p == ' ') ++p;
      if (*p == '\0') break;
      toks[n++] = p;
      while (*p != '\0' && *p != ' ') ++p;
      if (*p == ' ') *p++ = '\0';
    }
    if (n > 0) {
      Run(toks, n);
      printf("\n");
    }
    if (last) break;
    line = end + 1;
  }
  return 0;
}
