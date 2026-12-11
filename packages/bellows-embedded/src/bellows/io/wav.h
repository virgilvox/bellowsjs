/*
 * Transcription of src/io/wav.ts: the RIFF/WAVE codec.
 *
 * Decoding walks the chunk list exactly as decodeWav does: every chunk to
 * the end of the file, the last fmt and the last data chunk winning, odd
 * sizes padded, unknown chunks skipped, a data size that overruns the file
 * clamped to what is there. It reads PCM 8/16/24/32 and float32, with the
 * WAVE_FORMAT_EXTENSIBLE wrapper resolved to its subformat. Encoding writes
 * 16 or 24 bit integer PCM, or 32 bit float with the extended fmt and a
 * fact chunk, as encodeWav does.
 *
 * NO FILE IN RAM. The parser reads through a Source, any type with
 *
 *   uint32_t Size() const;
 *   bool Read(uint32_t offset, uint8_t* dst, uint32_t n) const;
 *
 * so the file can sit in flash (pass a pointer and a length) or on an SD
 * card (wrap the File in two methods). ParseHeader reads only the 8 byte
 * chunk headers and the fmt body; ReadFrames then decodes any run of
 * frames into the caller's planar float arrays, a 240 byte block at a time.
 * Encoding is the same split: WriteHeader, then EncodeFrames block by block
 * as the audio arrives, then the pad byte if the data size is odd.
 *
 * EXACT. Decoded samples are what the TypeScript stores in its
 * Float32Array, bit for bit, in both profiles: 8, 16 and 24 bit values
 * divide exactly, and a 32 bit integer rounds once to float either way.
 * Encoding reproduces Math.round(clamp(s) * scale) with integer arithmetic
 * on the float's bits, which is the TypeScript's exact double product
 * rounded half up, so the bytes match without a double multiply on a part
 * that has no double unit.
 *
 * Errors are codes rather than exceptions; each names the decodeWav or
 * encodeWav message it stands for. kRead and kCapacity have no TypeScript
 * counterpart: a Source that failed, an output buffer too small.
 */
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "bellows/config.h"

namespace bellows {
namespace wav {

enum class Error : uint8_t {
  kOk = 0,
  kRead,                   // the Source failed a read
  kTooShort,               // 'wav: buffer too short'
  kNotRiffWave,            // 'wav: not a RIFF/WAVE file'
  kFmtTooShort,            // 'wav: fmt chunk too short'
  kExtensibleTooShort,     // 'wav: extensible fmt chunk too short'
  kMissingFmt,             // 'wav: missing fmt chunk'
  kMissingData,            // 'wav: missing data chunk'
  kNoChannels,             // 'wav: no channels' (decode and encode)
  kTooManyChannels,        // 'wav: N channels exceeds maxChannels M'
  kInvalidSampleRate,      // 'wav: invalid sample rate' (decode and encode)
  kUnsupportedPcmDepth,    // 'wav: unsupported PCM bit depth'
  kUnsupportedFloatDepth,  // 'wav: unsupported float bit depth'
  kUnsupportedFormat,      // 'wav: unsupported format code'
  kUnsupportedBitDepth,    // encode: 'wav: unsupported bit depth'
  kRange,                  // ReadFrames past the last frame
  kCapacity,               // an output buffer too small
};

inline constexpr uint16_t kFormatPcm = 1;
inline constexpr uint16_t kFormatFloat = 3;
inline constexpr uint16_t kFormatExtensible = 0xfffe;

/* decodeWav's DEFAULT_MAX_CHANNELS: far past anything real, and the bound
 * that stops a hostile header from asking for 65535 planar buffers. */
inline constexpr uint32_t kDefaultMaxChannels = 256;

/* What decodeWav learns before it touches a sample. */
struct Info {
  uint16_t format = 0;  // kFormatPcm or kFormatFloat, the extensible subformat resolved
  uint16_t channels = 0;
  uint32_t sample_rate = 0;
  uint16_t bits_per_sample = 0;
  uint32_t data_offset = 0;  // first byte of the data chunk's body
  uint32_t data_length = 0;  // bytes, clamped to the end of the file
  uint32_t frames = 0;       // floor(data_length / BlockAlign())

