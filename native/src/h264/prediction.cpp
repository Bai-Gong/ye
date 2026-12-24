#include "block.hpp"
#include <numeric>
namespace ye::avc {
Edges gather(const uint8_t *dest, int stride, int n, bool left, bool top,
             bool corner, bool right) {
  Edges e{left, top, corner, right};
  if (corner)
    e.corner = dest[-stride - 1];
  if (left)
    for (int i = 0; i < n; i++)
      e.left[i] = dest[i * stride - 1];
  if (top)
    for (int i = 0; i < n; i++)
      e.top[i] = dest[i - stride];
  if (n < 16)
    for (int i = n; i < 2 * n; i++)
      e.top[i] = right ? dest[i - stride] : e.top[n - 1];
  return e;
}
namespace {
int half(int a, int b) { return (a + b + 1) >> 1; }
int quarter(int a, int b, int c) { return (a + 2 * b + c + 2) >> 2; }
void smooth(Edges &e) {
  auto original = e;
  auto filter = [&](int *dst, const int *src, int count) {
    for (int i = 0; i < count; i++) {
      int a = i ? src[i - 1] : (original.haveCorner ? original.corner : src[0]);
      int b = src[i], c = i + 1 < count ? src[i + 1] : src[i];
      dst[i] = quarter(a, b, c);
    }
  };
  filter(e.left, original.left, 8);
  filter(e.top, original.top, 16);
  e.corner = quarter(original.left[0], original.corner, original.top[0]);
}
int average(const Edges &e, int n) {
  int sum = 0, k = 0;
  if (e.haveLeft) {
    sum += std::accumulate(e.left, e.left + n, 0);
    k += n;
  }
  if (e.haveTop) {
    sum += std::accumulate(e.top, e.top + n, 0);
    k += n;
  }
  return k ? (sum + k / 2) / k : 128;
}
void chromaDcPred(uint8_t *dst, int stride, const Edges &e) {
  for (int j = 0; j < 2; j++)
    for (int i = 0; i < 2; i++) {
      int sum = 0, k = 0;
      if (e.haveLeft && (i <= j || !e.haveTop)) {
        sum += std::accumulate(e.left + 4 * j, e.left + 4 * j + 4, 0);
        k += 4;
      }
      if (e.haveTop && (j <= i || !e.haveLeft)) {
        sum += std::accumulate(e.top + 4 * i, e.top + 4 * i + 4, 0);
        k += 4;
      }
      auto value = uint8_t(k ? (sum + k / 2) / k : 128);
      for (int row = 0; row < 4; row++)
        std::fill_n(dst + (j * 4 + row) * stride + i * 4, 4, value);
    }
}
void planePred(uint8_t *dst, int stride, int n, const Edges &e) {
  expect(e.haveCorner && e.haveTop && e.haveLeft,
         "H264: plane needs neighbors");
  auto gradient = [&](const int *v) {
    int sum = 0;
    for (int i = 1; i <= n / 2; i++)
      sum +=
          i * (v[n / 2 - 1 + i] - (i == n / 2 ? e.corner : v[n / 2 - 1 - i]));
    return n == 8 ? (17 * sum + 16) >> 5 : (5 * sum + 32) >> 6;
  };
  int a = 16 * (e.left[n - 1] + e.top[n - 1]);
  int b = gradient(e.top), c = gradient(e.left);
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      dst[y * stride + x] =
          clip((a + b * (x - n / 2 + 1) + c * (y - n / 2 + 1) + 16) >> 5);
}
void simple(uint8_t *dst, int stride, int n, unsigned mode, const Edges &e) {
  expect((mode != 0 || e.haveTop) && (mode != 1 || e.haveLeft),
         "H264: missing prediction edge");
  int dc = mode == 2 ? average(e, n) : 0;
  for (int y = 0; y < n; y++) {
    if (!mode)
      std::copy_n(e.top, n, dst + y * stride);
    else
      std::fill_n(dst + y * stride, n, uint8_t(mode == 1 ? e.left[y] : dc));
  }
}
} // namespace
void predictLarge(uint8_t *dst, int stride, bool chroma, unsigned mode,
                  const Edges &e) {
  int n = chroma ? 8 : 16;
  expect(mode < 4, "H264: large intra mode");
  if (mode == 3)
    planePred(dst, stride, n, e);
  else if (chroma && mode == 0)
    chromaDcPred(dst, stride, e);
  else
    simple(dst, stride, n, chroma && mode == 2 ? 0 : mode, e);
}
// Directional predictions use the same coordinates for 4x4 and 8x8.
// Edge index zero is the upper-left sample. Negative steps move down.
void predictSmall(uint8_t *dst, int stride, int n, unsigned mode, Edges e) {
  expect((n == 4 || n == 8) && mode <= 8, "H264: small intra mode");
  if (n == 8)
    smooth(e);
  if (mode < 3) {
    simple(dst, stride, n, mode, e);
    return;
  }
  if (mode == 3 || mode == 7)
    expect(e.haveTop, "H264: missing top");
  else if (mode == 8)
    expect(e.haveLeft, "H264: missing left");
  else
    expect(e.haveTop && e.haveLeft && e.haveCorner,
           "H264: missing prediction edges");
  auto edge = [&](int offset, bool transpose = false) {
    if (transpose)
      offset = -offset;
    if (!offset)
      return e.corner;
    return offset > 0 ? e.top[std::min(offset, 2 * n) - 1]
                      : e.left[std::min(-offset, n) - 1];
  };
  auto centered = [&](int i, bool transpose = false) {
    return quarter(edge(i - 1, transpose), edge(i, transpose),
                   edge(i + 1, transpose));
  };
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) {
      int value;
      if (mode == 3)
        value = centered(x + y + 2);
      else if (mode == 4)
        value = centered(x - y);
      else if (mode == 5 || mode == 6) {
        bool flip = mode == 6;
        int z = flip ? 2 * y - x : 2 * x - y;
        if (z < 0)
          value = centered(z + 1, flip);
        else if (z & 1)
          value = centered((z + 1) / 2, flip);
        else
          value = half(edge(z / 2, flip), edge(z / 2 + 1, flip));
      } else {
        bool flip = mode == 8;
        int z = flip ? 2 * y + x : 2 * x + y;
        int k = z / 2 + 1;
        value = (z & 1) ? centered(k + 1, flip)
                        : half(edge(k, flip), edge(k + 1, flip));
      }
      dst[y * stride + x] = uint8_t(value);
    }
}
} // namespace ye::avc
