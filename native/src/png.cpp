#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#include <ye/png.hpp>
namespace ye {
std::uint32_t crc32(ByteView data) {
  static constexpr auto table = [] {
    std::array<std::uint32_t, 256> t{};
    for (unsigned i = 0; i < 256; i++) {
      unsigned c = i;
      for (int bit = 0; bit < 8; bit++)
        c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
      t[i] = c;
    }
    return t;
  }();
  std::uint32_t c = 0xffffffffu;
  for (auto v : data)
    c = table[(c ^ v) & 255] ^ (c >> 8);
  return ~c;
}
std::uint32_t adler32(ByteView data) {
  std::uint32_t a = 1, b = 0;
  // Limit accumulated sums before taking the modulus.
  while (!data.empty()) {
    auto block = data.first(std::min<size_t>(data.size(), 5552));
    for (auto v : block) {
      a += v;
      b += a;
    }
    a %= 65521;
    b %= 65521;
    data = data.subspan(block.size());
  }
  return a | (b << 16);
}
namespace {
void be32(Bytes &out, std::uint32_t v) {
  for (int i = 24; i >= 0; i -= 8)
    out.push_back(std::uint8_t(v >> i));
}
void chunk(Bytes &out, std::string_view type, ByteView data) {
  be32(out, std::uint32_t(data.size()));
  auto pos = out.size();
  out.insert(out.end(), type.begin(), type.end());
  if (!data.empty())
    out.insert(out.end(), data.begin(), data.end());
  be32(out, crc32(ByteView(out).subspan(pos)));
}
Bytes filter(ByteView in, size_t stride, PngFilter strategy) {
  Bytes out, sub(stride);
  auto rows = in.size() / stride;
  if (rows > out.max_size() - in.size())
    throw std::length_error("PNG scanlines");
  out.reserve(in.size() + rows);
  while (!in.empty()) {
    auto row = in.first(stride);
    if (strategy != PngFilter::Raw) {
      for (size_t i = 0; i < stride; i++)
        sub[i] = std::uint8_t(row[i] - (i < 4 ? 0 : row[i - 4]));
    }
    auto cost = [](ByteView v) {
      std::uint64_t n = 0;
      for (auto x : v)
        n += std::min<unsigned>(x, 256u - x);
      return n;
    };
    bool useSub = strategy == PngFilter::Sub ||
                  (strategy == PngFilter::Adaptive && cost(sub) < cost(row));
    out.push_back(std::uint8_t(useSub));
    auto payload = useSub ? ByteView(sub) : row;
    out.insert(out.end(), payload.begin(), payload.end());
    in = in.subspan(stride);
  }
  return out;
}
void stored(Bytes &out, ByteView data) {
  do {
    auto n = std::min<size_t>(65535, data.size());
    out.push_back(std::uint8_t(n == data.size()));
    for (auto v : {n, ~n}) {
      out.push_back(std::uint8_t(v));
      out.push_back(std::uint8_t(v >> 8));
    }
    auto part = data.first(n);
    out.insert(out.end(), part.begin(), part.end());
    data = data.subspan(n);
  } while (!data.empty());
}
// RFC 1951 packs bits LSB first, except that the Huffman codes are reversed.
struct Writer {
  Bytes &out;
  unsigned acc = 0, used = 0;
  void put(unsigned value, unsigned bits) {
    acc |= value << used;
    used += bits;
    while (used >= 8) {
      out.push_back(std::uint8_t(acc));
      acc >>= 8;
      used -= 8;
    }
  }
  void code(unsigned value, unsigned bits) {
    unsigned reversed = 0;
    for (unsigned i = 0; i < bits; i++)
      reversed = (reversed << 1) | ((value >> i) & 1);
    put(reversed, bits);
  }
  void literal(unsigned sym) {
    if (sym < 144)
      code(0x30 + sym, 8);
    else if (sym <= 255)
      code(0x190 + sym - 144, 9);
    else if (sym <= 279)
      code(sym - 256, 7);
    else
      code(0xc0 + sym - 280, 8);
  }
  void match(unsigned length, unsigned distance) {
    static constexpr std::array<unsigned, 29> lengths = {
        3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr std::array<unsigned, 30> distances = {
        1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
        33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
        1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    unsigned l =
        unsigned(std::upper_bound(lengths.begin(), lengths.end(), length) -
                 lengths.begin() - 1);
    unsigned d = unsigned(
        std::upper_bound(distances.begin(), distances.end(), distance) -
        distances.begin() - 1);
    literal(l + 257);
    if (l >= 8 && l < 28)
      put(length - lengths[l], l / 4 - 1);
    code(d, 5);
    if (d >= 4)
      put(distance - distances[d], d / 2 - 1);
  }
};
// Keep just one 32 KiB window of back links even for a 4K frame.
class Matcher {
  static constexpr size_t window = 32768;
  ByteView data;
  std::vector<size_t> head, prev;
  size_t hash(size_t i) const {
    std::uint32_t v =
        data[i] | (unsigned(data[i + 1]) << 8) | (unsigned(data[i + 2]) << 16);
    return (v * 0x9e3779b1u) >> 17;
  }

public:
  explicit Matcher(ByteView input)
      : data(input), head(window, SIZE_MAX), prev(window, SIZE_MAX) {}
  void insert(size_t i) {
    if (data.size() - i < 3)
      return;
    auto h = hash(i);
    prev[i % window] = head[h];
    head[h] = i;
  }
  struct Match {
    unsigned len = 0, dist = 0;
  };
  Match find(size_t i) const {
    Match best;
    if (data.size() - i < 3)
      return best;
    auto candidate = head[hash(i)],
         limit = std::min<size_t>(258, data.size() - i);
    for (unsigned tries = 0;
         tries < 128 && candidate < i && i - candidate <= window; tries++) {
      unsigned n = 0;
      while (n < limit && data[candidate + n] == data[i + n])
        n++;
      if (n > best.len)
        best = {n, unsigned(i - candidate)};
      if (n == limit)
        break;
      candidate = prev[candidate % window];
    }
    return best;
  }
};
void fixed(Bytes &out, ByteView data) {
  Writer writer{out};
  writer.put(3, 3);
  Matcher index(data);
  for (size_t i = 0; i < data.size();) {
    auto [n, d] = index.find(i);
    index.insert(i);
    if (n < 3 || (n < 258 && index.find(i + 1).len > n))
      writer.literal(data[i++]);
    else {
      writer.match(n, d);
      for (unsigned j = 1; j < n; j++)
        index.insert(i + j);
      i += n;
    }
  }
  writer.literal(256);
  if (writer.used)
    writer.put(0, 8 - writer.used);
}
} // namespace
Bytes encodePng(std::uint32_t width, std::uint32_t height, ByteView rgba,
                Deflate profile, PngFilter strategy) {
  if (!width || !height || width > INT32_MAX || height > INT32_MAX ||
      std::uint64_t(width) * height * 4 != rgba.size())
    throw std::invalid_argument("PNG dimensions or RGBA length");
  auto rows = filter(rgba, size_t(width) * 4, strategy);
  Bytes compressed{0x78, std::uint8_t(profile == Deflate::Stored ? 1 : 0x9c)};
  if (profile == Deflate::Stored)
    stored(compressed, rows);
  else
    fixed(compressed, rows);
  be32(compressed, adler32(rows));
  Bytes out = {137, 80, 78, 71, 13, 10, 26, 10}, ihdr;
  be32(ihdr, width);
  be32(ihdr, height);
  ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
  chunk(out, "IHDR", ihdr);
  ByteView payload = compressed;
  while (!payload.empty()) {
    size_t n = std::min<size_t>(payload.size(), INT32_MAX);
    chunk(out, "IDAT", payload.first(n));
    payload = payload.subspan(n);
  }
  chunk(out, "IEND", {});
  return out;
}
} // namespace ye
