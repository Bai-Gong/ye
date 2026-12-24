#include "syntax.hpp"
namespace ye::avc {
namespace {
struct Code {
  uint8_t length, bits;
};
// Decode from a bounded binary trie. The encoder indexes the same table
// directly, including the unused gaps for impossible trailing-one counts.
class Vlc {
  std::array<std::array<int16_t, 2>, 160> tree{};
  std::array<Code, 68> table{};

public:
  constexpr Vlc(std::initializer_list<Code> codes) {
    size_t used = 1, symbol = 0;
    for (auto code : codes) {
      table[symbol] = code;
      size_t node = 0;
      for (unsigned i = code.length; i; i--) {
        auto &child = tree[node][(code.bits >> (i - 1)) & 1];
        if (!child)
          child = i == 1 ? int16_t(-1 - int(symbol)) : int16_t(used++);
        if (i > 1)
          node = size_t(child);
      }
      symbol++;
    }
  }
  unsigned read(Reader &r) const {
    size_t node = 0;
    for (;;) {
      auto edge = tree[node][r.get(1)];
      if (edge < 0)
        return unsigned(-edge - 1);
      expect(edge != 0, "H264: invalid VLC code");
      node = size_t(edge);
    }
  }
  void write(Writer &w, unsigned symbol) const {
    auto c = table.at(symbol);
    expect(c.length != 0, "H264: invalid VLC symbol");
    w.put(c.bits, c.length);
  }
};
#include "vlc.inc"
unsigned context(unsigned nc, size_t size) {
  expect(size == 4 || size == 15 || size == 16, "H264: residual size");
  return size == 4 ? 4 : nc < 2 ? 0 : nc < 4 ? 1 : nc < 8 ? 2 : 3;
}
void updateSuffix(unsigned &s, unsigned magnitude) {
  if (!s)
    s = 1;
  if (s < 6 && magnitude > (3u << (s - 1)))
    s++;
}
int readLevel(Reader &r, unsigned &suffix, bool adjust) {
  unsigned prefix = r.unary(28);
  unsigned size = prefix >= 15              ? prefix - 3
                  : prefix == 14 && !suffix ? 4
                                            : suffix;
  unsigned code = (std::min(15u, prefix) << suffix) + r.get(size);
  if (prefix >= 15 && !suffix)
    code += 15;
  if (prefix >= 16)
    code += (1u << (prefix - 3)) - 4096;
  if (adjust)
    code += 2;
  auto mag = 1 + code / 2;
  expect(mag <= 32768, "H264: coefficient out of range");
  updateSuffix(suffix, mag);
  return code & 1 ? -int(mag) : int(mag);
}
void writeLevel(Writer &w, unsigned &suffix, int level, bool adjust) {
  expect(level >= -32768 && level <= 32768 && level != 0,
         "H264: coefficient out of range");
  unsigned mag = unsigned(std::abs(level));
  expect(!adjust || mag > 1, "H264: missing trailing one");
  unsigned code = 2 * (mag - 1) + (level < 0) - (adjust ? 2u : 0u);
  unsigned prefix = code >> suffix, size = suffix,
           tail = code & ((1u << suffix) - 1);
  if (!suffix && code >= 14 && code < 30) {
    prefix = 14;
    size = 4;
    tail = code - 14;
  } else if (prefix >= 15) {
    unsigned ext = code - (15u << std::max(1u, suffix)) + 4096;
    size = unsigned(std::bit_width(ext)) - 1;
    prefix = size + 3;
    tail = ext - (1u << size);
  }
  w.put(1, prefix + 1);
  w.put(tail, size);
  updateSuffix(suffix, mag);
}
} // namespace
unsigned readCavlc(Reader &r, unsigned nc, std::span<int> values) {
  unsigned token = tokens[context(nc, values.size())].read(r);
  unsigned count = token >> 2, trail = token & 3;
  expect(count <= values.size() && trail <= count, "H264: coeff_token");
  std::fill(values.begin(), values.end(), 0);
  if (!count)
    return 0;
  int levels[16];
  for (unsigned i = 0; i < trail; i++)
    levels[i] = r.bit() ? -1 : 1;
  unsigned suffix = count > 10 && trail < 3;
  for (unsigned i = trail; i < count; i++)
    levels[i] = readLevel(r, suffix, i == trail && trail < 3);
  unsigned left = 0;
  if (count < values.size())
    left = zeros[(values.size() == 4 ? 15 : 0) + count - 1].read(r);
  expect(left + count <= values.size(), "H264: total zeros");
  for (unsigned i = 0; i < count; i++) {
    values[left + count - i - 1] = levels[i];
    if (left && i + 1 < count) {
      unsigned skip = runs[std::min(left, 7u) - 1].read(r);
      expect(skip <= left, "H264: run_before");
      left -= skip;
    }
  }
  return count;
}
unsigned writeCavlc(Writer &w, unsigned nc, std::span<const int> values) {
  auto ctx = context(nc, values.size());
  unsigned pos[16], count = 0, trail = 0;
  for (unsigned i = unsigned(values.size()); i; i--) {
    if (int value = values[i - 1]) {
      if (count == trail && trail < 3 && (value == 1 || value == -1))
        trail++;
      pos[count++] = i - 1;
    }
  }
  tokens[ctx].write(w, count * 4 + trail);
  if (!count)
    return 0;
  for (unsigned i = 0; i < trail; i++)
    w.bit(values[pos[i]] < 0);
  unsigned suffix = count > 10 && trail < 3;
  for (unsigned i = trail; i < count; i++)
    writeLevel(w, suffix, values[pos[i]], i == trail && trail < 3);
  unsigned left = pos[0] + 1 - count;
  if (count < values.size())
    zeros[(values.size() == 4 ? 15 : 0) + count - 1].write(w, left);
  for (unsigned i = 1; i < count && left; i++) {
    auto skip = pos[i - 1] - pos[i] - 1;
    runs[std::min(left, 7u) - 1].write(w, skip);
    left -= skip;
  }
  return count;
}
} // namespace ye::avc
