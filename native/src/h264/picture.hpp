#pragma once
#include "block.hpp"
#include "cabac.hpp"
#include <memory>
#include <ye/video.hpp>
namespace ye::avc {
struct Mv {
  int16_t x = 0, y = 0;
  bool operator==(const Mv &) const = default;
};
struct Motion {
  Mv mv[2]{};
  int8_t ref[2] = {-1, -1};
  uint8_t mvd[2][2] = {};
  bool direct = false;
};
struct Mb {
  unsigned slice = 0;
  bool intra = false, i16 = false, pcm = false, skip = false, tx8 = false,
       direct = false;
  int qp = 0;
  unsigned cbp = 0, mode = 0, chroma = 0;
  uint8_t modes[16]{};
  uint8_t nnz[24]{};
  bool dc[3]{};
  Motion motion[16]{};
};
struct SliceInfo {
  Deblock filter;
  uint64_t referenceId[2][16]{};
};
struct Picture {
  unsigned width, height; // macroblocks, including coded padding
  uint64_t id = 0;
  int64_t poc = 0;
  Image image;
  std::vector<Mb> blocks;
  std::vector<SliceInfo> slices;
  unsigned decoded = 0;
  Picture(unsigned w, unsigned h);
  int stride(unsigned plane) const { return int(width) * (plane ? 8 : 16); }
  uint8_t *dest(unsigned mb, unsigned plane);
  Image display(const Sps &) const;
  uint64_t refId(const Mb &mb, unsigned list, int ref) const;
};
struct Neighbors {
  const Mb *left = nullptr;
  const Mb *above = nullptr;
  const Mb *corner = nullptr;
  const Mb *right = nullptr;
  Neighbors(const Picture &pic, unsigned index, unsigned slice);
  unsigned prevMode(const Mb &m, unsigned b, bool constrained) const;
  Edges edges(Picture &, unsigned index, unsigned plane, unsigned b, unsigned n,
              bool constrained) const;
  std::pair<int, int> counts(const Mb &m, unsigned b) const;
  unsigned nc(const Mb &m, unsigned b) const;
};
struct Residual {
  Block4 small[24]{};
  Block8 large[4]{};
};
struct Reference {
  const Picture *picture = nullptr;
  bool longTerm = false;
};
struct Lists {
  Reference list[2][16]{};
};
struct SliceDecoder {
  Picture &pic;
  const Sps &sps;
  const Pps &pps;
  const Slice &header;
  Reader &r;
  const Lists &refs;
  int qp;
  std::optional<Cabac> cabac;
  bool lastDelta = false;
  unsigned number;
  SliceDecoder(Picture &, const Sps &, const Pps &, const Slice &, Reader &,
               const Lists &);
  unsigned decode(size_t endBits);
  unsigned macroblockType(const Neighbors &);
  bool inter(Mb &, unsigned, const Neighbors &, unsigned type);
  unsigned intraType(const Neighbors &, unsigned ctx);
  void intraModes(Mb &, const Neighbors &, unsigned type);
  void pcm(Mb &, unsigned index);
  void readPattern(Mb &, const Neighbors &);
  void updateQp(Mb &);
  void residual(Mb &, const Neighbors &, Residual &);
  void reconstruct(Mb &, unsigned index, const Neighbors &, const Residual &);
};
void deblock(Picture &);
} // namespace ye::avc
