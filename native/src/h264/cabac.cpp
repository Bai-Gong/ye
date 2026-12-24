#include "cabac.hpp"
namespace ye::avc {
namespace {
#include "contexts.inc"
}
Cabac::Cabac(Reader &r, const Slice &h) : bits(r) {
  expect(h.init <= 2 && h.qp >= 0 && h.qp <= 51, "H264: CABAC parameters");
  while (bits.position() % 8)
    expect(bits.bit(), "H264: CABAC alignment");
  auto &table = init[h.type == Slice::I ? 0 : h.init + 1];
  for (unsigned i = 0; i < states.size(); i++) {
    auto [m, n] = table[i];
    int p = std::clamp(((m * h.qp) >> 4) + n, 1, 126);
    states[i] = uint8_t(p <= 63 ? 2 * (63 - p) : 2 * (p - 64) + 1);
  }
  restart();
}
void Cabac::restart() {
  bits.align();
  range = 510;
  offset = bits.get(9);
  expect(offset < range, "H264: invalid CABAC initial offset");
}
void Cabac::normalize() {
  if (range >= 256)
    return;
  auto shift = 9u - unsigned(std::bit_width(range));
  range <<= shift;
  offset = (offset << shift) | bits.get(shift);
}
unsigned Cabac::decision(uint8_t &ctx) {
  unsigned state = ctx >> 1, mps = ctx & 1;
  auto lps = rangeLps[state][(range >> 6) & 3];
  range -= lps;
  bool rare = offset >= range;
  if (rare) {
    offset -= range;
    range = lps;
    ctx = uint8_t(2u * nextLps[state] + (mps ^ (state == 0)));
  } else
    ctx = uint8_t(2u * nextMps[state] + mps);
  normalize();
  return mps ^ rare;
}
unsigned Cabac::bypass() {
  offset = (offset << 1) | bits.get(1);
  if (offset < range)
    return 0;
  offset -= range;
  return 1;
}
unsigned Cabac::extended(unsigned k, unsigned max) {
  unsigned result = 0;
  while (bypass()) {
    expect(k < max, "H264: CABAC bypass prefix");
    result += 1u << k++;
  }
  while (k)
    result += bypass() << --k;
  return result;
}
bool Cabac::terminate() {
  range -= 2;
  if (offset >= range)
    return true;
  normalize();
  return false;
}
unsigned Cabac::residual(unsigned cat, bool left, bool above,
                         std::span<int> values) {
  static constexpr unsigned cbf[] = {85, 89, 93, 97, 101};
  static constexpr unsigned sig[] = {105, 120, 134, 149, 152, 402};
  static constexpr unsigned last[] = {166, 181, 195, 210, 213, 417};
  static constexpr unsigned level[] = {227, 237, 247, 257, 266, 426};
  static constexpr unsigned sizes[] = {16, 15, 16, 4, 15, 64};
  expect(cat < 6 && values.size() == sizes[cat],
         "H264: CABAC residual category");
  std::fill(values.begin(), values.end(), 0);
  if (cat != 5 && !bin(cbf[cat] + unsigned(left) + 2u * above))
    return 0;
  unsigned index[64], count = 0;
  for (unsigned i = 0;; i++) {
    if (i == values.size() - 1) {
      index[count++] = i;
      break;
    }
    if (bin(sig[cat] + (cat == 5 ? sig8[i] : i))) {
      index[count++] = i;
      if (bin(last[cat] + (cat == 5 ? last8[i] : i)))
        break;
    }
  }
  unsigned eq1 = 0, gt1 = 0;
  for (unsigned i = count; i; i--) {
    unsigned inc = gt1 ? 0 : std::min(4u, 1 + eq1);
    int magnitude = 1;
    if (bin(level[cat] + inc)) {
      unsigned context = level[cat] + 5 + std::min(gt1, 4u);
      magnitude = 2;
      while (magnitude < 15 && bin(context))
        ++magnitude;
      if (magnitude == 15)
        magnitude += int(extended(0, 14));
      expect(magnitude <= 32768, "H264: CABAC coefficient");
      gt1++;
    } else
      eq1++;
    values[index[i - 1]] = sign(magnitude);
  }
  return count;
}
} // namespace ye::avc
