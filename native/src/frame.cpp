#include <bit>
#include <stdexcept>
#include <ye/frame.hpp>
namespace ye {
namespace {
size_t mul(size_t a, size_t b) {
  if (b && a > SIZE_MAX / b)
    throw std::overflow_error("frame size");
  return a * b;
}
size_t add(size_t a, size_t b) {
  if (a > SIZE_MAX - b)
    throw std::overflow_error("frame size");
  return a + b;
}
} // namespace
size_t sampleBytes(Sample s) {
  constexpr std::array<size_t, 6> sizes{1, 2, 4, 8, 4, 8};
  return sizes.at(static_cast<unsigned>(s) / 2);
}
bool planar(Sample s) { return static_cast<unsigned>(s) % 2; }
size_t bufferBytes(Sample s, size_t channels, size_t frames) {
  return mul(mul(channels, frames), sampleBytes(s));
}
Layout layout(Pixel format, uint32_t width, uint32_t height, size_t alignment) {
  if (!width || !height || !std::has_single_bit(alignment))
    throw std::invalid_argument("frame dimensions or alignment");
  struct Format {
    unsigned planes, bytes, x, y, packed;
  };
  // YUV horizontal/vertical chroma divisors. Alpha always uses full dimensions.
  constexpr std::array<Format, 14> formats{{{1, 1, 1, 1, 1},
                                            {3, 1, 2, 2, 1},
                                            {3, 2, 2, 2, 1},
                                            {3, 1, 2, 1, 1},
                                            {3, 2, 2, 1, 1},
                                            {3, 1, 1, 1, 1},
                                            {3, 2, 1, 1, 1},
                                            {4, 1, 2, 2, 1},
                                            {2, 1, 2, 2, 1},
                                            {2, 1, 2, 2, 1},
                                            {1, 1, 1, 1, 3},
                                            {1, 1, 1, 1, 3},
                                            {1, 1, 1, 1, 4},
                                            {1, 1, 1, 1, 4}}};
  auto f = formats.at(static_cast<unsigned>(format));
  Layout result{width, height, format, f.planes};
  for (unsigned i = 0; i < f.planes; ++i) {
    bool chroma = i == 1 || i == 2;
    size_t cols = chroma ? 1 + (width - 1) / f.x : width;
    size_t rows = chroma ? 1 + (height - 1) / f.y : height;
    size_t rowBytes =
        mul(cols, (chroma && f.planes == 2 ? 2 : f.packed) * f.bytes);
    size_t stride = add(rowBytes, alignment - 1) & ~(alignment - 1);
    auto size = mul(stride, rows);
    result.planes[i] = {stride, rows, result.bytes, size};
    result.bytes = add(result.bytes, size);
  }
  return result;
}
} // namespace ye
