#pragma once
#include "bits.hpp"
namespace ye::avc {
struct Deblock {
  unsigned mode = 0;
  int alpha = 0, beta = 0;
  int chroma[2] = {};
};
struct Weight {
  int scale = 1, offset = 0;
};
struct Modification {
  unsigned op, arg;
};
struct Mark {
  unsigned op, difference = 0, index = 0;
};
struct Slice {
  enum Kind { P, B, I };
  unsigned first = 0;
  Kind type = I;
  unsigned pps = 0, number = 0, idrId = 0, poc = 0;
  bool idr = false, reference = false;
  int delta[2] = {};
  bool spatial = true;
  unsigned refs[2] = {};
  std::vector<Modification> modify[2];
  bool weighted = false, implicit = false;
  unsigned denom[3] = {};
  Weight weights[2][16][3]{};
  bool noOutput = false, longTerm = false, adaptive = false;
  std::vector<Mark> marks;
  unsigned init = 0;
  int qp = 26;
  Deblock deblock;
  static Slice parse(Reader &, NalHeader, const Sps &, const Pps &);
};
// Residual coefficients are in scan order. 4 for chroma DC, 15 for
// AC-only blocks, 16 for luma DC or all coefficients.
unsigned readCavlc(Reader &, unsigned nc, std::span<int> values);
unsigned writeCavlc(Writer &, unsigned nc, std::span<const int> values);
} // namespace ye::avc
