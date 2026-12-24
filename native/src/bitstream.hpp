#pragma once
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <utility>
#include <ye/audio.hpp>

namespace ye::detail {
inline void expect(bool ok, const char *reason) {
  if (!ok)
    throw std::invalid_argument(reason);
}
class BitReader {
  ByteView data;
  std::size_t at = 0;

public:
  explicit BitReader(ByteView source) : data(source) {
    expect(data.size() <= SIZE_MAX / 8, "bitstream too large");
  }
  std::size_t position() const { return at; }
  std::size_t remaining() const { return data.size() * 8 - at; }
  void skip(std::size_t count) {
    expect(count <= remaining(), "truncated bitstream");
    at += count;
  }
  void position(std::size_t pos) {
    expect(pos <= data.size() * 8, "invalid bit position");
    at = pos;
  }
  std::uint64_t read(unsigned count) {
    expect(count <= 64 && count <= remaining(), "truncated bit field");
    std::uint64_t value = 0;
    while (count) {
      auto available = 8u - unsigned(at & 7);
      auto n = std::min(count, available);
      value = (value << n) |
              ((unsigned(data[at / 8]) >> (available - n)) & ((1u << n) - 1));
      count -= n;
      at += n;
    }
    return value;
  }
  unsigned get(unsigned count) {
    expect(count <= 32, "integer field exceeds 32 bits");
    return unsigned(read(count));
  }
  unsigned peek(unsigned count) {
    auto save = at;
    auto v = get(count);
    at = save;
    return v;
  }
  int64_t signedBits(unsigned n) {
    expect(n > 0 && n <= 64, "invalid signed field");
    auto raw = read(n);
    if (n < 64 && (raw & (uint64_t(1) << (n - 1))))
      raw |= UINT64_MAX << n;
    return std::bit_cast<int64_t>(raw);
  }
  unsigned unary(unsigned limit) {
    unsigned count = 0;
    while ((at & 7) == 0 && remaining() >= 8 && !data[at / 8]) {
      expect(limit - count >= 8, "unary code overflow");
      count += 8;
      at += 8;
    }
    while (get(1) == 0) {
      expect(count < limit, "unary code overflow");
      ++count;
    }
    return count;
  }
  void align(bool zero = false) {
    unsigned n = (8 - unsigned(at & 7)) & 7;
    if (zero)
      expect(read(n) == 0, "invalid bit padding");
    else
      skip(n);
  }
};
class BitWriter {
  Bytes out;
  unsigned used = 0;

public:
  const Bytes &bytes() const { return out; }
  Bytes take() {
    used = 0;
    return std::exchange(out, {});
  }
  std::size_t position() const { return out.size() * 8 - ((8 - used) & 7); }
  void put(std::uint64_t v, unsigned n) {
    expect(n <= 64, "integer field exceeds 64 bits");
    while (n) {
      if (!used)
        out.push_back(0);
      unsigned width = std::min(n, 8 - used);
      n -= width;
      out.back() |=
          std::uint8_t(((v >> n) & ((1u << width) - 1)) << (8 - used - width));
      used = (used + width) & 7;
    }
  }
  void signedBits(int64_t n, unsigned width) { put(uint64_t(n), width); }
  void zero(std::size_t n) {
    if (used) {
      auto part = std::min(n, std::size_t(8 - used));
      put(0, unsigned(part));
      n -= part;
    }
    out.insert(out.end(), n / 8, 0);
    put(0, unsigned(n & 7));
  }
  void align() { used = 0; }
  void append(ByteView bytes) {
    expect(used == 0, "unaligned packet");
    out.insert(out.end(), bytes.begin(), bytes.end());
  }
};
} // namespace ye::detail