  uint32_t BytesPerSample() const { return bits_per_sample / 8u; }
  uint32_t BlockAlign() const { return BytesPerSample() * channels; }
};

/* A Source over bytes in memory: flash, RAM, module memory. */
struct Memory {
  const uint8_t* data = nullptr;
  uint32_t length = 0;
  uint32_t Size() const { return data ? length : 0u; }
  bool Read(uint32_t offset, uint8_t* dst, uint32_t n) const {
    if (!data || offset > length || n > length - offset) return false;
    memcpy(dst, data + offset, n);
    return true;
  }
};

namespace detail {
inline uint16_t Le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t Le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
inline void Put16(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}
inline void Put32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}
inline bool Tag(const uint8_t* p, const char* t) { return p[0] == t[0] && p[1] == t[1] && p[2] == t[2] && p[3] == t[3]; }

/* The JS ToUint32 that DataView.setUint32 applies: truncate, then modulo
 * 2^32. A sample rate is validated finite and positive before it gets here. */
inline uint32_t ToUint32(double v) {
  if (!(v == v) || v == HUGE_VAL || v == -HUGE_VAL) return 0u;
  double t = v < 0.0 ? ceil(v) : floor(v);
  if (t >= 0.0 && t < 4294967296.0) return static_cast<uint32_t>(t);
  t = fmod(t, 4294967296.0);
  if (t < 0.0) t += 4294967296.0;
  return static_cast<uint32_t>(t);
}

/*
 * Math.round(clamp(s, -1, 1) * scale) for a float s, without a double.
 *
 * The TypeScript product is exact: a float has 24 significant bits and the
 * scale at most 23, so the double holds all 47. Math.round of an exact value
 * is floor(x + 1/2), ties toward positive infinity. Here x = m * scale /
 * 2^sh with m the float's integer significand, so that floor is a shift of
 * the 47 bit product with the half added in, and the negative side rounds
 * its magnitude half down. NaN goes to 0 as setInt16(NaN) does.
 */
inline int32_t RoundScaled(float s, uint32_t scale) {
  uint32_t bits;
  memcpy(&bits, &s, 4);
  const bool neg = (bits >> 31) != 0;
  const uint32_t exp = (bits >> 23) & 0xffu;
  const uint32_t mant = bits & 0x7fffffu;
  if (exp == 0xffu) {
    if (mant != 0u) return 0;  // NaN
    return neg ? -static_cast<int32_t>(scale) : static_cast<int32_t>(scale);
  }
  /* |s| >= 1 clamps; below that the significand times 2^-sh, sh >= 24 */
  if (exp >= 127u) return neg ? -static_cast<int32_t>(scale) : static_cast<int32_t>(scale);
  if (exp == 0u && mant == 0u) return 0;
  const uint64_t m = exp == 0u ? mant : (mant | 0x800000u);
  const uint32_t sh = exp == 0u ? 149u : 150u - exp;
  if (sh > 62u) return 0;  // |x| < 2^-15: rounds to zero either way
  const uint64_t p = m * scale;
  const uint64_t half = 1ull << (sh - 1u);
  if (!neg) return static_cast<int32_t>((p + half) >> sh);
  return -static_cast<int32_t>((p + half - 1u) >> sh);
}
}  // namespace detail

/*
 * One stored sample to the float decodeWav writes into its Float32Array.
 * p points at bytes_per_sample bytes, little endian.
 */
inline float DecodeSample(const uint8_t* p, uint16_t format, uint16_t bits) {
  if (format != kFormatPcm) {
    float f;
    const uint32_t u = detail::Le32(p);
    memcpy(&f, &u, 4);
    return f;
  }
  switch (bits) {
    case 8:
      return static_cast<float>(static_cast<int32_t>(p[0]) - 128) / 128.0f;
    case 16:
      return static_cast<float>(static_cast<int16_t>(detail::Le16(p))) / 32768.0f;
    case 24: {
      const int32_t u = p[0] | (p[1] << 8) | (p[2] << 16);
      return static_cast<float>(u >= 0x800000 ? u - 0x1000000 : u) / 8388608.0f;
    }
    default: {
      /* exact in double, rounded once on the way into float; the float build
       * rounds the integer once and the power of two divides exactly, the
       * same value */
      const int32_t v = static_cast<int32_t>(detail::Le32(p));
      return static_cast<float>(static_cast<real>(v) / 2147483648.0_r);
    }
  }
}

/*
 * Walk the chunk list and validate the format, as decodeWav does before it
 * allocates. max_channels is decodeWav's maxChannels option.
 */
template <class Src>
Error ParseHeader(const Src& src, Info* out, uint32_t max_channels = kDefaultMaxChannels) {
  using namespace detail;
  const uint64_t len = src.Size();
  if (len < 12u) return Error::kTooShort;
  uint8_t h[26];
  if (!src.Read(0, h, 12)) return Error::kRead;
  if (!Tag(h, "RIFF") || !Tag(h + 8, "WAVE")) return Error::kNotRiffWave;

  bool have_fmt = false, have_data = false;
  uint16_t format = 0, channels = 0, bits = 0;
  uint32_t rate = 0, data_off = 0, data_len = 0;
  uint64_t off = 12;
  while (off + 8u <= len) {
    if (!src.Read(static_cast<uint32_t>(off), h, 8)) return Error::kRead;
    const uint32_t size = Le32(h + 4);
    const uint64_t body = off + 8u;
    if (Tag(h, "fmt ")) {
      if (size < 16u || body + 16u > len) return Error::kFmtTooShort;
      if (!src.Read(static_cast<uint32_t>(body), h, 16)) return Error::kRead;
      format = Le16(h);
      channels = Le16(h + 2);
      rate = Le32(h + 4);
      bits = Le16(h + 14);
      if (format == kFormatExtensible) {
        if (size < 40u || body + 26u > len) return Error::kExtensibleTooShort;
        /* the first two bytes of the subformat GUID hold the real format code */
        if (!src.Read(static_cast<uint32_t>(body + 24u), h, 2)) return Error::kRead;
        format = Le16(h);
      }
      have_fmt = true;
    } else if (Tag(h, "data")) {
      data_off = static_cast<uint32_t>(body);
      /* a data size that overruns the file is clamped to what is there */
      data_len = size < len - body ? size : static_cast<uint32_t>(len - body);
      have_data = true;
    }
    off = body + size + (size & 1u);
  }

  if (!have_fmt) return Error::kMissingFmt;
  if (!have_data) return Error::kMissingData;
  if (channels < 1u) return Error::kNoChannels;
  if (channels > max_channels) return Error::kTooManyChannels;
  if (!(rate > 0u)) return Error::kInvalidSampleRate;
  if (format == kFormatPcm) {
    if (bits != 8u && bits != 16u && bits != 24u && bits != 32u) return Error::kUnsupportedPcmDepth;
  } else if (format == kFormatFloat) {
    if (bits != 32u) return Error::kUnsupportedFloatDepth;
  } else {
    return Error::kUnsupportedFormat;
  }

  out->format = format;
  out->channels = channels;
  out->sample_rate = rate;
  out->bits_per_sample = bits;
  out->data_offset = data_off;
  out->data_length = data_len;
  out->frames = data_len / out->BlockAlign();
  return Error::kOk;
}

inline Error ParseHeader(const uint8_t* bytes, uint32_t length, Info* out,
                         uint32_t max_channels = kDefaultMaxChannels) {
  return ParseHeader(Memory{bytes, length}, out, max_channels);
}

/*
 * Decode frames [first, first + count) into channels[0 .. info.channels),
 * each written from index 0. ReadFrames(src, info, 0, info.frames, ch) is
 * what decodeWav returns.
 */
template <class Src>
Error ReadFrames(const Src& src, const Info& info, uint32_t first, uint32_t count, float* const* channels) {
  if (first > info.frames || count > info.frames - first) return Error::kRange;
  const uint32_t bps = info.BytesPerSample();
  const uint32_t nch = info.channels;
  /* 240 is a multiple of 1, 2, 3 and 4, so no sample straddles a block */
  uint8_t block[240];
  const uint64_t total = static_cast<uint64_t>(count) * nch;
  uint64_t s = 0;
  uint32_t c = 0, i = 0;
  while (s < total) {
    uint64_t n = (total - s) * bps;
    if (n > sizeof block) n = sizeof block;
    const uint64_t at = info.data_offset + (static_cast<uint64_t>(first) * nch + s) * bps;
    if (!src.Read(static_cast<uint32_t>(at), block, static_cast<uint32_t>(n))) return Error::kRead;
    for (uint32_t o = 0; o < n; o += bps) {
      channels[c][i] = DecodeSample(block + o, info.format, info.bits_per_sample);
      if (++c == nch) {
        c = 0;
        ++i;
      }
    }
    s += n / bps;
  }
  return Error::kOk;
}

/* decodeWav in one call over bytes in memory: parse, then decode every
 * frame into channels, each with room for capacity frames. */
inline Error Decode(const uint8_t* bytes, uint32_t length, Info* info, float* const* channels, uint32_t capacity,
                    uint32_t max_channels = kDefaultMaxChannels) {
  const Memory m{bytes, length};
  const Error e = ParseHeader(m, info, max_channels);
  if (e != Error::kOk) return e;
  if (info->frames > capacity) return Error::kCapacity;
  return ReadFrames(m, *info, 0, info->frames, channels);
}

/* ---------------------------------------------------------------- */
/* Encoding                                                          */
/* ---------------------------------------------------------------- */

/* Bytes before the first sample: 44 for integer PCM, 58 for float (the
 * extended fmt plus the fact chunk). */
inline uint32_t HeaderBytes(int bit_depth) { return bit_depth == 32 ? 58u : 44u; }

/* The whole file encodeWav returns, pad byte included. */
inline uint64_t EncodedBytes(int channels, uint32_t frames, int bit_depth) {
  const uint64_t data = static_cast<uint64_t>(frames) * static_cast<uint32_t>(channels) * (bit_depth / 8);
  return HeaderBytes(bit_depth) + data + (data & 1u);
}

/*
 * The RIFF, fmt (and for float the fact) chunk headers and the data chunk
 * header, HeaderBytes(bit_depth) of them. Validation runs in encodeWav's
 * order: bit depth, channel count, sample rate.
 */
inline Error WriteHeader(uint8_t* out, uint32_t capacity, int channels, uint32_t frames, double sample_rate,
                         int bit_depth) {
  using namespace detail;
  if (bit_depth != 16 && bit_depth != 24 && bit_depth != 32) return Error::kUnsupportedBitDepth;
  if (channels < 1) return Error::kNoChannels;
  if (!(sample_rate > 0.0) || !(sample_rate < HUGE_VAL)) return Error::kInvalidSampleRate;
  if (capacity < HeaderBytes(bit_depth)) return Error::kCapacity;
  const bool is_float = bit_depth == 32;
  const uint32_t bytes_per = static_cast<uint32_t>(bit_depth / 8);
  const uint32_t block_align = static_cast<uint32_t>(channels) * bytes_per;
  const uint64_t data_size = static_cast<uint64_t>(frames) * block_align;
  const uint32_t fmt_size = is_float ? 18u : 16u;
  const uint32_t fact_bytes = is_float ? 12u : 0u;
  const uint64_t riff_body = 4u + (8u + fmt_size) + fact_bytes + (8u + data_size + (data_size & 1u));

  memcpy(out, "RIFF", 4);
  Put32(out + 4, static_cast<uint32_t>(riff_body));
  memcpy(out + 8, "WAVE", 4);
  uint8_t* p = out + 12;
  memcpy(p, "fmt ", 4);
  Put32(p + 4, fmt_size);
  Put16(p + 8, is_float ? kFormatFloat : kFormatPcm);
  Put16(p + 10, static_cast<uint32_t>(channels));
  Put32(p + 12, ToUint32(sample_rate));
  Put32(p + 16, ToUint32(sample_rate * block_align));
  Put16(p + 20, block_align);
  Put16(p + 22, static_cast<uint32_t>(bit_depth));
  if (is_float) Put16(p + 24, 0u);
  p += 8 + fmt_size;
  if (is_float) {
    memcpy(p, "fact", 4);
    Put32(p + 4, 4u);
    Put32(p + 8, frames);
    p += 12;
  }
  memcpy(p, "data", 4);
  Put32(p + 4, static_cast<uint32_t>(data_size));
  return Error::kOk;
}

/*
 * Frames [from, to) of planar channels, interleaved into out at
 * (to - from) * channels * bit_depth / 8 bytes. Integer depths clamp to
 * [-1, 1] and round symmetrically (scale 2^(bits-1) - 1), no dither; float
 * writes the bits unchanged.
 */
inline Error EncodeFrames(const float* const* channels, int num_channels, uint32_t from, uint32_t to, int bit_depth,
                          uint8_t* out) {
  if (bit_depth != 16 && bit_depth != 24 && bit_depth != 32) return Error::kUnsupportedBitDepth;
  if (num_channels < 1) return Error::kNoChannels;
  const uint32_t scale = bit_depth == 16 ? 32767u : 8388607u;
  for (uint32_t i = from; i < to; ++i) {
    for (int c = 0; c < num_channels; ++c) {
      const float s = channels[c][i];
      if (bit_depth == 32) {
        uint32_t u;
        memcpy(&u, &s, 4);
        detail::Put32(out, u);
        out += 4;
      } else {
        const uint32_t q = static_cast<uint32_t>(detail::RoundScaled(s, scale));
        out[0] = static_cast<uint8_t>(q);
        out[1] = static_cast<uint8_t>(q >> 8);
        if (bit_depth == 24) out[2] = static_cast<uint8_t>(q >> 16);
        out += bit_depth / 8;
      }
    }
  }
  return Error::kOk;
}

/* encodeWav in one call: the header, every frame, and the pad byte. */
inline Error Encode(const float* const* channels, int num_channels, uint32_t frames, double sample_rate,
                    int bit_depth, uint8_t* out, uint32_t capacity, uint32_t* written) {
  Error e = WriteHeader(out, capacity, num_channels, frames, sample_rate, bit_depth);
  if (e != Error::kOk) return e;
  const uint64_t total = EncodedBytes(num_channels, frames, bit_depth);
  if (total > capacity) return Error::kCapacity;
  const uint32_t head = HeaderBytes(bit_depth);
  e = EncodeFrames(channels, num_channels, 0, frames, bit_depth, out + head);
  if (e != Error::kOk) return e;
  const uint32_t data = static_cast<uint32_t>(frames) * static_cast<uint32_t>(num_channels) *
                        static_cast<uint32_t>(bit_depth / 8);
  /* the pad byte after an odd data chunk, zero as a fresh ArrayBuffer is */
  if (data & 1u) out[head + data] = 0;
  *written = static_cast<uint32_t>(total);
  return Error::kOk;
}

}  // namespace wav
}  // namespace bellows
