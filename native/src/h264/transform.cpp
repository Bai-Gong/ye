#include "block.hpp"
namespace ye::avc {
int chromaQp(int qp, int offset) {
  static constexpr int map[] = {29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36,
                                36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39};
  int n = std::clamp(qp + offset, 0, 51);
  return n < 30 ? n : map[n - 30];
}
Block4 multiplier4(const Pps &p, int qp, unsigned list) {
  static constexpr int factors[6][3] = {{10, 13, 16}, {11, 14, 18},
                                        {13, 16, 20}, {14, 18, 23},
                                        {16, 20, 25}, {18, 23, 29}};
  const auto &m = p.scaling.small.at(list);
  Block4 q;
  for (unsigned i = 0; i < 16; i++)
    q[i] = (factors[qp % 6][(i & 1) + ((i >> 2) & 1)] * m[i]) << (qp / 6 + 2);
  return q;
}
Block8 multiplier8(const Pps &p, int qp, unsigned list) {
  static constexpr int factors[6][6] = {
      {20, 18, 32, 19, 25, 24}, {22, 19, 35, 21, 28, 26},
      {26, 23, 42, 24, 33, 31}, {28, 25, 45, 26, 35, 33},
      {32, 28, 51, 30, 40, 38}, {36, 32, 58, 34, 46, 43}};
  static constexpr unsigned map[] = {0, 3, 4, 3, 3, 1, 5, 1,
                                     4, 5, 2, 5, 3, 1, 5, 1};
  const auto &m = p.scaling.large.at(list);
  Block8 q;
  for (unsigned i = 0; i < 64; i++)
    q[i] = (factors[qp % 6][map[((i >> 1) & 12) | (i & 3)]] * m[i]) << (qp / 6);
  return q;
}
namespace {
int checked(int64_t value) {
  expect(value >= -32768 && value <= 32767, "H264: coefficient overflow");
  return int(value);
}
using Line4 = std::array<int, 4>;
using Line8 = std::array<int, 8>;
template <unsigned N, class F>
std::array<int, N * N> transform(const std::array<int, N * N> &input, F line) {
  std::array<int, N * N> mid, result;
  std::array<int, N> data;
  for (unsigned i = 0; i < N; i++) {
    std::copy_n(input.data() + i * N, N, data.begin());
    auto row = line(data);
    for (unsigned k = 0; k < N; k++)
      mid[k * N + i] = row[k];
  }
  for (unsigned i = 0; i < N; i++) {
    std::copy_n(mid.data() + i * N, N, data.begin());
    auto col = line(data);
    for (unsigned k = 0; k < N; k++)
      result[k * N + i] = col[k];
  }
  return result;
}
template <unsigned N>
void accumulate(uint8_t *dst, size_t stride, const std::array<int, N * N> &v) {
  for (unsigned y = 0; y < N; y++)
    for (unsigned x = 0; x < N; x++) {
      auto &d = dst[y * stride + x];
      d = clip(d + ((v[y * N + x] + 32) >> 6));
    }
}
} // namespace
void dequant4(Block4 &dst, const Block4 &mult, std::span<const int> values) {
  expect(values.size() == 15 || values.size() == 16, "H264: 4x4 levels");
  unsigned n = 16 - unsigned(values.size());
  for (int v : values) {
    auto i = scan4[n++];
    dst[i] = checked((int64_t(v) * mult[i] + 32) >> 6);
  }
}
void dequant8(Block8 &dst, const Block8 &mult, const Block8 &values) {
  for (unsigned k = 0; k < 64; k++) {
    auto i = scan8[k];
    dst[i] = checked((int64_t(values[k]) * mult[i] + 32) >> 6);
  }
}
Block4 hadamard4(const Block4 &a) {
  return transform<4>(a, [](Line4 r) {
    const auto [a, b, c, d] = r;
    return Line4{a + b + c + d, a + b - c - d, a - b - c + d, a - b + c - d};
  });
}
Dc2 hadamard2(const Dc2 &v) {
  auto [a, b, c, d] = v;
  return {a + b + c + d, a - b + c - d, a + b - c - d, a - b - c + d};
}
Block4 lumaDc(const Block4 &levels, int mult) {
  Block4 b;
  for (unsigned i = 0; i < 16; i++)
    b[scan4[i]] = levels[i];
  auto dc = hadamard4(b);
  for (auto &v : dc)
    v = checked((int64_t(v) * mult + 128) >> 8);
  return dc;
}
Dc2 chromaDc(const Dc2 &levels, int mult) {
  auto dc = hadamard2(levels);
  for (auto &v : dc)
    v = checked((int64_t(v) * mult) >> 7);
  return dc;
}
void add4(uint8_t *dst, size_t stride, const Block4 &coeff) {
  auto residual = transform<4>(coeff, [](Line4 x) {
    int a = x[0] + x[2], b = x[0] - x[2], c = (x[1] >> 1) - x[3],
        d = x[1] + (x[3] >> 1);
    return Line4{a + d, b + c, b - c, a - d};
  });
  accumulate<4>(dst, stride, residual);
}
void add8(uint8_t *dst, size_t stride, const Block8 &coeff) {
  auto residual = transform<8>(coeff, [](Line8 x) {
    int a0 = x[0] + x[4], a2 = x[0] - x[4], a4 = (x[2] >> 1) - x[6],
        a6 = x[2] + (x[6] >> 1);
    int a1 = -x[3] + x[5] - x[7] - (x[7] >> 1);
    int a3 = x[1] + x[7] - x[3] - (x[3] >> 1);
    int a5 = -x[1] + x[7] + x[5] + (x[5] >> 1);
    int a7 = x[3] + x[5] + x[1] + (x[1] >> 1);
    int b0 = a0 + a6, b2 = a2 + a4, b4 = a2 - a4, b6 = a0 - a6;
    int b1 = (a7 >> 2) + a1, b3 = a3 + (a5 >> 2), b5 = (a3 >> 2) - a5,
        b7 = a7 - (a1 >> 2);
    return Line8{b0 + b7, b2 + b5, b4 + b3, b6 + b1,
                 b6 - b1, b4 - b3, b2 - b5, b0 - b7};
  });
  accumulate<8>(dst, stride, residual);
}
Block4 forward4(const Block4 &input) {
  return transform<4>(input, [](Line4 x) {
    const auto [a, b, c, d] = x;
    return Line4{5 * (a + b + c + d), 4 * (2 * (a - d) + (b - c)),
                 5 * (a + d - b - c), 4 * (a - d - 2 * (b - c))};
  });
}
int quantize(int x, int mult) {
  auto den = 25 * int64_t(mult);
  return int((int64_t(x) * 256 + (x >= 0 ? den / 2 : -den / 2)) / den);
}
} // namespace ye::avc
