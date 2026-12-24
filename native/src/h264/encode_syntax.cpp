#include "encode.hpp"
namespace ye::avc {
void writeBlock(Writer &w, const Mb &m, const Neighbors &nb,
                const Levels &levels, bool idr) {
  if (m.intra) {
    auto type =
        m.i16 ? 1 + m.mode + 4 * (m.cbp >> 4) + 12 * unsigned((m.cbp & 15) != 0)
              : 0;
    w.ue((idr ? 0 : 5) + type);
    if (!m.i16) {
      for (unsigned b : zOrder) {
        auto probable = nb.prevMode(m, b, false);
        auto chosen = unsigned(m.modes[b]);
        w.bit(probable == chosen);
        if (probable != chosen)
          w.put(chosen - (chosen > probable), 3);
      }
    }
    w.ue(m.chroma);
  } else {
    w.ue(0); // 16x16 inter with the only L0 reference
    auto mv = m.motion[0].mv[0], pred = predictor(nb, 0, 0);
    w.se(mv.x - pred.x);
    w.se(mv.y - pred.y);
  }
  if (!m.i16) {
    const auto &table = m.intra ? intraCbp : interCbp;
    auto it = std::find(std::begin(table), std::end(table), m.cbp);
    expect(it != std::end(table), "H264: invalid block pattern");
    w.ue(unsigned(it - std::begin(table)));
    if (!m.cbp)
      return;
  }
  w.se(0); // No macroblock QP changes.
  if (m.i16)
    writeCavlc(w, nb.nc(m, 0), levels.lumaDc);
  for (unsigned i = 0; i < 16; i++) {
    if (!(m.cbp & (1u << (i / 4))))
      continue;
    auto b = zOrder[i];
    writeCavlc(w, nb.nc(m, b),
               std::span(levels.coeff[b]).subspan(unsigned(m.i16)));
  }
  if (m.cbp >> 4) {
    for (auto &dc : levels.chromaDc)
      writeCavlc(w, 0, dc);
    if (m.cbp & 32)
      for (unsigned b = 16; b < 24; b++)
        writeCavlc(w, nb.nc(m, b), std::span(levels.coeff[b]).subspan(1));
  }
}
} // namespace ye::avc
