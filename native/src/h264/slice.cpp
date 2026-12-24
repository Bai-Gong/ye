#include "syntax.hpp"
namespace ye::avc {
Slice Slice::parse(Reader &r, NalHeader header, const Sps &s, const Pps &p) {
  expect(s.progressive && !s.separatePlanes && s.chroma == 1 &&
             s.lumaDepth == 8 && s.chromaDepth == 8,
         "H264: expected progressive 8-bit 4:2:0");
  expect(header.type == 1 || header.type == 5, "H264: unsupported slice type");
  Slice h;
  h.first = r.ue();
  expect(h.first < uint64_t(s.mbWidth) * s.mbHeight,
         "H264: first macroblock out of range");
  unsigned type = r.ue(9) % 5;
  expect(type <= 2, "H264: SP/SI slice unsupported");
  h.type = Kind(type);
  h.pps = r.ue(255);
  expect(h.pps == p.id && p.spsId == s.id, "H264: missing slice parameters");
  h.number = r.get(s.frameBits);
  h.idr = header.type == 5;
  h.reference = header.reference != 0;
  if (h.idr) {
    expect(h.type == I && h.reference, "H264: invalid IDR slice");
    h.idrId = r.ue(65535);
  }
  if (s.pocType == 0) {
    h.poc = r.get(s.pocBits);
    if (p.bottomPoc)
      h.delta[1] = r.se();
  } else if (s.pocType == 1 && !s.fixedDelta) {
    h.delta[0] = r.se();
    if (p.bottomPoc)
      h.delta[1] = r.se();
  }
  if (p.redundant)
    expect(!r.ue(127), "H264: redundant slice unsupported");
  if (h.type == B)
    h.spatial = r.bit();
  unsigned lists = h.type == I ? 0 : h.type == B ? 2 : 1;
  bool overrideCounts = lists && r.bit();
  for (unsigned i = 0; i < lists; i++) {
    h.refs[i] = overrideCounts ? r.ue(15) + 1 : p.refs[i];
    expect(h.refs[i] <= 16, "H264: reference count");
  }
  for (unsigned i = 0; i < lists; i++)
    if (r.bit()) {
      auto &mods = h.modify[i];
      for (;;) {
        unsigned op = r.ue(3);
        if (op == 3)
          break;
        expect(mods.size() < h.refs[i], "H264: reference modifications");
        mods.push_back({op, r.ue(op == 2 ? 15 : (1u << s.frameBits) - 1)});
      }
    }
  h.weighted = (h.type == P && p.weighted) || (h.type == B && p.bipred == 1);
  h.implicit = h.type == B && p.bipred == 2;
  if (h.weighted) {
    h.denom[0] = r.ue(7);
    h.denom[1] = h.denom[2] = r.ue(7);
    for (unsigned i = 0; i < lists; i++)
      for (unsigned j = 0; j < h.refs[i]; j++) {
        auto &w = h.weights[i][j];
        for (unsigned k = 0; k < 3; k++)
          w[k].scale = 1 << h.denom[k];
        if (r.bit())
          w[0] = {r.se(-128, 127), r.se(-128, 127)};
        if (r.bit())
          for (unsigned k = 1; k <= 2; k++)
            w[k] = {r.se(-128, 127), r.se(-128, 127)};
      }
  }
  if (h.reference) {
    if (h.idr) {
      h.noOutput = r.bit();
      h.longTerm = r.bit();
    } else if ((h.adaptive = r.bit())) {
      for (;;) {
        unsigned op = r.ue(6);
        if (!op)
          break;
        expect(h.marks.size() < 64, "H264: MMCO count");
        Mark mark{op};
        if (op == 1 || op == 3)
          mark.difference = r.ue((1u << s.frameBits) - 1) + 1;
        if (op == 2 || op == 3 || op == 4 || op == 6)
          mark.index = r.ue(op == 4 ? 16 : 15);
        h.marks.push_back(mark);
      }
    }
  }
  if (p.cabac && h.type != I)
    h.init = r.ue(2);
  h.qp = p.qp + r.se(-p.qp, 51 - p.qp);
  auto &d = h.deblock;
  d.chroma[0] = p.chromaOffset[0];
  d.chroma[1] = p.chromaOffset[1];
  if (p.deblock) {
    d.mode = r.ue(2);
    if (d.mode != 1) {
      d.alpha = r.se(-6, 6) * 2;
      d.beta = r.se(-6, 6) * 2;
    }
  }
  return h;
}
} // namespace ye::avc
