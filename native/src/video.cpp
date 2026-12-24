#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <ye/video.hpp>
namespace ye {
namespace {
Layout imageLayout(Pixel format, unsigned width, unsigned height) {
  if (width > 65536 || height > 65536 ||
      uint64_t(width) * height > 128u * 1024 * 1024)
    throw std::length_error("image dimensions");
  auto l = layout(format, width, height, 1);
  if (l.bytes > 512u * 1024 * 1024)
    throw std::length_error("image bytes");
  return l;
}
unsigned packed(Pixel p) {
  switch (p) {
  case Pixel::Rgba8:
  case Pixel::Bgra8:
    return 4;
  case Pixel::Rgb24:
  case Pixel::Bgr24:
    return 3;
  default:
    throw std::invalid_argument("packed RGB format required");
  }
}
bool bgr(Pixel p) { return p == Pixel::Bgra8 || p == Pixel::Bgr24; }
bool bt709(Color c) {
  if (c.matrix == 1)
    return true;
  if (c.matrix == 2 || c.matrix == 5 || c.matrix == 6)
    return false;
  throw std::invalid_argument("unsupported YUV color matrix");
}
uint8_t clip(int n) { return uint8_t(std::clamp(n, 0, 255)); }
uint8_t round8(double v) { return clip(int(v + 0.5)); }
struct Yuv {
  double y, u, v;
};
Yuv fromRgb(double r, double g, double b, bool hd, bool full) {
  if (hd) {
    double l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    double k = full ? 1.0 : 224.0 / 255.0;
    return {full ? l : 16.0 + (219.0 / 255.0) * l, 128.0 + k * (b - l) / 1.8556,
            128.0 + k * (r - l) / 1.5748};
  }
  if (full)
    return {(77 * r + 150 * g + 29 * b) / 256,
            128.0 + (-43 * r - 85 * g + 128 * b) / 256,
            128.0 + (128 * r - 107 * g - 21 * b) / 256};
  return {16.0 + (65.481 * r + 128.553 * g + 24.966 * b) / 255,
          128.0 + (-37.797 * r - 74.203 * g + 112 * b) / 255,
          128.0 + (112 * r - 93.786 * g - 18.214 * b) / 255};
}
Image encodeYuv(const Image &in) {
  auto w = in.width(), h = in.height(), channels = packed(in.format());
  auto p = in.bytes();
  bool hd = bt709(in.color), full = in.color.range == 2;
  unsigned r = bgr(in.format()) ? 2 : 0, b = 2 - r;
  Image out(Pixel::Yuv420p, w, h);
  out.color = in.color;
  auto y = out.plane(0), u = out.plane(1), v = out.plane(2);
  size_t chroma = 0;
  for (unsigned j = 0; j < h; j += 2) {
    for (unsigned i = 0; i < w; i += 2) {
      double sumU = 0, sumV = 0, count = 0;
      for (unsigned row = j; row < std::min(j + 2, h); row++)
        for (unsigned col = i; col < std::min(i + 2, w); col++) {
          size_t pos = size_t(row) * w + col, k = pos * channels;
          auto c = fromRgb(p[k + r], p[k + 1], p[k + b], hd, full);
          y[pos] = round8(c.y);
          sumU += c.u;
          sumV += c.v;
          count++;
        }
      u[chroma] = round8(sumU / count);
      v[chroma++] = round8(sumV / count);
    }
  }
  return out;
}
} // namespace
void PlaneView::check(unsigned w, unsigned h) const {
  if (!w || !h || stride < w || bytes.size() < w ||
      (bytes.size() - w) / stride < h - 1)
    throw std::invalid_argument("invalid plane or stride");
}
void YuvView::check() const {
  y.check(width, height);
  unsigned cw = width / 2 + width % 2, ch = height / 2 + height % 2;
  u.check(cw, ch);
  v.check(cw, ch);
}
Image::Image(Pixel f, unsigned w, unsigned h)
    : shape(imageLayout(f, w, h)), pixels(shape.bytes) {}
Image::Image(Pixel f, unsigned w, unsigned h, Bytes data)
    : shape(imageLayout(f, w, h)), pixels(std::move(data)) {
  if (shape.bytes != pixels.size())
    throw std::invalid_argument("pixel buffer length");
}
ByteView Image::plane(unsigned i) const {
  if (i >= shape.count || pixels.size() != shape.bytes)
    throw std::out_of_range("image plane");
  auto p = shape.planes[i];
  return bytes().subspan(p.offset, p.size);
}
std::span<uint8_t> Image::plane(unsigned i) {
  if (i >= shape.count || pixels.size() != shape.bytes)
    throw std::out_of_range("image plane");
  auto p = shape.planes[i];
  return writable().subspan(p.offset, p.size);
}
YuvView Image::yuv() const {
  if (format() != Pixel::Yuv420p)
    throw std::invalid_argument("YUV420p required");
  return {width(),
          height(),
          {plane(0), shape.planes[0].stride},
          {plane(1), shape.planes[1].stride},
          {plane(2), shape.planes[2].stride}};
}
Image copyYuv(YuvView input, Color color) {
  input.check();
  Image out(Pixel::Yuv420p, input.width, input.height);
  out.color = color;
  unsigned p = 0;
  for (auto s : {input.y, input.u, input.v}) {
    auto dst = out.plane(p);
    auto l = out.info().planes[p++];
    for (size_t y = 0; y < l.rows; y++)
      std::copy_n(s.bytes.data() + y * s.stride, l.stride,
                  dst.data() + y * l.stride);
  }
  return out;
}
Image convertYuv(YuvView a, Pixel fmt, Color color) {
  a.check();
  if (fmt == Pixel::Yuv420p)
    return copyYuv(a, color);
  auto channels = packed(fmt);
  unsigned red = bgr(fmt) ? 2 : 0, blue = 2 - red;
  static constexpr int matrix[4][6] = {{9539, 16, 13075, -3209, -6660, 16525},
                                       {8192, 0, 11485, -2819, -5850, 14516},
                                       {9539, 16, 14686, -1747, -4366, 17305},
                                       {8192, 0, 12901, -1534, -3835, 15201}};
  const auto &k = matrix[2 * bt709(color) + (color.range == 2)];
  Image out(fmt, a.width, a.height);
  out.color = color;
  auto dst = out.writable().data();
  for (unsigned j = 0; j < a.height; j++) {
    auto ys = a.y.bytes.data() + j * a.y.stride,
         us = a.u.bytes.data() + (j / 2) * a.u.stride,
         vs = a.v.bytes.data() + (j / 2) * a.v.stride;
    for (unsigned i = 0; i < a.width; i++) {
      int y = (ys[i] - k[1]) * k[0] + 4096, u = us[i / 2] - 128,
          v = vs[i / 2] - 128;
      dst[red] = clip((y + k[2] * v) >> 13);
      dst[1] = clip((y + k[3] * u + k[4] * v) >> 13);
      dst[blue] = clip((y + k[5] * u) >> 13);
      if (channels == 4)
        dst[3] = 255;
      dst += channels;
    }
  }
  return out;
}
Image convert(const Image &in, Pixel fmt) {
  if (in.format() == fmt)
    return in;
  if (in.format() == Pixel::Yuv420p)
    return convertYuv(in.yuv(), fmt, in.color);
  if (fmt == Pixel::Yuv420p)
    return encodeYuv(in);
  auto from = packed(in.format()), to = packed(fmt);
  unsigned r = bgr(in.format()) == bgr(fmt) ? 0 : 2;
  Image out(fmt, in.width(), in.height());
  out.color = in.color;
  auto src = in.bytes();
  auto dst = out.writable();
  for (size_t i = 0, j = 0; i < src.size(); i += from, j += to) {
    dst[j] = src[i + r];
    dst[j + 1] = src[i + 1];
    dst[j + 2] = src[i + 2 - r];
    if (to == 4)
      dst[j + 3] = from == 4 ? src[i + 3] : 255;
  }
  return out;
}
namespace {
struct Coordinate {
  unsigned a, b;
  double f;
  Coordinate(unsigned index, unsigned src, unsigned dst) {
    double x =
        std::clamp((index + 0.5) * src / dst - 0.5, 0.0, double(src - 1));
    a = unsigned(x);
    b = std::min(a + 1, src - 1);
    f = x - a;
  }
};
void scalePacked(const Image &in, Image &out, unsigned channels) {
  auto w = in.width(), h = in.height(), dw = out.width(), dh = out.height();
  auto src = in.plane(0);
  auto dst = out.plane(0);
  std::vector<Coordinate> xs;
  xs.reserve(dw);
  for (unsigned x = 0; x < dw; x++)
    xs.emplace_back(x, w, dw);
  size_t pos = 0;
  for (unsigned y = 0; y < dh; y++) {
    Coordinate v(y, h, dh);
    const auto *a = src.data() + size_t(v.a) * w * channels;
    const auto *b = src.data() + size_t(v.b) * w * channels;
    for (auto u : xs) {
      for (unsigned k = 0; k < channels; k++) {
        auto i = u.a * channels + k, j = u.b * channels + k;
        dst[pos++] =
            round8(a[i] * (1 - u.f) * (1 - v.f) + a[j] * u.f * (1 - v.f) +
                   b[i] * (1 - u.f) * v.f + b[j] * u.f * v.f);
      }
    }
  }
}
// Two separable passes. Each horizontal dot product keeps 7 fractional
// bits. Quantization error is carried to the next tap of the same kernel.
struct Axis {
  size_t count;
  std::vector<size_t> start;
  std::vector<int> weights;
  Axis(size_t src, size_t dst, int64_t unit) : start(dst) {
    int64_t w = int64_t(src), n = int64_t(dst);
    int64_t step = ((w << 16) + n / 2) / n;
    auto support = step <= 65536 ? 3 : 1 + (2 * w + n - 1) / n;
    int64_t taps = std::min(support, w <= 4 ? w : w - 2);
    count = size_t(taps);
    weights.resize(dst * count);
    int shift = 0;
    for (auto q = src / dst; q > 1; q >>= 1)
      ++shift;
    const int64_t multiplier = int64_t(1) << (24 - shift);
    std::vector<int64_t> coeff(count);
    int64_t center = step - 65536;
    for (size_t i = 0; i < dst; i++, center += step * 2) {
      int64_t left = (center - (taps - 2) * 65536) / 131072;
      int64_t pos = std::clamp<int64_t>(left, 0, w - taps);
      start[i] = size_t(pos);
      std::fill(coeff.begin(), coeff.end(), 0);
      int64_t sum = 0;
      for (int64_t j = left; j < left + taps; j++) {
        int64_t d = std::abs(j * 131072 - center) * 8192;
        if (step > 65536)
          d = d * n / w;
        int64_t value = std::max<int64_t>(0, (1 << 30) - d) * multiplier;
        auto k = std::clamp<int64_t>(j, 0, w - 1) - pos;
        coeff[size_t(k)] += value;
        sum += value;
      }
      if (!sum) {
        weights[i * count +
                size_t(std::clamp<int64_t>((center + 65536) / 131072 - pos, 0,
                                           taps - 1))] = int(unit);
        continue;
      }
      int64_t divisor = std::max<int64_t>(1, (sum + unit / 2) / unit),
              error = 0;
      for (size_t j = 0; j < count; j++) {
        int64_t v = coeff[j] + error;
        int64_t q = (v + (v >= 0 ? divisor / 2 : -divisor / 2)) / divisor;
        weights[i * count + j] = int(q);
        error = v - q * divisor;
      }
    }
  }
};
void scalePlane(ByteView src, size_t w, size_t h, std::span<uint8_t> dst,
                size_t dw, size_t dh) {
  Axis horizontal(w, dw, 1 << 14), vertical(h, dh, 1 << 12);
  // Keep a few reusable rows, avoiding a source-height by target-width
  // allocation.
  std::array<size_t, 3> cached{SIZE_MAX, SIZE_MAX, SIZE_MAX};
  std::vector<int> rows(3 * dw);
  std::vector<int64_t> sum(dw);
  for (size_t y = 0; y < dh; y++) {
    std::fill(sum.begin(), sum.end(), 0);
    for (size_t k = 0; k < vertical.count; k++) {
      auto weight = vertical.weights[y * vertical.count + k];
      if (!weight)
        continue;
      auto sy = vertical.start[y] + k, slot = sy % cached.size();
      auto row = rows.data() + slot * dw;
      if (cached[slot] != sy) {
        cached[slot] = sy;
        for (size_t x = 0; x < dw; x++) {
          auto base = src.data() + sy * w + horizontal.start[x];
          auto coef = horizontal.weights.data() + x * horizontal.count;
          int64_t acc = 0;
          for (size_t t = 0; t < horizontal.count; t++)
            acc += int64_t(base[t]) * coef[t];
          row[x] = int(std::min<int64_t>(acc >> 7, 32767));
        }
      }
      for (size_t x = 0; x < dw; x++)
        sum[x] += int64_t(row[x]) * weight;
    }
    for (size_t x = 0; x < dw; x++)
      dst[y * dw + x] = clip(int((sum[x] + (1 << 18)) >> 19));
  }
}
unsigned channels(Pixel p) {
  if (p == Pixel::Yuv420p || p == Pixel::Gray8)
    return 1;
  return packed(p);
}
} // namespace
Image scale(const Image &in, unsigned w, unsigned h) {
  unsigned c = channels(in.format());
  if (in.format() == Pixel::Yuv420p && ((in.width() | in.height() | w | h) & 1))
    throw std::invalid_argument("YUV420p scaling needs even dimensions");
  if (w == in.width() && h == in.height())
    return in;
  Image out(in.format(), w, h);
  out.color = in.color;
  if (c > 1)
    scalePacked(in, out, c);
  else
    for (unsigned p = 0; p < in.info().count; p++) {
      auto a = in.info().planes[p], b = out.info().planes[p];
      scalePlane(in.plane(p), a.stride, a.rows, out.plane(p), b.stride, b.rows);
    }
  return out;
}
Image crop(const Image &in, unsigned x, unsigned y, unsigned w, unsigned h) {
  unsigned c = channels(in.format());
  if (!w || !h || x > in.width() || y > in.height() || w > in.width() - x ||
      h > in.height() - y)
    throw std::invalid_argument("crop bounds");
  if (in.format() == Pixel::Yuv420p && ((w | h | x | y) & 1))
    throw std::invalid_argument("YUV420p crop needs even coordinates");
  Image out(in.format(), w, h);
  out.color = in.color;
  for (unsigned p = 0; p < in.info().count; p++) {
    auto a = in.info().planes[p], b = out.info().planes[p];
    auto from =
        in.plane(p).data() + (p ? y / 2 : y) * a.stride + (p ? x / 2 : x) * c;
    auto to = out.plane(p).data();
    for (size_t r = 0; r < b.rows; r++)
      std::copy_n(from + r * a.stride, b.stride, to + r * b.stride);
  }
  return out;
}
Image rotate(const Image &in, unsigned degrees) {
  if (degrees % 90)
    throw std::invalid_argument("rotation");
  degrees %= 360;
  if (!degrees)
    return in;
  auto c = channels(in.format());
  auto w = in.width(), h = in.height();
  if (degrees != 180)
    std::swap(w, h);
  Image out(in.format(), w, h);
  out.color = in.color;
  for (unsigned p = 0; p < in.info().count; p++) {
    auto a = in.info().planes[p], b = out.info().planes[p];
    auto from = in.plane(p).data();
    auto to = out.plane(p).data();
    for (size_t y = 0; y < a.rows; y++)
      for (size_t x = 0; x < a.stride / c; x++) {
        size_t dx = degrees == 90    ? a.rows - 1 - y
                    : degrees == 180 ? a.stride / c - 1 - x
                                     : y;
        size_t dy = degrees == 90    ? x
                    : degrees == 180 ? a.rows - 1 - y
                                     : a.stride / c - 1 - x;
        std::copy_n(from + y * a.stride + x * c, c,
                    to + dy * b.stride + dx * c);
      }
  }
  return out;
}
size_t nearestFrame(std::span<const Timestamp> pts, Timestamp t) {
  if (pts.empty())
    throw std::invalid_argument("no frames");
  auto first = pts.begin(), end = pts.end();
  auto r = std::lower_bound(first, end, t);
  if (r == first)
    return 0;
  if (r == end || (t - *(r - 1)) <= (*r - t))
    r = std::lower_bound(first, r, *(r - 1));
  return size_t(r - first);
}
std::vector<size_t> frameIndices(std::span<const Timestamp> pts, Rational rate,
                                 size_t limit) {
  if (rate.num() <= 0 || !std::is_sorted(pts.begin(), pts.end()))
    throw std::invalid_argument("frame rate or timestamp order");
  if (pts.empty())
    return {};
  auto last =
      (pts.back() - pts.front()).rescale(rate.inverse(), Rounding::Down).ticks;
  if (last < 0 || uint64_t(last) >= limit)
    throw std::length_error("too many output frames");
  std::vector<size_t> indices;
  indices.reserve(size_t(last) + 1);
  for (int64_t i = 0; i <= last; i++)
    indices.push_back(
        nearestFrame(pts, pts.front() + Timestamp::fromFrame(i, rate)));
  return indices;
}
} // namespace ye
