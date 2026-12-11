/* Transcription of src/seq/pattern.ts. Step-indexed pattern combinators.
 *
 * A pattern is a pull-based At(step) over an integer step plus a cycle
 * length, nothing more: no timeline queries, no fractional spans. Every
 * transform is defined in whole steps:
 *
 *   Fast(n, p)       samples every nth step, cycle length ceil(len / n)
 *   Slow(n, p)       holds each value for n steps, cycle length len * n
 *   Rev(p)           reverses within each cycle
 *   Rotate(p, n)     shifts the pattern left by n steps
 *   Every(n, fn, p)  applies fn(p) on every nth cycle
 *   Sometimes(...)   applies fn to a value with a seeded mask, drawn once
 *                    per cycle position so the pattern stays re-queryable
 *
 * The TypeScript builds closures; here each combinator is a small value
 * type that holds its input by value and is composed at compile time, so
 * Rev(Fast(2, FromArray(kNotes))) is a few integers and a pointer, and At
 * inlines to the arithmetic. Every pattern has Value (the type At returns),
 * At(step), Length() and Ok(). Steps and lengths are int64_t, so step
 * arithmetic (fast multiplies, slow and every divide) cannot overflow at
 * any count a sequencer reaches; the TypeScript's are doubles, exact to
 * 2^53, and the two agree everywhere below that.
 *
 * Where the TypeScript throws (an empty array, n < 1, prob outside [0, 1])
 * the pattern is built anyway with a safe stand-in (n = 1, an empty
 * pattern answering Value()) and Ok() reports false, for it and for every
 * pattern built on it. Check Ok() once after composing.
 *
 * Storage. FromArray is a view: the caller's array must outlive the
 * pattern, where the TypeScript copies it. Seq copies, into a FixedPattern
 * sized at compile time from its arguments. Gates reads the caller's bits
 * through the TypeScript's truthiness test (0, -0 and NaN are off). Stack
 * returns a Layers value per step, one entry per input, where the
 * TypeScript returns an array. Sometimes keeps its mask inline in
 * kMaxLen bits, a template parameter. Nothing allocates. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "bellows/config.h"
#include "bellows/core/prng.h"

namespace bellows {
namespace pattern_detail {

/* The TypeScript's ((i % n) + n) % n. n > 0. */
inline int64_t Mod(int64_t i, int64_t n) { return ((i % n) + n) % n; }

/* Math.floor(a / b) for b > 0, which C's truncating division is not. */
inline int64_t FloorDiv(int64_t a, int64_t b) {
  const int64_t q = a / b;
  return (a % b != 0 && a < 0) ? q - 1 : q;
}

inline int64_t Gcd(int64_t a, int64_t b) {
  while (b != 0) {
    const int64_t t = a % b;
    a = b;
    b = t;
  }
  return a;
}

/* JavaScript truthiness for a number: 0, -0 and NaN are false. */
template <class T>
inline bool Truthy(const T& v) {
  return v == v && v != 0;
}

/* Seq's argument traits, without <type_traits>: a scalar is one value, a
 * C array of K values is K values. */
template <class A>
struct SeqArg {
  using Element = A;
  static constexpr int kCount = 1;
  template <class Out>
  static void Put(const A& a, Out* out, int* n) { out[(*n)++] = static_cast<Out>(a); }
};
template <class U, size_t K>
struct SeqArg<U[K]> {
  using Element = U;
  static constexpr int kCount = static_cast<int>(K);
  template <class Out>
  static void Put(const U (&a)[K], Out* out, int* n) {
    for (size_t i = 0; i < K; ++i) out[(*n)++] = static_cast<Out>(a[i]);
  }
};

template <class... A>
struct SeqCount;
template <>
struct SeqCount<> {
  static constexpr int kValue = 0;
};
template <class A, class... Rest>
struct SeqCount<A, Rest...> {
  static constexpr int kValue = SeqArg<A>::kCount + SeqCount<Rest...>::kValue;
};

}  // namespace pattern_detail

