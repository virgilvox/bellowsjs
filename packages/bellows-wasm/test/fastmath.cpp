/*
 * The double build's pitch and level conversions, exported so test/fastmath.mjs can hold them
 * against the Math.pow forms the TypeScript writes. Built as the module is built.
 */
#include "bellows/core/fastmath.h"

#define FM_EXPORT(name) extern "C" __attribute__((export_name(#name)))

namespace fm = bellows::fm;

FM_EXPORT(fm_pow_two) double fm_pow_two(double x) { return fm::PowTwo(x); }
FM_EXPORT(fm_cents_ratio) double fm_cents_ratio(double c) { return fm::CentsRatio(c); }
FM_EXPORT(fm_semis_ratio) double fm_semis_ratio(double s) { return fm::SemisRatio(s); }
FM_EXPORT(fm_db_to_gain) double fm_db_to_gain(double db) { return fm::DbToGain(db); }
FM_EXPORT(fm_pow) double fm_pow(double b, double e) { return fm::Pow(b, e); }
/* a constant base and exponent, which the compiler could fold with its own libm */
FM_EXPORT(fm_pow_const) double fm_pow_const() { return fm::Pow(10.0, -4.8); }
