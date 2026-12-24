#pragma once
#include "motion.hpp"
#include <ye/h264.hpp>
namespace ye::avc {
struct SourceBlock {
  uint8_t samples[384];
  const uint8_t *plane(unsigned p) const {
    return samples + (p ? 256 + (p - 1) * 64 : 0);
  }
  SourceBlock(const YuvView &input, unsigned x, unsigned y);
};
struct Levels {
  Block4 lumaDc{};
  Dc2 chromaDc[2]{};
  Block4 coeff[24]{};
};
struct BlockEncoder {
  Picture &pic;
  const Picture *previous;
  Block4 yMult, cMult;
  int penalty;
  BlockEncoder(Picture &pic, const Picture *prev, const Pps &, int qp);
  // Select prediction and reconstruct using the decoder's inverse transforms.
  void process(unsigned index, const SourceBlock &, const Neighbors &,
               Levels &);
  void luma(unsigned index, const SourceBlock &, Levels &);
  void chroma(unsigned index, const SourceBlock &, Levels &);
};
void writeBlock(Writer &, const Mb &, const Neighbors &, const Levels &,
                bool idr);
} // namespace ye::avc
