#pragma once
#include "../bitstream.hpp"
#include <climits>
#include <ye/avc.hpp>
namespace ye::avc {
using detail::expect;
// Position of rbsp_stop_one_bit. cabac_zero_word and byte padding are not data.
inline size_t dataBits(ByteView bytes) {
  while (!bytes.empty() && !bytes.back())
    bytes = bytes.first(bytes.size() - 1);
  expect(!bytes.empty() && bytes.size() <= SIZE_MAX / 8,
         "H264: missing RBSP trailing bits");
  return bytes.size() * 8 - 1 - unsigned(std::countr_zero(bytes.back()));
}
struct Reader : detail::BitReader {
  using BitReader::BitReader;
  bool bit() { return get(1) != 0; }
  unsigned ue(unsigned max = UINT_MAX - 1) {
    auto n = unary(31);
    auto v = (1u << n) - 1 + get(n);
    expect(v <= max, "H264: unsigned Exp-Golomb range");
    return v;
  }
  int se(int min = -INT_MAX, int max = INT_MAX) {
    unsigned n = ue();
    int v = (n & 1) ? int(n / 2) + 1 : -int(n / 2);
    expect(v >= min && v <= max, "H264: signed Exp-Golomb range");
    return v;
  }
};
struct Writer : detail::BitWriter {
  void bit(bool b) { put(b, 1); }
  void ue(unsigned value) {
    expect(value != UINT_MAX, "H264: Exp-Golomb overflow");
    unsigned bits = unsigned(std::bit_width(value + 1));
    put(value + 1, 2 * bits - 1);
  }
  void se(int value) {
    expect(value != INT_MIN, "H264: Exp-Golomb overflow");
    ue(value <= 0 ? 2 * unsigned(-value) : 2 * unsigned(value) - 1);
  }
  Bytes nal(uint8_t header) {
    bit(true);
    align();
    auto out = escape(bytes());
    out.insert(out.begin(), header);
    return out;
  }
};
inline constexpr unsigned scan4[] = {0, 1,  4,  8,  5, 2,  3,  6,
                                     9, 12, 13, 10, 7, 11, 14, 15};
inline constexpr unsigned scan8[] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
} // namespace ye::avc