/* A view over the caller's array, the TypeScript's fromArray. */
template <class T>
class ArrayPattern {
 public:
  using Value = T;
  ArrayPattern(const T* values, int64_t count) : v_(values), n_(values != nullptr && count > 0 ? count : 0) {}
  T At(int64_t step) const { return n_ > 0 ? v_[pattern_detail::Mod(step, n_)] : T(); }
  int64_t Length() const { return n_; }
  bool Ok() const { return n_ > 0; }

 private:
  const T* v_;
  int64_t n_;
};

template <class T>
inline ArrayPattern<T> FromArray(const T* values, int64_t count) {
  return ArrayPattern<T>(values, count);
}

template <class T, size_t N>
inline ArrayPattern<T> FromArray(const T (&values)[N]) {
  return ArrayPattern<T>(values, static_cast<int64_t>(N));
}

/* A cycle that owns its values, built by Seq. */
template <class T, int N>
class FixedPattern {
 public:
  using Value = T;
  static_assert(N >= 0, "FixedPattern size");
  T At(int64_t step) const { return N > 0 ? v_[pattern_detail::Mod(step, N)] : T(); }
  int64_t Length() const { return N; }
  bool Ok() const { return N > 0; }

  /* Filled by Seq. One spare slot so an empty Seq still has an array. */
  T v_[N > 0 ? N : 1];
};

/*
 * A cycle from values in order. C arrays among the arguments are flattened
 * one level, so with `const int kTwoThree[] = {2, 3};` the call
 * Seq(1, kTwoThree, 4) is the four-step cycle 1 2 3 4. The value type is
 * the first argument's (or its element type); the others convert to it.
 * Seq() with no arguments does not compile, where the TypeScript throws.
 */
template <class A0, class... A>
inline FixedPattern<typename pattern_detail::SeqArg<A0>::Element,
                    pattern_detail::SeqCount<A0, A...>::kValue>
Seq(const A0& a0, const A&... rest) {
  using T = typename pattern_detail::SeqArg<A0>::Element;
  FixedPattern<T, pattern_detail::SeqCount<A0, A...>::kValue> p;
  int n = 0;
  pattern_detail::SeqArg<A0>::Put(a0, p.v_, &n);
  /* Each remaining argument goes in through its own traits, in order. */
  int expand[] = {0, (pattern_detail::SeqArg<A>::Put(rest, p.v_, &n), 0)...};
  (void)expand;
  return p;
}

/* A gate cycle over the caller's array: truthy values are 1, others 0. */
template <class T>
class GatesPattern {
 public:
  using Value = int;
  GatesPattern(const T* bits, int64_t count) : v_(bits), n_(bits != nullptr && count > 0 ? count : 0) {}
  int At(int64_t step) const {
    return n_ > 0 && pattern_detail::Truthy(v_[pattern_detail::Mod(step, n_)]) ? 1 : 0;
  }
  int64_t Length() const { return n_; }
  bool Ok() const { return n_ > 0; }

 private:
  const T* v_;
  int64_t n_;
};

template <class T>
inline GatesPattern<T> Gates(const T* bits, int64_t count) {
  return GatesPattern<T>(bits, count);
}

template <class T, size_t N>
inline GatesPattern<T> Gates(const T (&bits)[N]) {
  return GatesPattern<T>(bits, static_cast<int64_t>(N));
}

/* One value per layer of a Stack. */
template <class T, int N>
struct Layers {
  T v[N];
  const T& operator[](int i) const { return v[i]; }
  T& operator[](int i) { return v[i]; }
  static constexpr int Count() { return N; }
};

