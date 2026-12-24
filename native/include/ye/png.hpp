#pragma once
#include "bytes.hpp"
namespace ye {
enum class Deflate { Stored, FixedHuffman };
enum class PngFilter { Raw, Sub, Adaptive };
std::uint32_t crc32(ByteView);
std::uint32_t adler32(ByteView);
// Input is packed, unpremultiplied RGBA8 with no row padding.
Bytes encodePng(std::uint32_t width, std::uint32_t height, ByteView rgba,
                Deflate profile = Deflate::FixedHuffman,
                PngFilter strategy = PngFilter::Adaptive);
} // namespace ye
