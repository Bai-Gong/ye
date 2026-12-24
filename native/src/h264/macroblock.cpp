#include "picture.hpp"
namespace ye::avc {
SliceDecoder::SliceDecoder(Picture &picture, const Sps &s, const Pps &p,
                           const Slice &h, Reader &bits, const Lists &lists)
    : pic(picture), sps(s), pps(p), header(h), r(bits), refs(lists), qp(h.qp),
      number(unsigned(pic.slices.size()) + 1) {
  expect(number <= pic.blocks.size(), "H264: too many slices");
  if (p.cabac)
    cabac.emplace(bits, h);
  SliceInfo info{h.deblock};
  for (unsigned list = 0; list < 2; list++)
    for (unsigned j = 0; j < h.refs[list]; j++) {
      if (auto ref = refs.list[list][j].picture)
        info.referenceId[list][j] = ref->id;
    }
  pic.slices.push_back(info);
}
unsigned SliceDecoder::intraType(const Neighbors &nb, unsigned base) {
  if (!cabac)
    return r.ue(25);
  auto &c = *cabac;
  bool intra = header.type == Slice::I;
  auto large = [](const Mb *m) { return m && (m->i16 || m->pcm); };
  unsigned inc = intra ? unsigned(large(nb.left)) + large(nb.above) : 0;
  if (!c.bin(base + inc))
    return 0;
  if (c.terminate())
    return 25;
  if (intra)
    base += 2;
  unsigned type = 1 + 12 * c.bin(base + 1);
  if (c.bin(base + 2))
    type += 4 + 4 * c.bin(base + 2 + intra);
  type += 2 * c.bin(base + 3 + intra);
  type += c.bin(base + 3 + 2u * intra);
  return type;
}
void SliceDecoder::pcm(Mb &m, unsigned index) {
  r.align(!cabac);
  m.pcm = m.intra = true;
  m.qp = 0;
  m.cbp = 47;
  std::fill_n(m.nnz, 24, 16);
  std::fill_n(m.dc, 3, true);
  for (unsigned p = 0; p < 3; p++) {
    unsigned n = p ? 8 : 16;
    auto dest = pic.dest(index, p);
    for (unsigned y = 0; y < n; y++)
      for (unsigned x = 0; x < n; x++)
        dest[y * unsigned(pic.stride(p)) + x] = uint8_t(r.get(8));
  }
  lastDelta = false;
  if (cabac)
    cabac->restart();
}
void SliceDecoder::intraModes(Mb &m, const Neighbors &nb, unsigned type) {
  m.intra = true;
  if (type) {
    expect(type <= 24, "H264: I16 type");
    m.i16 = true;
    m.mode = (type - 1) % 4;
    m.cbp = (type > 12 ? 15u : 0u) + 16 * ((type - 1) / 4 % 3);
  } else {
    unsigned inc =
        unsigned(nb.left && nb.left->tx8) + (nb.above && nb.above->tx8);
    m.tx8 = pps.transform8 && (cabac ? cabac->bin(399 + inc) : r.bit());
    unsigned step = m.tx8 ? 4 : 1;
    for (unsigned i = 0; i < 16; i += step) {
      auto mode = nb.prevMode(m, zOrder[i], pps.constrained);
      if (!(cabac ? cabac->bin(68) : r.bit())) {
        unsigned rem = 0;
        if (cabac)
          for (unsigned k = 0; k < 3; k++)
            rem |= cabac->bin(69) << k;
        else
          rem = r.get(3);
        mode = rem + (rem >= mode);
      }
      for (unsigned j = 0; j < step; j++)
        m.modes[zOrder[i + j]] = uint8_t(mode);
    }
  }
  if (cabac) {
    unsigned inc =
        unsigned(nb.left && nb.left->chroma) + (nb.above && nb.above->chroma);
    if (cabac->bin(64 + inc))
      m.chroma = cabac->bin(67) ? 2 + cabac->bin(67) : 1;
  } else
    m.chroma = r.ue(3);
}
void SliceDecoder::readPattern(Mb &m, const Neighbors &nb) {
  if (m.i16)
    return;
  if (!cabac) {
    unsigned code = r.ue(47);
    m.cbp = m.intra ? intraCbp[code] : interCbp[code];
    return;
  }
  unsigned a = nb.left ? nb.left->cbp : 15, b = nb.above ? nb.above->cbp : 15;
  auto bit = [&](unsigned left, unsigned above) {
    return cabac->bin(73 + unsigned(!left) + 2u * !above);
  };
  m.cbp = bit(a & 2, b & 4);
  m.cbp |= bit(m.cbp & 1, b & 8) << 1;
  m.cbp |= bit(a & 8, m.cbp & 1) << 2;
  m.cbp |= bit(m.cbp & 4, m.cbp & 2) << 3;
  a >>= 4;
  b >>= 4;
  if (cabac->bin(77 + unsigned(a > 0) + 2u * (b > 0)))
    m.cbp |= (1 + cabac->bin(81 + unsigned(a == 2) + 2u * (b == 2))) << 4;
}
void SliceDecoder::updateQp(Mb &m) {
  int delta = 0;
  if (m.i16 || m.cbp) {
    if (!cabac)
      delta = r.se(-26, 25);
    else if (cabac->bin(60u + lastDelta)) {
      int code = 1;
      while (cabac->bin(code == 1 ? 62 : 63))
        expect(++code <= 52, "H264: QP delta");
      delta = (code & 1) ? (code + 1) / 2 : -code / 2;
    }
  }
  lastDelta = delta != 0;
  m.qp = qp = (qp + delta + 52) % 52;
}

unsigned SliceDecoder::decode(size_t endBits) {
  unsigned index = header.first, skip = 0;
  bool readRun = true;
  for (;;) {
    expect(index < pic.blocks.size(), "H264: macroblock exceeds picture");
    auto &mb = pic.blocks[index];
    expect(!mb.slice, "H264: overlapping macroblocks");
    mb.slice = number;
    Neighbors neighbors(pic, index, number);
    if (header.type != Slice::I) {
      if (cabac) {
        unsigned inc = unsigned(neighbors.left && !neighbors.left->skip) +
                       (neighbors.above && !neighbors.above->skip);
        mb.skip = cabac->bin((header.type == Slice::P ? 11u : 24u) + inc);
      } else {
        if (readRun)
          skip = r.ue(unsigned(pic.blocks.size()) - index);
        mb.skip = skip != 0;
        if (skip)
          --skip;
        readRun = !mb.skip;
      }
    }
    unsigned offset = header.type == Slice::I   ? 0
                      : header.type == Slice::P ? 5
                                                : 23;
    unsigned type = mb.skip ? 0 : macroblockType(neighbors);
    if (mb.skip) {
      inter(mb, index, neighbors, 0);
      mb.qp = qp;
      lastDelta = false;
    } else if (type == offset + 25)
      pcm(mb, index);
    else {
      bool allow8 = false;
      if (type >= offset)
        intraModes(mb, neighbors, type - offset);
      else
        allow8 = inter(mb, index, neighbors, type);
      readPattern(mb, neighbors);
      if (allow8 && pps.transform8 && (mb.cbp & 15)) {
        unsigned inc = unsigned(neighbors.left && neighbors.left->tx8) +
                       (neighbors.above && neighbors.above->tx8);
        mb.tx8 = cabac ? cabac->bin(399 + inc) : r.bit();
      }
      updateQp(mb);
      if (mb.intra || mb.cbp) {
        Residual values;
        residual(mb, neighbors, values);
        reconstruct(mb, index, neighbors, values);
      }
    }
    ++index;
    ++pic.decoded;
    if (cabac) {
      if (cabac->terminate())
        break;
    } else {
      expect(r.position() <= endBits, "H264: CAVLC slice overflow");
      if (!skip && r.position() == endBits)
        break;
    }
  }
  return index;
}
} // namespace ye::avc
