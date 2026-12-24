#include "bits.hpp"
namespace ye::avc {
namespace {
// Default non-flat scaling matrices, H.264 section 7.4.2.1.
constexpr uint8_t jvt4[2][16] = {
    {
        6,
        13,
        20,
        28,
        13,
        20,
        28,
        32,
        20,
        28,
        32,
        37,
        28,
        32,
        37,
        42,
    },
    {
        10,
        14,
        20,
        24,
        14,
        20,
        24,
        27,
        20,
        24,
        27,
        30,
        24,
        27,
        30,
        34,
    },
};
constexpr uint8_t jvt8[2][64] = {
    {
        6,  10, 13, 16, 18, 23, 25, 27, 10, 11, 16, 18, 23, 25, 27, 29,
        13, 16, 18, 23, 25, 27, 29, 31, 16, 18, 23, 25, 27, 29, 31, 33,
        18, 23, 25, 27, 29, 31, 33, 36, 23, 25, 27, 29, 31, 33, 36, 38,
        25, 27, 29, 31, 33, 36, 38, 40, 27, 29, 31, 33, 36, 38, 40, 42,
    },
    {
        9,  13, 15, 17, 19, 21, 22, 24, 13, 13, 17, 19, 21, 22, 24, 25,
        15, 17, 19, 21, 22, 24, 25, 27, 17, 19, 21, 22, 24, 25, 27, 28,
        19, 21, 22, 24, 25, 27, 28, 30, 21, 22, 24, 25, 27, 28, 30, 32,
        22, 24, 25, 27, 28, 30, 32, 33, 24, 25, 27, 28, 30, 32, 33, 35,
    },
};
template <size_t N>
void list(Reader &r, std::array<uint8_t, N> &out, const uint8_t *defaults,
          const uint8_t *fallback) {
  if (!r.bit()) {
    std::copy_n(fallback, N, out.begin());
    return;
  }
  int last = 8, next = 8;
  for (size_t i = 0; i < N; i++) {
    if (next)
      next = (last + r.se(-128, 127)) & 255;
    if (!i && !next) {
      std::copy_n(defaults, N, out.begin());
      return;
    }
    if (next)
      last = next;
    out[N == 16 ? scan4[i] : scan8[i]] = uint8_t(last);
  }
}
Scaling matrices(Reader &r, unsigned largeCount,
                 const Scaling *base = nullptr) {
  Scaling s;
  for (unsigned i = 0; i < 6; i++) {
    auto def = jvt4[i / 3];
    auto backup = i % 3  ? s.small[i - 1].data()
                  : base ? base->small[i].data()
                         : def;
    list(r, s.small[i], def, backup);
  }
  for (unsigned i = 0; i < largeCount; i++) {
    auto def = jvt8[i % 2];
    auto backup = i >= 2 ? s.large[i - 2].data()
                  : base ? base->large[i].data()
                         : def;
    list(r, s.large[i], def, backup);
  }
  return s;
}
bool high(unsigned profile) {
  switch (profile) {
  case 44:
  case 83:
  case 86:
  case 100:
  case 110:
  case 118:
  case 122:
  case 128:
  case 134:
  case 135:
  case 138:
  case 139:
  case 144:
  case 244:
    return true;
  default:
    return false;
  }
}
void hrd(Reader &r) {
  unsigned count = 1 + r.ue(31);
  r.skip(8);
  for (unsigned i = 0; i < count; i++) {
    r.ue();
    r.ue();
    r.skip(1);
  }
  r.skip(20);
}
void vuiParameters(Reader &r, Sps &s) {
  if (r.bit() && r.get(8) == 255)
    r.skip(32);
  if (r.bit())
    r.skip(1);
  if (r.bit()) {
    r.skip(3);
    s.color.range = r.bit() ? 2 : 1;
    if (r.bit()) {
      s.color.primaries = uint8_t(r.get(8));
      s.color.transfer = uint8_t(r.get(8));
      s.color.matrix = uint8_t(r.get(8));
    }
  }
  if (r.bit()) {
    s.color.chromaLocation = uint8_t(r.ue(5) + 1);
    r.ue(5);
  }
  if (r.bit()) {
    s.tickUnits = r.get(32);
    s.timeScale = r.get(32);
    s.fixedFps = r.bit();
  }
  bool nal = r.bit();
  if (nal)
    hrd(r);
  bool vcl = r.bit();
  if (vcl)
    hrd(r);
  if (nal || vcl)
    r.skip(1);
  r.skip(1);
  if (r.bit()) {
    r.skip(1);
    for (unsigned i = 0; i < 4; i++)
      r.ue(16);
    s.reorder = r.ue(16);
    s.buffering = r.ue(16);
    expect(*s.reorder <= *s.buffering, "H264: reorder depth");
  }
}
} // namespace
Scaling::Scaling() {
  for (auto &m : small)
    m.fill(16);
  for (auto &m : large)
    m.fill(16);
}
Sps Sps::parse(ByteView nal) {
  expect(NalHeader::parse(nal).type == 7 && nal.size() <= 1024 * 1024,
         "H264: invalid SPS NAL");
  auto data = unescape(nal.subspan(1));
  Reader r(data);
  Sps s;
  s.profile = r.get(8);
  s.constraints = r.get(8);
  s.level = r.get(8);
  s.id = r.ue(31);
  if (high(s.profile)) {
    s.chroma = r.ue(3);
    if (s.chroma == 3)
      s.separatePlanes = r.bit();
    s.lumaDepth = r.ue(6) + 8;
    s.chromaDepth = r.ue(6) + 8;
    s.transformBypass = r.bit();
    if (r.bit())
      s.scaling = matrices(r, s.chroma == 3 ? 6 : 2);
  }
  s.frameBits = r.ue(12) + 4;
  s.pocType = r.ue(2);
  if (!s.pocType)
    s.pocBits = r.ue(12) + 4;
  if (s.pocType == 1) {
    s.fixedDelta = r.bit();
    s.nonReferenceOffset = r.se();
    s.bottomOffset = r.se();
    unsigned n = r.ue(255);
    for (unsigned i = 0; i < n; i++)
      s.referenceOffsets.push_back(r.se());
  }
  s.maxRefs = r.ue(16);
  s.gaps = r.bit();
  s.mbWidth = r.ue(65534) + 1;
  s.mbHeight = r.ue(65534) + 1;
  s.progressive = r.bit();
  if (!s.progressive) {
    s.mbaff = r.bit();
    s.mbHeight *= 2;
  }
  s.direct8 = r.bit();
  if (r.bit()) {
    auto chroma = s.separatePlanes ? 0 : s.chroma;
    unsigned dx = chroma == 1 || chroma == 2 ? 2 : 1,
             dy = (chroma == 1 ? 2u : 1u) * (s.progressive ? 1u : 2u);
    s.left = r.ue(65535) * dx;
    s.right = r.ue(65535) * dx;
    s.top = r.ue(65535) * dy;
    s.bottom = r.ue(65535) * dy;
    expect(s.left + s.right < s.mbWidth * 16 &&
               s.top + s.bottom < s.mbHeight * 16,
           "H264: SPS crop exceeds image");
  }
  s.vui = r.bit();
  if (s.vui)
    vuiParameters(r, s);
  expect(r.position() <= dataBits(data), "H264: truncated SPS");
  return s;
}
Pps Pps::parse(ByteView nal, const Sps *sps) {
  expect(NalHeader::parse(nal).type == 8 && nal.size() <= 1024 * 1024,
         "H264: invalid PPS NAL");
  auto data = unescape(nal.subspan(1));
  Reader r(data);
  Pps p;
  p.id = r.ue(255);
  p.spsId = r.ue(31);
  expect(!sps || sps->id == p.spsId, "H264: PPS/SPS mismatch");
  p.cabac = r.bit();
  p.bottomPoc = r.bit();
  expect(!r.ue(), "H264: slice groups unsupported");
  p.refs[0] = 1 + r.ue(31);
  p.refs[1] = 1 + r.ue(31);
  p.weighted = r.bit();
  p.bipred = r.get(2);
  expect(p.bipred < 3, "H264: weighted bipred mode");
  p.qp = 26 + r.se(-62, 25);
  p.qs = 26 + r.se(-26, 25);
  p.chromaOffset[0] = p.chromaOffset[1] = r.se(-12, 12);
  p.deblock = r.bit();
  p.constrained = r.bit();
  p.redundant = r.bit();
  const Scaling *base = sps && sps->scaling ? &*sps->scaling : nullptr;
  if (base)
    p.scaling = *base;
  auto end = dataBits(data);
  if (r.position() < end) {
    p.transform8 = r.bit();
    if (r.bit())
      p.scaling = matrices(
          r, p.transform8 ? (sps && sps->chroma == 3 ? 6 : 2) : 0, base);
    p.chromaOffset[1] = r.se(-12, 12);
  }
  expect(r.position() <= end, "H264: truncated PPS");
  return p;
}
std::optional<unsigned> levelFor(unsigned width, unsigned height,
                                 Rational fps) {
  if (!width || !height || fps.num() <= 0)
    return {};
  struct Level {
    unsigned id, mbps, fs;
  };
  static constexpr Level levels[] = {
      {10, 1485, 99},      {11, 3000, 396},     {12, 6000, 396},
      {13, 11880, 396},    {20, 11880, 396},    {21, 18900, 792},
      {22, 20250, 1620},   {30, 40500, 1620},   {31, 108000, 3600},
      {32, 216000, 5120},  {40, 245760, 8192},  {41, 245760, 8192},
      {42, 522240, 8704},  {50, 589824, 22080}, {51, 983040, 36864},
      {52, 2073600, 36864}};
  uint64_t w = (width - 1) / 16 + 1, h = (height - 1) / 16 + 1;
  for (auto [id, mbps, fs] : levels)
    if (w * h <= fs && w * w <= 8 * fs && h * h <= 8 * fs &&
        w * h * unsigned(fps.num()) <= uint64_t(mbps) * unsigned(fps.den()))
      return id;
  return {};
}
} // namespace ye::avc
