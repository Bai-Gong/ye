#pragma once
#include "syntax.hpp"
namespace ye::avc {
using Block4 = std::array<int, 16>;
using Block8 = std::array<int, 64>;
using Dc2 = std::array<int, 4>;
inline constexpr unsigned zOrder[] = {0, 1, 4,  5,  2,  3,  6,  7,
                                      8, 9, 12, 13, 10, 11, 14, 15};
inline constexpr unsigned intraCbp[] = {
    47, 31, 15, 0,  23, 27, 29, 30, 7,  11, 13, 14, 39, 43, 45, 46,
    16, 3,  5,  10, 12, 19, 21, 26, 28, 35, 37, 42, 44, 1,  2,  4,
    8,  17, 18, 20, 24, 6,  9,  22, 25, 32, 33, 34, 36, 40, 38, 41};
inline constexpr unsigned interCbp[] = {
    0,  16, 1,  2,  4,  8,  32, 3,  5,  10, 12, 15, 47, 7,  11, 13,
    14, 6,  9,  31, 35, 37, 42, 44, 33, 34, 36, 40, 39, 43, 45, 46,
    17, 18, 20, 24, 19, 21, 26, 28, 23, 27, 29, 30, 22, 25, 38, 41};
inline uint8_t clip(int x) { return uint8_t(std::clamp(x, 0, 255)); }
int chromaQp(int qp, int offset);
Block4 multiplier4(const Pps &, int qp, unsigned list);
Block8 multiplier8(const Pps &, int qp, unsigned list);
// Quantized levels use bitstream scan order. Transforms operate in raster
// order.
void dequant4(Block4 &dst, const Block4 &mult, std::span<const int> levels);
void dequant8(Block8 &dst, const Block8 &mult, const Block8 &levels);
Block4 lumaDc(const Block4 &levels, int multiplier);
Dc2 chromaDc(const Dc2 &levels, int multiplier);
void add4(uint8_t *dest, size_t stride, const Block4 &coeff);
void add8(uint8_t *dest, size_t stride, const Block8 &coeff);
Block4 forward4(const Block4 &residual);
Block4 hadamard4(const Block4 &values);
Dc2 hadamard2(const Dc2 &values);
int quantize(int transformed, int multiplier);
struct Edges {
  bool haveLeft = false, haveTop = false, haveCorner = false, haveRight = false;
  int left[16]{}, top[16]{}, corner = 0;
};
// The destination points to the first sample of this block. Only available
// neighbors may be read. Output can alias the reconstruction plane.
Edges gather(const uint8_t *dest, int stride, int size, bool left, bool top,
             bool corner, bool right);
void predictSmall(uint8_t *dest, int stride, int size, unsigned mode,
                  Edges edges);
void predictLarge(uint8_t *dest, int stride, bool chroma, unsigned mode,
                  const Edges &);
} // namespace ye::avc