namespace pattern_detail {
/* The layers of a Stack, held by value, without std::tuple. */
template <class... Ps>
struct StackStore;
template <class P>
struct StackStore<P> {
  explicit StackStore(const P& h) : head(h) {}
  P head;
  template <class T>
  void Fill(int64_t step, T* out) const { out[0] = head.At(step); }
  int64_t Lcm(int64_t acc) const { return Combine(acc, head.Length()); }
  bool Ok() const { return head.Ok(); }
  static int64_t Combine(int64_t acc, int64_t len) {
    if (len <= 0) return 0;
    return (acc / Gcd(acc, len)) * len;
  }
};
template <class P, class... Rest>
struct StackStore<P, Rest...> {
  StackStore(const P& h, const Rest&... r) : head(h), rest(r...) {}
  P head;
  StackStore<Rest...> rest;
  template <class T>
  void Fill(int64_t step, T* out) const {
    out[0] = head.At(step);
    rest.Fill(step, out + 1);
  }
  int64_t Lcm(int64_t acc) const { return rest.Lcm(StackStore<P>::Combine(acc, head.Length())); }
  bool Ok() const { return head.Ok() && rest.Ok(); }
};
}  // namespace pattern_detail

/* Layered patterns: one value per input at each step, the cycle length the
 * least common multiple of the inputs' lengths. */
template <class P0, class... Ps>
class StackPattern {
 public:
  static constexpr int kLayers = 1 + static_cast<int>(sizeof...(Ps));
  using Value = Layers<typename P0::Value, kLayers>;
  explicit StackPattern(const P0& p0, const Ps&... ps) : store_(p0, ps...) {
    length_ = store_.Lcm(1);
  }
  Value At(int64_t step) const {
    Value v;
    store_.Fill(step, v.v);
    return v;
  }
  int64_t Length() const { return length_; }
  bool Ok() const { return length_ > 0 && store_.Ok(); }

 private:
  pattern_detail::StackStore<P0, Ps...> store_;
  int64_t length_ = 0;
};

template <class P0, class... Ps>
inline StackPattern<P0, Ps...> Stack(const P0& p0, const Ps&... ps) {
  return StackPattern<P0, Ps...>(p0, ps...);
}

/* fn(p) on cycles 0, n, 2n, ...; p elsewhere. */
template <class P, class Q>
class EveryPattern {
 public:
  using Value = typename P::Value;
  EveryPattern(int64_t n, const P& p, const Q& transformed)
      : n_(n >= 1 ? n : 1), ok_(n >= 1), p_(p), t_(transformed) {}
  Value At(int64_t step) const {
    const int64_t len = p_.Length();
    if (len <= 0) return p_.At(step);
    const int64_t cycle = pattern_detail::FloorDiv(step, len);
    return pattern_detail::Mod(cycle, n_) == 0 ? t_.At(step) : p_.At(step);
  }
  int64_t Length() const { return p_.Length(); }
  bool Ok() const { return ok_ && p_.Ok() && t_.Ok(); }

 private:
  int64_t n_;
  bool ok_;
  P p_;
  Q t_;
};

/* fn takes the pattern and returns a pattern of the same Value, the
 * TypeScript's (p) => StepPattern; a generic lambda is the usual form:
 * Every(2, [](auto q) { return Rev(q); }, p). */
template <class P, class F>
inline auto Every(int64_t n, F fn, const P& p) -> EveryPattern<P, decltype(fn(p))> {
  return EveryPattern<P, decltype(fn(p))>(n, p, fn(p));
}

/* fn(value) where the seeded mask says so, the value untouched elsewhere. */
template <class P, class F, int kMaxLen>
class SometimesPattern {
 public:
  using Value = typename P::Value;
  static_assert(kMaxLen >= 1, "Sometimes needs room for one cycle position");

  SometimesPattern(real prob, F fn, const P& p, Rng& rng) : p_(p), fn_(fn) {
    for (int i = 0; i < kWords; ++i) mask_[i] = 0u;
    len_ = p_.Length();
    /* The TypeScript's test, NaN included: NaN passes it and then never
     * applies, because no draw is below NaN. */
    ok_ = !(prob < 0.0_r || prob > 1.0_r) && len_ <= kMaxLen;
    if (prob < 0.0_r || prob > 1.0_r) return; /* the TypeScript throws before drawing */
    /* One draw per cycle position, rng.chance(prob). Every draw is taken
     * even past kMaxLen, so the Rng ends where the browser's does. */
    for (int64_t i = 0; i < len_; ++i) {
      const bool hit = rng.Next() < prob;
      if (hit && i < kMaxLen) mask_[i >> 5] |= 1u << (i & 31);
    }
  }
  Value At(int64_t step) const {
    if (len_ <= 0) return p_.At(step);
    const int64_t i = pattern_detail::Mod(step, len_);
    const bool hit = i < kMaxLen && ((mask_[i >> 5] >> (i & 31)) & 1u) != 0u;
    return hit ? fn_(p_.At(step)) : p_.At(step);
  }
  int64_t Length() const { return len_; }
  bool Ok() const { return ok_ && p_.Ok(); }

