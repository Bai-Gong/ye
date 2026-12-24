#include "picture.hpp"
namespace ye::avc {
namespace {
Image allocate(unsigned w, unsigned h) {
  expect(w && h && w <= 4096 && h <= 4096 && uint64_t(w) * h <= 139264,
         "H264: picture size");
  return Image(Pixel::Yuv420p, w * 16, h * 16);
}
} // namespace
Picture::Picture(unsigned w, unsigned h)
    : width(w), height(h), image(allocate(w, h)), blocks(w * h) {}
uint8_t *Picture::dest(unsigned mb, unsigned plane) {
  const unsigned n = plane ? 8 : 16;
  auto pixels = image.plane(plane);
  return pixels.data() + (mb / width) * n * (width * n) + (mb % width) * n;
}
Image Picture::display(const Sps &s) const {
  return crop(image, s.left, s.top, s.width(), s.height());
}
uint64_t Picture::refId(const Mb &mb, unsigned list, int ref) const {
  if (ref < 0)
    return 0;
  expect(ref < 16 && list < 2, "H264: reference index");
  return slices.at(mb.slice - 1).referenceId[list][unsigned(ref)];
}
Neighbors::Neighbors(const Picture &pic, unsigned i, unsigned slice) {
  auto same = [&](unsigned n) -> const Mb * {
    auto &mb = pic.blocks[n];
    return mb.slice == slice ? &mb : nullptr;
  };
  auto x = i % pic.width;
  if (x)
    left = same(i - 1);
  if (i >= pic.width) {
    above = same(i - pic.width);
    if (x)
      corner = same(i - pic.width - 1);
    if (x + 1 < pic.width)
      right = same(i - pic.width + 1);
  }
}
unsigned Neighbors::prevMode(const Mb &m, unsigned b, bool constrained) const {
  auto mode = [&](const Mb *neighbor, unsigned k) -> int {
    if (!neighbor || (constrained && !neighbor->intra))
      return -1;
    if (!neighbor->intra || neighbor->i16 || neighbor->pcm)
      return 2;
    return neighbor->modes[k];
  };
  int a = b % 4 ? m.modes[b - 1] : mode(left, b + 3);
  int t = b >= 4 ? m.modes[b - 4] : mode(above, b + 12);
  return a < 0 || t < 0 ? 2 : unsigned(std::min(a, t));
}
Edges Neighbors::edges(Picture &pic, unsigned index, unsigned plane, unsigned b,
                       unsigned n, bool constrained) const {
  auto allowed = [&](const Mb *mb) {
    return mb && (!constrained || mb->intra);
  };
  unsigned x = (b % 4) * 4, y = (b / 4) * 4;
  bool l = x || allowed(left), t = y || allowed(above);
  bool c = x ? (y || allowed(above)) : (y ? allowed(left) : allowed(corner));
  bool tr = false;
  if (!plane && n < 16) {
    if (!y)
      tr = x + n < 16 ? t : allowed(right);
    else if (x + n < 16)
      tr = zOrder[b - 4 + n / 4] < zOrder[b];
  }
  int stride = pic.stride(plane);
  return gather(pic.dest(index, plane) + y * unsigned(stride) + x, stride,
                int(n), l, t, c, tr);
}
std::pair<int, int> Neighbors::counts(const Mb &m, unsigned b) const {
  unsigned w = b < 16 ? 4 : 2, base = b < 16 ? 0 : b < 20 ? 16 : 20;
  int a = b % w ? m.nnz[b - 1] : left ? left->nnz[b + w - 1] : -1;
  int t = b >= base + w ? m.nnz[b - w]
          : above       ? above->nnz[b + (w - 1) * w]
                        : -1;
  return {a, t};
}
unsigned Neighbors::nc(const Mb &m, unsigned b) const {
  auto [a, t] = counts(m, b);
  if (a < 0 || t < 0)
    return unsigned(std::max({a, t, 0}));
  return unsigned(a + t + 1) / 2;
}
} // namespace ye::avc
