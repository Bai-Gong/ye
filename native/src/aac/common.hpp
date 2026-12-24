#pragma once
#include "../bitstream.hpp"
#include "tables.hpp"
#include <array>
#include <cmath>
#include <ye/aac.hpp>

namespace ye::aac {
using namespace ye::detail;
using Spectrum = std::array<double, 1024>;
using Bands = std::span<const uint16_t>;
inline constexpr uint32_t rates[] = {96000, 88200, 64000, 48000, 44100,
                                     32000, 24000, 22050, 16000, 12000,
                                     11025, 8000,  7350};
inline unsigned index(AacConfig c) {
  expect(c.channels == 1 || c.channels == 2, "AAC-LC needs mono or stereo");
  auto it = std::find(std::begin(rates), std::end(rates), c.rate);
  expect(it != std::end(rates), "unsupported AAC rate");
  return unsigned(it - rates);
}
inline Bands bands(unsigned n, bool small = false) {
  static constexpr Bands large[] = {
      SWB_1024_96, SWB_1024_96, SWB_1024_64, SWB_1024_48, SWB_1024_48,
      SWB_1024_32, SWB_1024_24, SWB_1024_24, SWB_1024_16, SWB_1024_16,
      SWB_1024_16, SWB_1024_8,  SWB_1024_8};
  static constexpr Bands tiny[] = {
      SWB_128_96, SWB_128_96, SWB_128_96, SWB_128_48, SWB_128_48,
      SWB_128_48, SWB_128_24, SWB_128_24, SWB_128_16, SWB_128_16,
      SWB_128_16, SWB_128_8,  SWB_128_8};
  return small ? tiny[n] : large[n];
}
struct Book {
  Bands codes;
  ByteView bits;
  int base;
  int offset; // signed books store value + offset, other books carry sign bits
  unsigned dimension;
};
inline constexpr Book books[] = {{{}, {}, 0, 0, 0},
                                 {CODES_1, BITS_1, 3, 1, 4},
                                 {CODES_2, BITS_2, 3, 1, 4},
                                 {CODES_3, BITS_3, 3, 0, 4},
                                 {CODES_4, BITS_4, 3, 0, 4},
                                 {CODES_5, BITS_5, 9, 4, 2},
                                 {CODES_6, BITS_6, 9, 4, 2},
                                 {CODES_7, BITS_7, 8, 0, 2},
                                 {CODES_8, BITS_8, 8, 0, 2},
                                 {CODES_9, BITS_9, 13, 0, 2},
                                 {CODES_10, BITS_10, 13, 0, 2},
                                 {CODES_11, BITS_11, 17, 0, 2}};
Spectrum analyze(const Spectrum &prev, const Spectrum &now);
Spectrum synthesize(const Spectrum &coeffs, unsigned sequence, bool previous,
                    bool current, Spectrum &tail);
} // namespace ye::aac