 private:
  static constexpr int kWords = (kMaxLen + 31) / 32;
  P p_;
  F fn_;
  uint32_t mask_[kWords];
  int64_t len_ = 0;
  bool ok_ = false;
};

/* Sometimes<64>(0.5, [](int v) { return v + 12; }, p, rng). kMaxLen is the
 * longest cycle the mask holds; a longer pattern is not Ok. */
template <int kMaxLen, class P, class F>
inline SometimesPattern<P, F, kMaxLen> Sometimes(real prob, F fn, const P& p, Rng& rng) {
  return SometimesPattern<P, F, kMaxLen>(prob, fn, p, rng);
}

/* Decimation: every nth step, cycle length max(1, ceil(len / n)). */
template <class P>
class FastPattern {
 public:
  using Value = typename P::Value;
  FastPattern(int64_t n, const P& p) : n_(n >= 1 ? n : 1), ok_(n >= 1), p_(p) {}
  Value At(int64_t step) const { return p_.At(step * n_); }
  int64_t Length() const {
    const int64_t len = p_.Length();
    const int64_t c = len > 0 ? (len + n_ - 1) / n_ : 0;
    return c > 1 ? c : 1;
  }
  bool Ok() const { return ok_ && p_.Ok(); }

 private:
  int64_t n_;
  bool ok_;
  P p_;
};

template <class P>
inline FastPattern<P> Fast(int64_t n, const P& p) {
  return FastPattern<P>(n, p);
}

/* Each value held for n steps, cycle length len * n. */
template <class P>
class SlowPattern {
 public:
  using Value = typename P::Value;
  SlowPattern(int64_t n, const P& p) : n_(n >= 1 ? n : 1), ok_(n >= 1), p_(p) {}
  Value At(int64_t step) const { return p_.At(pattern_detail::FloorDiv(step, n_)); }
  int64_t Length() const { return p_.Length() * n_; }
  bool Ok() const { return ok_ && p_.Ok(); }

 private:
  int64_t n_;
  bool ok_;
  P p_;
};

template <class P>
inline SlowPattern<P> Slow(int64_t n, const P& p) {
  return SlowPattern<P>(n, p);
}

/* Reversed within each cycle. Rev(Rev(p)) is p. */
template <class P>
class RevPattern {
 public:
  using Value = typename P::Value;
  explicit RevPattern(const P& p) : p_(p) {}
  Value At(int64_t step) const {
    const int64_t len = p_.Length();
    if (len <= 0) return p_.At(step);
    return p_.At(len - 1 - pattern_detail::Mod(step, len));
  }
  int64_t Length() const { return p_.Length(); }
  bool Ok() const { return p_.Ok(); }

 private:
  P p_;
};

template <class P>
inline RevPattern<P> Rev(const P& p) {
  return RevPattern<P>(p);
}

/* Shifted left by n steps: Rotate(p, 1).At(0) == p.At(1). */
template <class P>
class RotatePattern {
 public:
  using Value = typename P::Value;
  RotatePattern(const P& p, int64_t n) : p_(p), n_(n) {}
  Value At(int64_t step) const { return p_.At(step + n_); }
  int64_t Length() const { return p_.Length(); }
  bool Ok() const { return p_.Ok(); }

 private:
  P p_;
  int64_t n_;
};

template <class P>
inline RotatePattern<P> Rotate(const P& p, int64_t n) {
  return RotatePattern<P>(p, n);
}

}  // namespace bellows
