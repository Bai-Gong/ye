#include "encode.hpp"
namespace ye::avc {
SourceBlock::SourceBlock(const YuvView &source, unsigned x, unsigned y) {
  auto dst = samples;
  for (unsigned p = 0; p < 3; p++) {
    const auto &plane = p == 0 ? source.y : p == 1 ? source.u : source.v;
    unsigned n = p ? 8 : 16, width = source.width >> (p != 0),
             height = source.height >> (p != 0);
    unsigned count = std::min(n, width - x * n);
    for (unsigned j = 0; j < n; j++, dst += n) {
      auto row = plane.bytes.data() +
                 std::min(y * n + j, height - 1) * plane.stride + x * n;
      std::copy_n(row, count, dst);
      std::fill(dst + count, dst + n, row[count - 1]);
    }
  }
}
namespace {
template <unsigned N>
int sad(const uint8_t *src, unsigned pitch, const uint8_t *prediction,
        unsigned stride) {
  int cost = 0;
  for (unsigned j = 0; j < N; j++)
    for (unsigned i = 0; i < N; i++)
      cost += std::abs(src[j * pitch + i] - prediction[j * stride + i]);
  return cost;
}
unsigned offset(unsigned b, unsigned width, unsigned stride) {
  return 4 * ((b % width) + (b / width) * stride);
}
bool allowed(unsigned mode, const Edges &e) {
  switch (mode) {
  case 2:
    return true;
  case 0:
  case 3:
  case 7:
    return e.haveTop;
  case 1:
  case 8:
    return e.haveLeft;
  default:
    return e.haveTop && e.haveLeft && e.haveCorner;
  }
}
int chooseSmall(const uint8_t *src, uint8_t *dst, unsigned stride,
                const Edges &edges, unsigned probable, int penalty,
                uint8_t &chosen) {
  uint8_t trial[16];
  int best = INT_MAX;
  for (unsigned mode = 0; mode < 9; mode++) {
    if (!allowed(mode, edges))
      continue;
    predictSmall(trial, 4, 4, mode, edges);
    int score =
        sad<4>(src, 16, trial, 4) + (mode == probable ? 0 : 3 * penalty);
    if (score < best) {
      best = score;
      chosen = uint8_t(mode);
      for (unsigned j = 0; j < 4; j++)
        std::copy_n(trial + j * 4, 4, dst + j * stride);
    }
  }
  return best;
}
unsigned chooseChroma(Picture &pic, unsigned index, const Neighbors &nb,
                      const SourceBlock &source) {
  auto a = nb.edges(pic, index, 1, 0, 8, false);
  auto b = nb.edges(pic, index, 2, 0, 8, false);
  int best = INT_MAX;
  unsigned chosen = 0;
  for (unsigned mode = 0; mode < 4; mode++) {
    if ((mode == 1 && !a.haveLeft) || (mode == 2 && !a.haveTop) ||
        (mode == 3 && !a.haveCorner))
      continue;
    uint8_t u[64], v[64];
    predictLarge(u, 8, true, mode, a);
    predictLarge(v, 8, true, mode, b);
    int score =
        sad<8>(source.plane(1), 8, u, 8) + sad<8>(source.plane(2), 8, v, 8);
    if (score < best) {
      best = score;
      chosen = mode;
    }
  }
  predictLarge(pic.dest(index, 1), pic.stride(1), true, chosen, a);
  predictLarge(pic.dest(index, 2), pic.stride(2), true, chosen, b);
  return chosen;
}
struct Match {
  Mv vector{};
  int cost = INT_MAX;
};
Match search(const Picture &ref, const SourceBlock &source, unsigned index,
             Mv predicted, Mv skip, int penalty) {
  int x = int(index % ref.width) * 16, y = int(index / ref.width) * 16;
  auto base = ref.image.plane(0).data();
  unsigned pitch = ref.width * 16;
  Match match;
  auto test = [&](int dx, int dy) {
    if (std::abs(dx) > 64 || std::abs(dy) > 64)
      return;
    Mv mv{int16_t(dx), int16_t(dy)};
    int px = x + (dx >> 2), py = y + (dy >> 2);
    uint8_t trial[256];
    int cost;
    if (!(dx & 3) && !(dy & 3) && px >= 0 && py >= 0 && px + 16 <= int(pitch) &&
        py + 16 <= int(ref.height) * 16)
      cost = sad<16>(source.samples, 16,
                     base + unsigned(py) * pitch + unsigned(px), pitch);
    else {
      interpolate(ref, 0, x, y, mv, 16, 16, trial, 16);
      cost = sad<16>(source.samples, 16, trial, 16);
    }
    if (mv != skip) {
      auto bits = [](int delta) {
        return 1 + 2 * int(std::bit_width(unsigned(std::abs(delta))));
      };
      cost += penalty * (bits(dx - predicted.x) + bits(dy - predicted.y) + 1);
    }
    if (cost < match.cost)
      match = {mv, cost};
  };
  test(skip.x, skip.y);
  if (match.cost <= penalty * 12)
    return match;
  test(0, 0);
  test(predicted.x, predicted.y);
  // Integer-pixel diamond, then half- and quarter-pixel refinement.
  for (int step : {32, 16, 8, 4, 2, 1}) {
    if (match.cost <= penalty * 12)
      break;
    Mv center = match.vector;
    for (int i = 0; i < 2; i++) {
      test(center.x - step, center.y);
      test(center.x + step, center.y);
      test(center.x, center.y - step);
      test(center.x, center.y + step);
      if (match.vector == center)
        break;
      center = match.vector;
    }
  }
  return match;
}
Block4 residual(const uint8_t *src, unsigned pitch, const uint8_t *dst,
                unsigned stride) {
  Block4 diff;
  for (unsigned y = 0; y < 4; y++)
    for (unsigned x = 0; x < 4; x++)
      diff[y * 4 + x] = src[y * pitch + x] - dst[y * stride + x];
  return forward4(diff);
}
int roundLevel(int v, int denominator) {
  return (v + (v < 0 ? -denominator / 2 : denominator / 2)) / denominator;
}
uint8_t quant(const Block4 &input, const Block4 &mult, Block4 &levels,
              bool acOnly) {
  uint8_t count = 0;
  for (unsigned i = unsigned(acOnly); i < 16; i++) {
    auto k = scan4[i];
    int level = quantize(input[k], mult[k]);
    levels[i] = level;
    count += level != 0;
  }
  return count;
}
void add(uint8_t *dst, unsigned stride, const Block4 &mult,
         const Block4 &levels, bool separate, int dc = 0) {
  Block4 raster{};
  raster[0] = dc;
  dequant4(raster, mult, std::span(levels).subspan(unsigned(separate)));
  add4(dst, stride, raster);
}
} // namespace
BlockEncoder::BlockEncoder(Picture &p, const Picture *prev, const Pps &pps,
                           int q)
    : pic(p), previous(prev), yMult(multiplier4(pps, q, 0)),
      cMult(multiplier4(pps, chromaQp(q, 0), 1)),
      penalty(std::max(1, yMult[0] / 2048)) {}
void BlockEncoder::process(unsigned index, const SourceBlock &src,
                           const Neighbors &nb, Levels &levels) {
  auto &m = pic.blocks[index];
  auto edge = nb.edges(pic, index, 0, 0, 16, false);
  int intra = INT_MAX;
  for (unsigned mode = 0; mode < 4; mode++) {
    if ((mode == 0 && !edge.haveTop) || (mode == 1 && !edge.haveLeft) ||
        (mode == 3 && !edge.haveCorner))
      continue;
    uint8_t prediction[256];
    predictLarge(prediction, 16, false, mode, edge);
    int cost = sad<16>(src.samples, 16, prediction, 16);
    if (cost < intra) {
      intra = cost;
      m.mode = mode;
    }
  }
  m.intra = m.i16 = true;
  Mv skip{};
  if (previous) {
    skip = skipVector(nb);
    auto match =
        search(*previous, src, index, predictor(nb, 0, 0), skip, penalty);
    if (match.cost <= intra + penalty * 16) {
      m.intra = m.i16 = false;
      for (auto &cell : m.motion) {
        cell.ref[0] = 0;
        cell.mv[0] = match.vector;
      }
      for (unsigned p = 0; p < 3; p++) {
        int n = p ? 8 : 16;
        interpolate(*previous, p, int(index % pic.width) * n,
                    int(index / pic.width) * n, match.vector, n, n,
                    pic.dest(index, p), pic.stride(p));
      }
    }
  }
  if (m.intra) {
    m.chroma = chooseChroma(pic, index, nb, src);
    // Reconstruct each 4x4 before evaluating its successors, just as the
    // decoder does. Replacing the whole macroblock discards the trial.
    if (intra > penalty * 22) {
      m.i16 = false;
      int cost = 16 * penalty;
      unsigned stride = unsigned(pic.stride(0));
      for (unsigned i = 0; i < 16 && cost < intra; i++) {
        unsigned b = zOrder[i];
        auto dst = pic.dest(index, 0) + offset(b, 4, stride);
        auto input = src.samples + offset(b, 4, 16);
        cost += chooseSmall(input, dst, stride,
                            nb.edges(pic, index, 0, b, 4, false),
                            nb.prevMode(m, b, false), penalty, m.modes[b]);
        auto t = residual(input, 16, dst, stride);
        m.nnz[b] = quant(t, yMult, levels.coeff[b], false);
        if (m.nnz[b]) {
          m.cbp |= 1u << (i / 4);
          add(dst, stride, yMult, levels.coeff[b], false);
        }
      }
      if (cost >= intra) {
        m.i16 = true;
        m.cbp = 0;
      }
    }
    if (m.i16)
      predictLarge(pic.dest(index, 0), pic.stride(0), false, m.mode, edge);
  }
  if (!m.intra || m.i16)
    luma(index, src, levels);
  chroma(index, src, levels);
  m.skip = !m.intra && !m.cbp && m.motion[0].mv[0] == skip;
}
void BlockEncoder::luma(unsigned index, const SourceBlock &src,
                        Levels &levels) {
  auto &m = pic.blocks[index];
  unsigned stride = unsigned(pic.stride(0));
  Block4 dc{};
  for (unsigned i = 0; i < 16; i++) {
    unsigned b = zOrder[i];
    auto dst = pic.dest(index, 0) + offset(b, 4, stride);
    auto t = residual(src.samples + offset(b, 4, 16), 16, dst, stride);
    m.nnz[b] = quant(t, yMult, levels.coeff[b], m.i16);
    if (m.nnz[b])
      m.cbp |= m.i16 ? 15u : 1u << (i / 4);
    dc[b] = t[0] * 4 / 25;
  }
  if (m.i16) {
    auto transform = hadamard4(dc);
    for (unsigned i = 0; i < 16; i++)
      levels.lumaDc[i] = roundLevel(16 * transform[scan4[i]], yMult[0]);
    dc = lumaDc(levels.lumaDc, yMult[0]);
  }
  for (unsigned b = 0; b < 16; b++)
    if (m.nnz[b] || (m.i16 && dc[b]))
      add(pic.dest(index, 0) + offset(b, 4, stride), stride, yMult,
          levels.coeff[b], m.i16, dc[b]);
}
void BlockEncoder::chroma(unsigned index, const SourceBlock &src,
                          Levels &levels) {
  auto &m = pic.blocks[index];
  unsigned stride = unsigned(pic.stride(1));
  bool haveDc = false, haveAc = false;
  for (unsigned p = 1; p <= 2; p++) {
    unsigned start = 16 + 4 * (p - 1);
    Dc2 dc{};
    for (unsigned i = 0; i < 4; i++) {
      unsigned b = start + i;
      auto dst = pic.dest(index, p) + offset(i, 2, stride);
      auto t = residual(src.plane(p) + offset(i, 2, 8), 8, dst, stride);
      m.nnz[b] = quant(t, cMult, levels.coeff[b], true);
      haveAc |= m.nnz[b] != 0;
      dc[i] = t[0] * 4 / 25;
    }
    auto &values = levels.chromaDc[p - 1];
    auto transform = hadamard2(dc);
    for (unsigned i = 0; i < 4; i++) {
      values[i] = roundLevel(32 * transform[i], cMult[0]);
      haveDc |= values[i] != 0;
    }
    dc = chromaDc(values, cMult[0]);
    for (unsigned i = 0; i < 4; i++) {
      unsigned b = start + i;
      if (m.nnz[b] || dc[i])
        add(pic.dest(index, p) + offset(i, 2, stride), stride, cMult,
            levels.coeff[b], true, dc[i]);
    }
  }
  m.cbp |= haveAc ? 32u : haveDc ? 16u : 0u;
}
} // namespace ye::avc
