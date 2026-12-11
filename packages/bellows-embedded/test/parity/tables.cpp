/*
 * Value parity for the modules that make no sound.
 *
 * A wrong euclidean pattern, scale table or chord interval is silent in
 * the sense that no audio test can hear it: the note that plays is
 * confident, plausible and wrong. This dumps the values as text so
 * tables.mjs can diff them against the TypeScript exactly, with no
 * tolerance, because integers have no excuse. The tempo map's reals print
 * as the bits of a double (see tables.mjs for how they are held).
 */
#include <stdio.h>

#include "bellows/seq/euclid.h"
#include "bellows/seq/arp.h"
#include "bellows/seq/automata.h"
#include "bellows/seq/lsystem.h"
#include "bellows/seq/markov.h"
#include "bellows/seq/tempomap.h"
#include "bellows/theory/scales.h"
#include "bellows/theory/chords.h"
#include "bellows/theory/notes.h"
#include "bellows/io/midi_parse.h"

namespace {

/* A real as name=x and the 16 hex digits of its double, or name=nan, the form tables.mjs compares
 * the tempo map in. */
void Real(const char* name, double v) {
  union {
    double d;
    unsigned long long u;
  } x;
  x.d = v;
  if (v != v) {
    printf(" %s=nan", name);
  } else {
    printf(" %s=x%016llx", name, x.u);
  }
}

/* Every Scale method over one rooted scale. A degrees() span with base kOwn uses the overload that
 * takes the scale's own octave. */
constexpr int kOwn = -1000;
void ScaleRows(const char* label, int type, const bellows::Scale& s) {
  printf("scaleinfo %s %d pc=%d len=%d\n", label, type, s.RootPc(), s.Length());
  printf("scaledeg %s %d", label, type);
  for (int d = -10; d <= 20; ++d) printf(" %d", s.DegreeToMidi(d));
  printf("\n");
  static const int kOct[] = {-1, 0, 3, 9};
  static const int kDeg[] = {-8, -1, 0, 1, 7, 13};
  printf("scaleoct %s %d", label, type);
  for (int o : kOct) {
    for (int d : kDeg) printf(" %d", s.DegreeToMidi(d, o));
  }
  printf("\n");
  printf("scalein %s %d ", label, type);
  for (int m = -24; m < 144; ++m) printf("%d", s.Contains(m) ? 1 : 0);
  printf("\n");
  printf("scaleq %s %d", label, type);
  for (int m = -14; m <= 14; ++m) printf(" %d", s.Quantize(m));
  for (int m = 50; m <= 75; ++m) printf(" %d", s.Quantize(m));
  printf("\n");
  static const int kSpans[][2] = {{2, kOwn}, {1, 2}, {0, kOwn}, {3, -1}, {-1, kOwn}};
  printf("scaledegs %s %d", label, type);
  for (const auto& sp : kSpans) {
    int buf[64];
    const int n = sp[1] == kOwn ? s.Degrees(sp[0], buf, 64) : s.Degrees(sp[0], buf, 64, sp[1]);
    printf(" |");
    for (int i = 0; i < n; ++i) printf(" %d", buf[i]);
  }
  printf("\n");
}

/* One tempo map edit: 's' SetBpm, 'r' RampTo. */
struct TempoOp {
  char kind;
  double beat;
  double bpm;
};

/* One parse, every field the kind defines, and whether a refused parse left *out alone. */
void MidiRow(const uint8_t* b, int len) {
  bellows::midi::MidiMessage out;
  out.kind = bellows::midi::Kind::kNone;
  out.channel = 0xee;
  out.data1 = 0xee;
  out.data2 = 0xee;
  out.bend14 = 0xeeee;
  const bool ok = bellows::midi::Parse(b, len, &out);
  printf("midi");
  if (len == 0) printf(" -");
  for (int i = 0; i < len; ++i) printf(" %02x", b[i]);
  if (!ok) {
    const bool untouched = out.kind == bellows::midi::Kind::kNone && out.channel == 0xee && out.data1 == 0xee &&
                           out.data2 == 0xee && out.bend14 == 0xeeee;
    printf(" -> none%s\n", untouched ? "" : " (the refused parse wrote *out)");
    return;
  }
  using bellows::midi::Kind;
  switch (out.kind) {
    case Kind::kNoteOn: printf(" -> noteOn ch=%d note=%d velocity=%d\n", out.channel, out.data1, out.data2); break;
    case Kind::kNoteOff: printf(" -> noteOff ch=%d note=%d velocity=%d\n", out.channel, out.data1, out.data2); break;
    case Kind::kKeyPressure: printf(" -> keyPressure ch=%d note=%d value=%d\n", out.channel, out.data1, out.data2); break;
    case Kind::kControlChange:
      printf(" -> controlChange ch=%d controller=%d value=%d\n", out.channel, out.data1, out.data2);
      break;
    case Kind::kProgramChange: printf(" -> programChange ch=%d program=%d\n", out.channel, out.data1); break;
    case Kind::kChannelPressure: printf(" -> channelPressure ch=%d value=%d\n", out.channel, out.data2); break;
    case Kind::kPitchBend:
      printf(" -> pitchBend ch=%d value=%d bend=%.13f\n", out.channel, out.bend14, static_cast<double>(out.Bend()));
      break;
    default: printf(" -> kind %d\n", static_cast<int>(out.kind)); break;
  }
}

}  // namespace

