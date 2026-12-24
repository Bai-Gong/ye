#pragma once
#include "bytes.hpp"
#include "frame.hpp"
namespace ye {
struct PlaneView {
  ByteView bytes;
  size_t stride;
  void check(unsigned width, unsigned height) const;
};
struct YuvView {
  unsigned width, height;
  PlaneView y, u, v;
  void check() const;
};
// Packed output. Capture and decoder input may instead use strided YuvView.
class Image {
  Layout shape;
  Bytes pixels;

public:
  Image(Pixel format, unsigned width, unsigned height);
  Image(Pixel format, unsigned width, unsigned height, Bytes data);
  Color color{};
  Pixel format() const { return shape.format; }
  unsigned width() const { return shape.width; }
  unsigned height() const { return shape.height; }
  const Layout &info() const { return shape; }
  ByteView bytes() const { return pixels; }
  std::span<uint8_t> writable() { return pixels; }
  ByteView plane(unsigned index) const;
  std::span<uint8_t> plane(unsigned index);
  YuvView yuv() const;
};
Image copyYuv(YuvView input, Color color = {});
Image convertYuv(YuvView input, Pixel output, Color color = {});
Image convert(const Image &input, Pixel output);
Image scale(const Image &input, unsigned width, unsigned height);
Image crop(const Image &input, unsigned x, unsigned y, unsigned width,
           unsigned height);
// Clockwise in display coordinates. Rotation must be a multiple of 90.
Image rotate(const Image &input, unsigned degrees);
size_t nearestFrame(std::span<const Timestamp> sortedPts, Timestamp target);
std::vector<size_t> frameIndices(std::span<const Timestamp> pts, Rational rate,
                                 size_t limit = 16 * 1024 * 1024);
} // namespace ye
