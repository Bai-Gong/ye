#pragma once
#include "../bitstream.hpp"
#include <array>
#include <cmath>
#include <numbers>
#include <ye/mp3.hpp>
namespace ye::mp3 {
using namespace detail;
using Lines = std::array<double, 576>;
struct Book {
  const unsigned *codes, *lengths;
  unsigned dim, extra;
};
#include "tables.inc"
struct Header {
  unsigned version, index, rate, channels, mode, extension, bytes, crc;
  bool mpeg1() const { return version == 3; }
  bool ms() const { return mode == 1 && (extension & 2); }
  bool intensity() const { return mode == 1 && (extension & 1); }
  unsigned side() const {
    return mpeg1() ? (channels == 1 ? 17 : 32) : (channels == 1 ? 9 : 17);
  }
  unsigned samples() const { return mpeg1() ? 1152 : 576; }
  const unsigned *bands() const {
    if (mpeg1())
      return SFB_OFFSET_LONG_V1[index];
    if (rate == 8000)
      return SFB_OFFSET_LONG_V25_8000;
    return SFB_OFFSET_LONG_V2[version == 0 ? 0 : index];
  }
  const unsigned *shortBands() const {
    if (mpeg1())
      return SFB_OFFSET_SHORT_V1[index];
    if (rate == 8000)
      return SFB_OFFSET_SHORT_V25_8000;
    return SFB_OFFSET_SHORT_V2[version == 0 ? 2 : index];
  }
};
Header header(ByteView data);
struct Stream {
  ByteView body;
  Mp3Info info;
};
Stream scan(ByteView data);
struct Matrices {
  double block[4][36][18]{}, shortBlock[12][6]{}, analysis[32][64]{},
      synthesis[64][32]{};
  double cosine[8]{}, sine[8]{};
  Matrices();
};
const Matrices &matrices();
void alias(Lines &spectrum, unsigned bands, bool inverse);
constexpr double pi = std::numbers::pi;
} // namespace ye::mp3