int main() {
  /* Euclid across the whole useful space. */
  for (int steps = 1; steps <= 16; ++steps) {
    for (int pulses = 0; pulses <= steps; ++pulses) {
      bellows::Euclid<32> e;
      e.Init();
      if (!e.Generate(pulses, steps)) { printf("euclid %d %d REJECT\n", pulses, steps); continue; }
      printf("euclid %d %d ", pulses, steps);
      for (int i = 0; i < steps; ++i) printf("%d", e.At(i) ? 1 : 0);
      printf("\n");
    }
  }
  /* Euclid rotation. */
  for (int rot = -3; rot <= 3; ++rot) {
    bellows::Euclid<32> e;
    e.Init();
    e.Generate(3, 8, rot);
    printf("euclidrot %d ", rot);
    for (int i = 0; i < 8; ++i) printf("%d", e.At(i) ? 1 : 0);
    printf("\n");
  }
  /* Every scale table. */
  for (int t = 0; t < bellows::kScaleCount; ++t) {
    const uint8_t* st = bellows::ScaleSteps(static_cast<bellows::ScaleType>(t));
    const int n = bellows::ScaleLength(static_cast<bellows::ScaleType>(t));
    printf("scale %d %s ", t, bellows::kScaleNames[t]);
    for (int i = 0; i < n; ++i) printf("%d ", static_cast<int>(st[i]));
    printf("\n");
  }
  /* Every chord table. */
  for (int t = 0; t < bellows::kChordCount; ++t) {
    const int8_t* st = bellows::ChordTypeSteps(static_cast<bellows::ChordType>(t));
    const int n = bellows::ChordTypeLength(static_cast<bellows::ChordType>(t));
    printf("chord %d ", t);
    for (int i = 0; i < n; ++i) printf("%d ", static_cast<int>(st[i]));
    printf("\n");
  }
  /* Note parsing and naming round trip. */
  static const char* kNames[] = {"C4", "C#4", "Db-1", "g3", "A0", "B8", "Fx", "H4"};
  for (const char* n : kNames) printf("parsenote %s %d\n", n, bellows::ParseNote(n));
  for (int m = 0; m <= 127; m += 7) {
    char buf[8];
    bellows::NoteName(m, buf, sizeof(buf));
    printf("notename %d %s\n", m, buf);
  }
  /* Elementary CA, the classic rules. */
  static const uint8_t kRules[] = {30, 90, 110, 150};
  for (uint8_t rule : kRules) {
    bellows::ElementaryCa<32> ca;
    ca.Init(rule);
    for (int g = 0; g < 8; ++g) {
      printf("ca %d %d ", static_cast<int>(rule), g);
      for (int i = 0; i < ca.Width(); ++i) printf("%d", ca.Cell(i));
      printf("\n");
      ca.Step();
    }
  }
  /* Arp traversal for every mode. */
  static const float kNotes[] = {60.0f, 64.0f, 67.0f};
  const char* kModeName[] = {"up", "down", "updown", "downup", "random", "order"};
  for (int m = 0; m < 6; ++m) {
    if (m == 4) continue; /* random draws from an rng, compared separately */
    bellows::Arp<16> a;
    bellows::Arp<16>::Params p;
    p.mode = static_cast<bellows::ArpMode>(m);
    p.octaves = 2;
    a.Init(p);
    a.SetNotes(kNotes, 3);
    printf("arp %s ", kModeName[m]);
    for (int i = 0; i < 12; ++i) printf("%d ", static_cast<int>(a.Next()));
    printf("\n");
  }
  /*
   * L-systems. Every other ported seq/ module was compared here from the
   * start and this one was not, so the rewrite was carried, built into
   * s9m_seq and quoted in the size tables without ever being diffed
   * against its source of truth. A rewrite that diverges is silent in
   * exactly the way this file exists to catch.
   *
   * kMaxLen is 512 so nothing below truncates. Truncation is a C++-only
   * behaviour with no JS counterpart, so it is not a parity question and
   * is not asked here.
   */
  {
    struct Case {
      const char* name;
      const char* axiom;
      const char* syms;
      const char* reps[3];
      int rules;
      int gens;
    };
    static const Case kCases[] = {
        /* Algae, the system whose whole point is that the generation is
         * built from the old string and never from itself. Lengths follow
         * Fibonacci only if the rewrite is parallel. */
        {"algae", "A", "AB", {"AB", "A", nullptr}, 2, 8},
        /* Two rules that feed each other, so an order-dependent rewrite
         * diverges within two generations. */
        {"cross", "AB", "AB", {"BA", "AAB", nullptr}, 2, 5},
        /* Symbols with no rule pass through, including brackets. */
        {"through", "A[B]C+A", "A", {"AB", nullptr, nullptr}, 1, 4},
        /* An empty replacement erases its symbol. */
        {"erase", "ABABA", "AB", {"AB", "", nullptr}, 2, 4},
        /* Koch-style turtle string, the classic growth shape. */
        {"koch", "F", "F", {"F+F-F-F+F", nullptr, nullptr}, 1, 3},
    };
    for (const Case& c : kCases) {
      for (int g = 0; g <= c.gens; ++g) {
        bellows::LSystem<512, 8> ls;
        ls.Init();
        ls.SetAxiom(c.axiom);
        for (int r = 0; r < c.rules; ++r) ls.AddRule(c.syms[r], c.reps[r]);
        const bool ok = ls.Grow(g);
        printf("lsys %s %d %d %d %s\n", c.name, g, ok ? 1 : 0, ls.Length(), ls.Result());
      }
    }
    /* MapToDegrees, including the rest sentinel and skipped structure. */
    {
      bellows::LSystem<512, 8> ls;
      ls.Init();
      ls.SetAxiom("A");
      ls.AddRule('A', "AB[C]");
      ls.AddRule('B', "A-C");
      ls.Grow(4);
      static const char kSyms[] = "ABC";
      static const int8_t kDegrees[] = {0, 2, bellows::kRestDegree};
      int8_t out[512];
      const int n = bellows::MapToDegrees(ls.Result(), kSyms, kDegrees, out, 512);
      printf("lsysdeg %d ", n);
      for (int i = 0; i < n; ++i) printf("%d ", static_cast<int>(out[i]));
      printf("\n");
    }
  }
  /*
   * Markov chains, which are the reason this file exists stated in one
   * module: a wrong transition table plays a confident, plausible, wrong
   * melody and no audio test can hear it.
   *
   * The C++ is a rewrite rather than a transcription (the JS keys contexts
   * by JSON string into an unbounded Map), so there is more to get wrong
   * here than anywhere else in this file, and two properties beyond the
   * numbers have to hold. The whole table is dumped, per order, in the
   * order contexts were first recorded, so the comparison sees the
   * FIRST-SEEN ordering of each distribution: reordering the same weights
   * picks a different symbol from the same draw and is otherwise
   * invisible. And the walk is dumped separately so the backoff from order
   * k down to 0 is compared step by step.
   *
   * The draw itself is compared, unlike the arp's random mode and the
   * L-system's stochastic rules, which are excluded here because they draw
   * from an rng. That is possible because Markov::NextWith takes the
   * uniform instead of drawing it, so both sides can be handed the same r.
   * Every r below is a multiple of 1/16 and every weight is a small
   * integer, so r * total and the subtraction chain are exact in float and
   * in double alike and no rounding can reach the comparison. Going
   * through an Rng instead would compare the generator's float rounding,
   * which is the property the fxin rows in parity.mjs already pin.
   *
   * Truncation is a C++-only behaviour with no JS counterpart, so it is
   * not a parity question and is not asked; kMaxContexts is 24 here, above
   * the 21 that the widest case can reach.
   */
  {
    using Chain = bellows::Markov<4, 24, 2>;
    /* (2i + 1) / 16: exactly representable, and no odd numerator can land
     * on a cumulative boundary of the cases below, whose totals are 2, 3,
     * 4, 5 and 10. That is what kEdge is for. */
    static const float kDraws[] = {0.0625f, 0.1875f, 0.3125f, 0.4375f,
                                   0.5625f, 0.6875f, 0.8125f, 0.9375f};
    /* Draws that land EXACTLY on a boundary of the kEdge chain, whose
     * every distribution sums to 16. Without them the comparison cannot
     * tell `x <= 0` from `x < 0`, which is the one line where the two
     * implementations must agree on a tie and where an off-by-one in the
     * walk is otherwise invisible: watched failing on that mutation. */
    static const float kEdgeDraws[] = {0.25f,  0.5f,   0.75f,  0.125f,
                                       0.375f, 0.625f, 0.875f, 0.5f};

    auto dump = [](const char* name, Chain& chain) {
      printf("mkvinfo %s %d %d\n", name, chain.Order(), chain.Contexts());
      for (int k = 0; k <= chain.Order(); ++k) {
        for (int i = 0; i < chain.Contexts(); ++i) {
          const Chain::Context& c = chain.ContextAt(i);
          if (static_cast<int>(c.order) != k) continue;
          uint8_t ctx[2] = {0, 0};
          Chain::Unpack(c.key, c.order, ctx);
          printf("mkvtab %s %d ", name, k);
          if (k == 0) {
            printf("-");
          } else {
            for (int j = 0; j < k; ++j) printf("%d", static_cast<int>(ctx[j]));
          }
          printf(" %d", static_cast<int>(c.count));
          for (int j = 0; j < c.count; ++j) {
            printf(" %d %.6f", static_cast<int>(c.next[j]), static_cast<double>(c.weight[j]));
          }
          printf("\n");
        }
      }
    };

    auto walk = [](const char* name, Chain& chain, const uint8_t* seed, int seed_n,
                   const float* draws) {
      chain.Seed(seed, seed_n);
      for (int i = 0; i < 8; ++i) {
        uint8_t v = 0;
        const bool ok = chain.NextWith(draws[i], &v);
        printf("mkvwalk %s %d %.4f %d %d\n", name, i, static_cast<double>(draws[i]), ok ? 1 : 0,
               ok ? static_cast<int>(v) : -1);
      }
    };

    /* A ten symbol tune over a four symbol alphabet, trained at order 1
     * and again at order 2, so the same data is compared at both depths. */
    static const uint8_t kTune[] = {0, 1, 0, 2, 1, 0, 1, 2, 2, 0};
    static const uint8_t kSeed01[] = {0, 1};
    {
      Chain c;
      c.Init(1);
      c.Train(kTune, 10);
      dump("o1", c);
      walk("o1", c, kSeed01, 2, kDraws);
    }
    {
      Chain c;
      c.Init(2);
      c.Train(kTune, 10);
      dump("o2", c);
      walk("o2", c, kSeed01, 2, kDraws);
    }
    /* Weights accumulated by hand, including a repeated pair, which is the
     * only path that adds into an existing entry rather than appending. */
    {
      Chain c;
      c.Init(2);
      static const uint8_t a0[] = {0};
      static const uint8_t a01[] = {0, 1};
      c.AddTransition(a0, 1, 1, 1.0f);
      c.AddTransition(a0, 1, 1, 1.0f);
      c.AddTransition(a0, 1, 2, 3.0f);
      c.AddTransition(a01, 2, 2, 1.0f);
      c.AddTransition(a01, 2, 3, 2.0f);
      c.AddTransition(a0, 0, 0, 1.0f);
      c.AddTransition(a0, 0, 3, 4.0f);
      dump("add", c);
      walk("add", c, a01, 2, kDraws);
    }
    /*
     * The backoff, on purpose. Trained on three symbols only, then seeded
     * with a context that exists at no order, so the first step falls from
     * 2 to 1 and the second falls all the way to the order-0 distribution.
     */
    {
      Chain c;
      c.Init(2);
      static const uint8_t kShort[] = {3, 0, 1};
      static const uint8_t kUnseen[] = {2, 0};
      c.Train(kShort, 3);
      dump("bko", c);
      walk("bko", c, kUnseen, 2, kDraws);
    }
    /* An untrained chain answers nothing, where the JS throws. */
    {
      Chain c;
      c.Init(2);
      dump("empty", c);
      walk("empty", c, kSeed01, 2, kDraws);
    }
    /*
     * Every distribution sums to 16, so a draw that is a multiple of 1/16
     * can leave the running total at exactly zero. Walked from the empty
     * context, the first three draws each land on a boundary.
     */
    {
      Chain c;
      c.Init(1);
      static const uint8_t e0[] = {0};
      static const uint8_t e1[] = {1};
      static const uint8_t e2[] = {2};
      static const uint8_t e3[] = {3};
      c.AddTransition(e0, 0, 0, 4.0f);
      c.AddTransition(e0, 0, 1, 12.0f);
      c.AddTransition(e0, 1, 1, 8.0f);
      c.AddTransition(e0, 1, 2, 8.0f);
      c.AddTransition(e1, 1, 0, 12.0f);
      c.AddTransition(e1, 1, 3, 4.0f);
      c.AddTransition(e2, 1, 2, 16.0f);
      c.AddTransition(e3, 1, 3, 16.0f);
      dump("edge", c);
      walk("edge", c, e0, 0, kEdgeDraws);
    }
  }
  /* Scale methods: every scale from MIDI 60, then roots by number and by name over six scales. */
  {
    printf("scalecount %d\n", static_cast<int>(bellows::kScaleCount));
    for (int t = 0; t < bellows::kScaleCount; ++t) {
      bellows::Scale s;
      s.Init(60, static_cast<bellows::ScaleType>(t));
      ScaleRows("i:60", t, s);
    }
    static const char* kLookups[] = {"major", "Major", "minor pentatonic", "harmonic  minor", "", "nope", "chromatic"};
    for (const char* name : kLookups) {
      bellows::ScaleType t;
      printf("scalename '%s' -> %d\n", name, bellows::ScaleFromName(name, &t) ? static_cast<int>(t) : -1);
    }
    static const char* kSix[] = {"major", "minor pentatonic", "whole tone", "chromatic", "octatonic half-whole", "blues"};
    static const int kNumbers[] = {0, 7, 11, 12, 61, 127, -1, -13};
    static const char* kRoots[] = {"F#", "Bb", "C4", "Db-1", "g#7", "b", "Cb", "B#3", "E##", "Fbb2", "c-0", "H", "", "C#x", "4C"};
    for (const char* name : kSix) {
      bellows::ScaleType t;
      if (!bellows::ScaleFromName(name, &t)) {
        printf("scalename '%s' -> -1\n", name);
        continue;
      }
      for (int root : kNumbers) {
        char label[16];
        snprintf(label, sizeof(label), "i:%d", root);
        bellows::Scale s;
        s.Init(root, t);
        ScaleRows(label, static_cast<int>(t), s);
      }
      for (const char* root : kRoots) {
        char label[16];
        snprintf(label, sizeof(label), "n:%s", root);
        bellows::Scale s;
        if (!s.InitFromName(root, t)) {
          printf("scaleinfo %s %d invalid\n", label, static_cast<int>(t));
          continue;
        }
        ScaleRows(label, static_cast<int>(t), s);
      }
    }
  }
  /* Tempo maps, the closed form beat/second conversion through steps and ramps, every real as the
   * bits of a double. The last seven cases each try one edit the TypeScript refuses. */
  {
    const double nan = __builtin_nan("");
    const double inf = __builtin_inf();
    static const TempoOp kRamp[] = {{'r', 8, 180}};
    static const TempoOp kDown[] = {{'r', 4, 70}, {'s', 6, 90}, {'r', 10, 90}, {'r', 14, 90.000000008}};
    static const TempoOp kSteps[] = {{'s', 2, 150}, {'s', 3.5, 60}, {'r', 7, 200}, {'r', 9, 50}, {'s', 12, 133.3}};
    static const TempoOp kEdit[] = {{'r', 8, 60}, {'s', 4, 90}, {'r', 8, 240}, {'s', 0, 100}};
    static const TempoOp kBefore[] = {{'s', -4, 80}, {'r', -1, 160}, {'r', 6, 100}};
    const TempoOp bad[] = {{'s', 4, 0}, {'s', 4, -10}, {'r', 4, nan}, {'s', nan, 100}, {'s', inf, 100}, {'s', 4, inf}, {'r', -inf, 90}};
    struct Case {
      const char* name;
      double bpm;
      const TempoOp* ops;
      int n;
    };
    const Case cases[] = {
        {"ramp", 120, kRamp, 1},     {"down", 140, kDown, 4},     {"steps", 100, kSteps, 5},   {"edit", 120, kEdit, 4},
        {"before", 120, kBefore, 3}, {"bad0", 120, bad + 0, 1},   {"bad1", 120, bad + 1, 1},   {"bad2", 120, bad + 2, 1},
        {"bad3", 120, bad + 3, 1},   {"bad4", 120, bad + 4, 1},   {"bad5", 120, bad + 5, 1},   {"bad6", 120, bad + 6, 1},
    };
    for (const Case& c : cases) {
      bellows::TempoMap<8> tm;
      tm.Init(c.bpm);
      for (int i = 0; i < c.n; ++i) {
        const TempoOp& o = c.ops[i];
        const bool ok = o.kind == 's' ? tm.SetBpm(o.beat, o.bpm) : tm.RampTo(o.beat, o.bpm);
        printf("temposet %s %c", c.name, o.kind);
        Real("beat", o.beat);
        Real("bpm", o.bpm);
        printf(" -> %s\n", ok ? "ok" : "refused");
      }
      const bool full = c.name[0] != 'b' || c.name[1] == 'e';
      for (int q = -12; q <= 64; q += full ? 1 : 19) {
        printf("tempo %s %d", c.name, q);
        Real("s", static_cast<double>(tm.BeatToSeconds(q * 0.25)));
        Real("bpm", static_cast<double>(tm.BpmAt(q * 0.25)));
        printf("\n");
      }
      for (int q = -8; q <= 80; q += full ? 1 : 22) {
        printf("tempoinv %s %d", c.name, q);
        Real("beat", static_cast<double>(tm.SecondsToBeat(q * 0.125)));
        printf("\n");
      }
    }
  }
  /*
   * MIDI parsing: every status byte, with four data patterns (high bits set in one), at lengths 1
   * to 4; the empty input; then sequences a stream carries: real-time bytes inside a message,
   * running status (data with no status byte), system exclusive and system common messages, and
   * packets holding more than one message.
   */
  {
    static const uint8_t kData[4][3] = {{60, 100, 5}, {188, 255, 18}, {0, 0, 0}, {127, 127, 127}};
    MidiRow(kData[0], 0);
    for (int status = 0; status < 256; ++status) {
      for (const auto& d : kData) {
        const uint8_t b[4] = {static_cast<uint8_t>(status), d[0], d[1], d[2]};
        for (int len = 1; len <= 4; ++len) MidiRow(b, len);
      }
    }
    static const uint8_t kSeq[][8] = {
        {4, 0x90, 0xf8, 60, 100},
        {4, 0x90, 60, 0xf8, 100},
        {4, 0xb0, 0xfe, 7, 100},
        {3, 0xe0, 0xfa, 0x40},
        {4, 0xf8, 0x90, 60, 100},
        {2, 60, 100},
        {1, 0x40},
        {6, 0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7},
        {7, 0xf0, 0x43, 0x12, 0x90, 0x3c, 0x64, 0xf7},
        {3, 0xf7, 0x90, 60},
        {2, 0xf1, 0x23},
        {3, 0xf2, 0x10, 0x20},
        {2, 0xf3, 0x05},
        {1, 0xf6},
        {6, 0xc5, 3, 4, 5, 6, 7},
        {6, 0x9f, 60, 100, 0x8f, 60, 0},
    };
    for (const auto& s : kSeq) MidiRow(s + 1, s[0]);
  }
  return 0;
}
