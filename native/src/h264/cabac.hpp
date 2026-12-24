#pragma once
#include "syntax.hpp"
namespace ye::avc {
class Cabac {
  Reader &bits;
  unsigned range = 510, offset = 0;
  std::array<uint8_t, 460> states{};
  void normalize();

public:
  Cabac(Reader &, const Slice &);
  void restart();
  unsigned decision(uint8_t &state);
  unsigned bin(unsigned index) { return decision(states.at(index)); }
  unsigned bypass();
  int sign(int magnitude) { return bypass() ? -magnitude : magnitude; }
  unsigned extended(unsigned k, unsigned max);
  bool terminate();
  // Neighbors are the two coded-block flags (including inferred flags).
  unsigned residual(unsigned category, bool left, bool above,
                    std::span<int> values);
};
} // namespace ye::avc
