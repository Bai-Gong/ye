#include "motion.hpp"
namespace ye::avc {
namespace {
struct PlaneSampler {
  const uint8_t *data;
  int width, height;
  int sample(int x, int y) const {
    return data[size_t(std::clamp(y, 0, height - 1)) * unsigned(width) +
                unsigned(std::clamp(x, 0, width - 1))];
  }
  static int kernel(int a, int b, int c, int d, int e, int f) {
    return a + f - 5 * (b + e) + 20 * (c + d);
  }
  int horizontal(int x, int y) const {
    return kernel(sample(x - 2, y), sample(x - 1, y), sample(x, y),
                  sample(x + 1, y), sample(x + 2, y), sample(x + 3, y));
  }
  int halfX(int x, int y) const { return clip((horizontal(x, y) + 16) >> 5); }
  int halfY(int x, int y) const {
    int v = kernel(sample(x, y - 2), sample(x, y - 1), sample(x, y),
                   sample(x, y + 1), sample(x, y + 2), sample(x, y + 3));
    return clip((v + 16) >> 5);
  }
  int center(int x, int y) const {
    int v = kernel(horizontal(x, y - 2), horizontal(x, y - 1), horizontal(x, y),
                   horizontal(x, y + 1), horizontal(x, y + 2),
                   horizontal(x, y + 3));
    return clip((v + 512) >> 10);
  }
  int luma(int x, int y, int fx, int fy) const {
    auto avg = [](int a, int b) { return (a + b + 1) >> 1; };
    if (!fx && !fy)
      return sample(x, y);
    if (!fy)
      return fx == 2 ? halfX(x, y) : avg(halfX(x, y), sample(x + (fx == 3), y));
    if (!fx)
      return fy == 2 ? halfY(x, y) : avg(halfY(x, y), sample(x, y + (fy == 3)));
    if (fx == 2 && fy == 2)
      return center(x, y);
    if (fx == 2)
      return avg(center(x, y), halfX(x, y + (fy == 3)));
    if (fy == 2)
      return avg(center(x, y), halfY(x + (fx == 3), y));
    return avg(halfX(x, y + (fy == 3)), halfY(x + (fx == 3), y));
  }
  int chroma(int x, int y, int fx, int fy) const {
    return ((8 - fy) * ((8 - fx) * sample(x, y) + fx * sample(x + 1, y)) +
            fy * ((8 - fx) * sample(x, y + 1) + fx * sample(x + 1, y + 1)) +
            32) >>
           6;
  }
};
void blend(Picture &pic, unsigned index, unsigned bx, unsigned by, int size,
           const Motion &m, const Slice &s, const Lists &refs) {
  Reference ref[2];
  for (unsigned l = 0; l < 2; l++)
    if (m.ref[l] >= 0) {
      expect(unsigned(m.ref[l]) < s.refs[l], "H264: invalid motion reference");
      ref[l] = refs.list[l][unsigned(m.ref[l])];
      expect(ref[l].picture, "H264: unavailable prediction frame");
    }
  expect(ref[0].picture || ref[1].picture, "H264: missing motion references");
  bool both = ref[0].picture && ref[1].picture;
  unsigned first = ref[0].picture ? 0 : 1;
  int implicit = 32;
  if (both && s.implicit && !ref[0].longTerm && !ref[1].longTerm &&
      ref[0].picture->poc != ref[1].picture->poc) {
    int scale = distanceScale(pic.poc, ref[0], ref[1]);
    if (auto weight = scale >> 2; weight >= -64 && weight <= 128)
      implicit = weight;
  }
  for (unsigned p = 0; p < 3; p++) {
    int stride = pic.stride(p), n = p ? size / 2 : size;
    int dx = int(bx) * (p ? 2 : 4), dy = int(by) * (p ? 2 : 4);
    auto out = pic.dest(index, p) + dy * stride + dx;
    int x = int(index % pic.width) * (p ? 8 : 16) + dx,
        y = int(index / pic.width) * (p ? 8 : 16) + dy;
    interpolate(*ref[first].picture, p, x, y, m.mv[first], n, n, out, stride);
    uint8_t second[256];
    if (both)
      interpolate(*ref[1].picture, p, x, y, m.mv[1], n, n, second, n);
    if (!both && !s.weighted)
      continue;
    auto w = s.weights[first][unsigned(m.ref[first])][p];
    Weight other = both ? s.weights[1][unsigned(m.ref[1])][p] : Weight{};
    unsigned denom = s.denom[p];
    if (both && s.implicit) {
      w.scale = 64 - implicit;
      other.scale = implicit;
      denom = 5;
    }
    int bias = both ? (w.offset + other.offset + 1) >> 1 : w.offset;
    unsigned shift = denom + both;
    int round = shift ? 1 << (shift - 1) : 0;
    if (!both && w.scale == (1 << denom) && !bias)
      continue;
    for (int j = 0; j < n; j++)
      for (int i = 0; i < n; i++) {
        auto &a = out[j * stride + i];
        int value = w.scale * a + (both ? other.scale * second[j * n + i] : 0);
        a = clip(((value + round) >> shift) + bias);
      }
  }
}
} // namespace
int distanceScale(int64_t poc, const Reference &past, const Reference &future) {
  int td = int(
      std::clamp<int64_t>(future.picture->poc - past.picture->poc, -128, 127));
  if (!td || past.longTerm)
    return 256;
  int tb = int(std::clamp<int64_t>(poc - past.picture->poc, -128, 127));
  int tx = (16384 + std::abs(td / 2)) / td;
  return std::clamp((tb * tx + 32) >> 6, -1024, 1023);
}
void interpolate(const Picture &reference, unsigned plane, int x, int y, Mv mv,
                 int w, int h, uint8_t *out, int stride) {
  auto src = reference.image.plane(plane);
  PlaneSampler grid{src.data(), reference.stride(plane),
                    int(reference.height) * (plane ? 8 : 16)};
  unsigned bits = plane ? 3 : 2;
  int mask = (1 << bits) - 1;
  int fx = mv.x & mask, fy = mv.y & mask;
  x += mv.x >> bits;
  y += mv.y >> bits;
  if (!fx && !fy && x >= 0 && y >= 0 && x + w <= grid.width &&
      y + h <= grid.height) {
    for (int j = 0; j < h; j++)
      std::copy_n(grid.data + size_t(y + j) * unsigned(grid.width) + x, w,
                  out + j * stride);
    return;
  }
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      out[j * stride + i] = uint8_t(plane ? grid.chroma(x + i, y + j, fx, fy)
                                          : grid.luma(x + i, y + j, fx, fy));
}
void compensate(Picture &pic, unsigned index, const Mb &mb, const Slice &s,
                const Lists &lists) {
  auto same = [](const Motion &a, const Motion &b) {
    return a.ref[0] == b.ref[0] && a.ref[1] == b.ref[1] && a.mv[0] == b.mv[0] &&
           a.mv[1] == b.mv[1];
  };
  if (std::all_of(mb.motion + 1, mb.motion + 16,
                  [&](const auto &a) { return same(a, mb.motion[0]); })) {
    blend(pic, index, 0, 0, 16, mb.motion[0], s, lists);
    return;
  }
  for (unsigned k = 0; k < 16; k++) {
    auto &mv = mb.motion[k];
    blend(pic, index, k % 4, k / 4, 4, mv, s, lists);
  }
}
} // namespace ye::avc
