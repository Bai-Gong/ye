#include "picture.hpp"
namespace ye::avc {
namespace {
// H.264 tables 8-16, 8-17.
constexpr int alphaTable[52] = {
    0,  0,  0,  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,  0,  0,  4,   4,   5,   6,   7,   8,   9,   10,  12,  13,
    15, 17, 20, 22,  25,  28,  32,  36,  40,  45,  50,  56,  63,
    71, 80, 90, 101, 113, 127, 144, 162, 182, 203, 226, 255, 255,
};
constexpr int betaTable[52] = {
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  2,  2,
    2,  3,  3,  3,  3,  4,  4,  4,  6,  6,  7,  7,  8,  8,  9,  9,  10, 10,
    11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18,
};
constexpr int limits[52][3] = {
    {0, 0, 0},    {0, 0, 0},    {0, 0, 0},   {0, 0, 0},   {0, 0, 0},
    {0, 0, 0},    {0, 0, 0},    {0, 0, 0},   {0, 0, 0},   {0, 0, 0},
    {0, 0, 0},    {0, 0, 0},    {0, 0, 0},   {0, 0, 0},   {0, 0, 0},
    {0, 0, 0},    {0, 0, 0},    {0, 0, 1},   {0, 0, 1},   {0, 0, 1},
    {0, 0, 1},    {0, 1, 1},    {0, 1, 1},   {1, 1, 1},   {1, 1, 1},
    {1, 1, 1},    {1, 1, 1},    {1, 1, 2},   {1, 1, 2},   {1, 1, 2},
    {1, 1, 2},    {1, 2, 3},    {1, 2, 3},   {2, 2, 3},   {2, 2, 4},
    {2, 3, 4},    {2, 3, 4},    {3, 3, 5},   {3, 4, 6},   {3, 4, 6},
    {4, 5, 7},    {4, 5, 8},    {4, 6, 9},   {5, 7, 10},  {6, 8, 11},
    {6, 8, 13},   {7, 10, 14},  {8, 11, 16}, {9, 12, 18}, {10, 13, 20},
    {11, 15, 23}, {13, 17, 25},
};
unsigned strength(const Picture &pic, const Mb &a, unsigned i, const Mb &b,
                  unsigned j) {
  if (a.intra || b.intra)
    return &a == &b ? 3 : 4;
  auto residual = [](const Mb &m, unsigned k) {
    if (!m.tx8)
      return m.nnz[k] != 0;
    auto start = k & 10u;
    return m.nnz[start] || m.nnz[start + 1] || m.nnz[start + 4] ||
           m.nnz[start + 5];
  };
  if (residual(a, i) || residual(b, j))
    return 2;
  auto &first = a.motion[i];
  auto &second = b.motion[j];
  auto same = [&](unsigned u, unsigned v) {
    int ra = first.ref[u], rb = second.ref[v];
    if (ra < 0 || rb < 0)
      return ra == rb;
    return pic.refId(a, u, ra) == pic.refId(b, v, rb) &&
           std::abs(first.mv[u].x - second.mv[v].x) < 4 &&
           std::abs(first.mv[u].y - second.mv[v].y) < 4;
  };
  return (same(0, 0) && same(1, 1)) || (same(0, 1) && same(1, 0)) ? 0 : 1;
}
void filter(uint8_t *v, int inc, int alpha, int beta, int tc, bool strong,
            bool chroma) {
  int p0 = v[-inc], p1 = v[-2 * inc], q0 = v[0], q1 = v[inc];
  if (std::abs(p0 - q0) >= alpha || std::abs(p1 - p0) >= beta ||
      std::abs(q1 - q0) >= beta)
    return;
  int p2 = chroma ? 0 : v[-3 * inc], q2 = chroma ? 0 : v[2 * inc];
  bool a = !chroma && std::abs(p2 - p0) < beta,
       b = !chroma && std::abs(q2 - q0) < beta;
  if (strong) {
    bool close = std::abs(p0 - q0) < (alpha >> 2) + 2;
    if (close && a) {
      v[-inc] = uint8_t((p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
      v[-2 * inc] = uint8_t((p2 + p1 + p0 + q0 + 2) >> 2);
      v[-3 * inc] = uint8_t((2 * v[-4 * inc] + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
    } else
      v[-inc] = uint8_t((2 * p1 + p0 + q1 + 2) >> 2);
    if (close && b) {
      v[0] = uint8_t((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
      v[inc] = uint8_t((p0 + q0 + q1 + q2 + 2) >> 2);
      v[2 * inc] = uint8_t((2 * v[3 * inc] + 3 * q2 + q1 + q0 + p0 + 4) >> 3);
    } else
      v[0] = uint8_t((2 * q1 + q0 + p1 + 2) >> 2);
  } else {
    int mid = (p0 + q0 + 1) >> 1;
    if (a)
      v[-2 * inc] = clip(p1 + std::clamp(((p2 + mid) >> 1) - p1, -tc, tc));
    if (b)
      v[inc] = clip(q1 + std::clamp(((q2 + mid) >> 1) - q1, -tc, tc));
    int maxDelta = tc + a + b + chroma;
    int delta =
        std::clamp((4 * (q0 - p0) + p1 - q1 + 4) >> 3, -maxDelta, maxDelta);
    v[-inc] = clip(p0 + delta);
    v[0] = clip(q0 - delta);
  }
}
} // namespace
void deblock(Picture &pic) {
  expect(pic.decoded == pic.blocks.size(), "H264: incomplete picture");
  for (unsigned mb = 0; mb < pic.blocks.size(); mb++) {
    auto &b = pic.blocks[mb];
    auto &settings = pic.slices.at(b.slice - 1).filter;
    if (settings.mode == 1)
      continue;
    // Vertical edges before horizontal edges, in macroblock raster order.
    for (bool horizontal : {false, true}) {
      bool border = horizontal ? mb < pic.width : mb % pic.width == 0;
      for (unsigned edge = border ? 1 : 0; edge < 4; edge++) {
        if (b.tx8 && (edge & 1))
          continue;
        auto &a = edge ? b : pic.blocks[mb - (horizontal ? pic.width : 1)];
        if (settings.mode == 2 && a.slice != b.slice)
          continue;
        unsigned bs[4], any = 0;
        for (unsigned k = 0; k < 4; k++) {
          unsigned j = horizontal ? edge * 4 + k : k * 4 + edge;
          unsigned i = horizontal ? (j + 12) % 16 : edge ? j - 1 : j + 3;
          bs[k] = strength(pic, a, i, b, j);
          any |= bs[k];
        }
        if (!any)
          continue;
        for (unsigned p = 0; p < (edge % 2 ? 1u : 3u); p++) {
          auto q = [&](int v) {
            return p ? chromaQp(v, settings.chroma[p - 1]) : v;
          };
          int qp = (q(a.qp) + q(b.qp) + 1) >> 1;
          int ia = std::clamp(qp + settings.alpha, 0, 51),
              ib = std::clamp(qp + settings.beta, 0, 51);
          int alpha = alphaTable[ia], beta = betaTable[ib];
          if (!alpha || !beta)
            continue;
          int inc = horizontal ? pic.stride(p) : 1,
              step = horizontal ? 1 : pic.stride(p);
          int n = p ? 2 : 4;
          auto *line = pic.dest(mb, p) + int(edge) * n * inc;
          for (int k = 0; k < 4; k++)
            if (bs[k]) {
              int tc = bs[k] == 4 ? 0 : limits[ia][bs[k] - 1];
              for (int j = 0; j < n; j++)
                filter(line + (k * n + j) * step, inc, alpha, beta, tc,
                       bs[k] == 4, p != 0);
            }
        }
      }
    }
  }
}
} // namespace ye::avc
