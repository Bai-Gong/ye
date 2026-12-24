#pragma once
#include "time.hpp"
#include <array>
#include <cstddef>
#include <optional>
#include <vector>
namespace ye {
enum class MediaType { Video, Audio, Subtitle, Unknown };
enum class Pixel {
  Gray8,
  Yuv420p,
  Yuv420p10Le,
  Yuv422p,
  Yuv422p10Le,
  Yuv444p,
  Yuv444p10Le,
  Yuva420p,
  Nv12,
  Nv21,
  Rgb24,
  Bgr24,
  Rgba8,
  Bgra8
};
enum class Sample {
  U8,
  U8P,
  I16,
  I16P,
  I32,
  I32P,
  I64,
  I64P,
  F32,
  F32P,
  F64,
  F64P
};
std::size_t sampleBytes(Sample);
bool planar(Sample);
std::size_t bufferBytes(Sample, std::size_t channels, std::size_t frames);
struct Plane {
  std::size_t stride{}, rows{}, offset{}, size{};
};
struct Layout {
  std::uint32_t width, height;
  Pixel format;
  unsigned count;
  std::array<Plane, 4> planes{};
  std::size_t bytes{};
};
Layout layout(Pixel format, std::uint32_t width, std::uint32_t height,
              std::size_t alignment = 64);
// Preserve original H.273 codes when a file contains unfamiliar values.
struct Color {
  std::uint8_t primaries = 2, transfer = 2, matrix = 2, range = 0,
               chromaLocation = 0;
};
struct Packet {
  std::uint32_t stream{};
  std::optional<Timestamp> pts, dts, duration;
  bool keyframe{};
  std::vector<std::uint8_t> data;
};
} // namespace ye
