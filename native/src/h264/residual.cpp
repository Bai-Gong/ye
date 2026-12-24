#include "picture.hpp"
namespace ye::avc {
void SliceDecoder::residual(Mb &m, const Neighbors &nb, Residual &out) {
  unsigned list = m.intra ? 0 : 3;
  auto read = [&](unsigned cat, unsigned b, std::span<int> values) {
    if (!cabac)
      return readCavlc(r, nb.nc(m, b), values);
    if (cat == 0 || cat == 3) {
      auto dc = [&](const Mb *neighbor) {
        return neighbor ? neighbor->dc[b < 16 ? 0 : b < 20 ? 1 : 2] : m.intra;
      };
      return cabac->residual(cat, dc(nb.left), dc(nb.above), values);
    }
    auto [left, above] = nb.counts(m, b);
    return cabac->residual(cat, left < 0 ? m.intra : left != 0,
                           above < 0 ? m.intra : above != 0, values);
  };
  if (m.i16 || (m.cbp & 15)) {
    if (m.tx8) {
      auto mult = multiplier8(pps, qp, m.intra ? 0 : 1);
      for (unsigned q = 0; q < 4; q++) {
        if (!(m.cbp & (1u << q)))
          continue;
        Block8 levels;
        if (cabac) {
          auto count = cabac->residual(5, false, false, levels);
          for (unsigned i = 0; i < 4; i++)
            m.nnz[zOrder[4 * q + i]] = uint8_t(count);
        } else {
          for (unsigned k = 0; k < 4; k++) {
            auto b = zOrder[4 * q + k];
            Block4 part;
            m.nnz[b] = uint8_t(readCavlc(r, nb.nc(m, b), part));
            for (unsigned i = 0; i < 16; i++)
              levels[4 * i + k] = part[i];
          }
        }
        dequant8(out.large[q], mult, levels);
      }
    } else {
      auto mult = multiplier4(pps, qp, list);
      if (m.i16) {
        Block4 levels;
        m.dc[0] = read(0, 0, levels) != 0;
        auto dc = lumaDc(levels, mult[0]);
        for (unsigned i = 0; i < 16; i++)
          out.small[i][0] = dc[i];
      }
      for (unsigned i = 0; i < 16; i++)
        if (m.cbp & (1u << (i / 4))) {
          unsigned b = zOrder[i];
          Block4 buffer;
          std::span<int> levels(buffer.data(), m.i16 ? 15 : 16);
          m.nnz[b] = uint8_t(read(m.i16 ? 1 : 2, b, levels));
          if (m.nnz[b])
            dequant4(out.small[b], mult, levels);
        }
    }
  }
  if (m.cbp >> 4) {
    Block4 mult[2];
    for (unsigned c = 0; c < 2; c++) {
      unsigned b = 16 + c * 4;
      int qpc = chromaQp(qp, pps.chromaOffset[c]);
      mult[c] = multiplier4(pps, qpc, list + 1 + c);
      Dc2 levels;
      m.dc[1 + c] = read(3, b, levels) != 0;
      auto dc = chromaDc(levels, mult[c][0]);
      for (unsigned i = 0; i < 4; i++)
        out.small[b + i][0] = dc[i];
    }
    if (m.cbp & 32)
      for (unsigned b = 16; b < 24; b++) {
        std::array<int, 15> levels;
        m.nnz[b] = uint8_t(read(4, b, levels));
        if (m.nnz[b])
          dequant4(out.small[b], mult[(b - 16) / 4], levels);
      }
  }
}
void SliceDecoder::reconstruct(Mb &m, unsigned index, const Neighbors &nb,
                               const Residual &res) {
  auto yplane = pic.dest(index, 0);
  auto stride = unsigned(pic.stride(0));
  if (m.i16)
    predictLarge(yplane, int(stride), false, m.mode,
                 nb.edges(pic, index, 0, 0, 16, pps.constrained));
  for (unsigned i = 0; i < 16; i += m.tx8 ? 4 : 1) {
    unsigned b = zOrder[i];
    auto dst = yplane + (b / 4) * 4 * stride + (b % 4) * 4;
    if (m.intra && !m.i16) {
      auto n = m.tx8 ? 8u : 4u;
      predictSmall(dst, int(stride), int(n), m.modes[b],
                   nb.edges(pic, index, 0, b, n, pps.constrained));
    }
    if (m.tx8) {
      if (m.cbp & (1u << (i / 4)))
        add8(dst, stride, res.large[i / 4]);
    } else if (m.nnz[b] || res.small[b][0])
      add4(dst, stride, res.small[b]);
  }
  for (unsigned p = 1; p <= 2; p++) {
    auto dest = pic.dest(index, p);
    auto pitch = unsigned(pic.stride(p));
    if (m.intra)
      predictLarge(dest, int(pitch), true, m.chroma,
                   nb.edges(pic, index, p, 0, 8, pps.constrained));
    for (unsigned k = 0; k < 4; k++) {
      auto b = 16 + 4 * (p - 1) + k;
      if (m.nnz[b] || res.small[b][0])
        add4(dest + (k / 2) * 4 * pitch + (k % 2) * 4, pitch, res.small[b]);
    }
  }
}
} // namespace ye::avc
