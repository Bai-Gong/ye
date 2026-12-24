#pragma once
#include "bytes.hpp"
#include "frame.hpp"
namespace ye::avc {
struct NalHeader {
  unsigned reference, type;
  static NalHeader parse(ByteView nal);
  bool vcl() const {
    return (type >= 1 && type <= 5) || type == 19 || type == 20 || type == 21;
  }
};
using Nals = std::vector<ByteView>;
// Views include the header, never the length field or start code. Their
// lifetime is that of the input packet.
Nals splitAnnexB(ByteView);
Nals splitAvcc(ByteView, unsigned lengthSize = 4);
Bytes annexB(const Nals &);
Bytes avcc(const Nals &, unsigned lengthSize = 4);
Bytes unescape(ByteView payload);
Bytes escape(ByteView rbsp);
struct Config {
  uint8_t profile = 0, compatibility = 0, level = 0;
  unsigned lengthSize = 4;
  std::vector<Bytes> sequences, pictures;
  Bytes extension;
  static Config parse(ByteView);
  Bytes serialize() const;
};
struct Scaling {
  std::array<std::array<uint8_t, 16>, 6> small;
  std::array<std::array<uint8_t, 64>, 6> large;
  Scaling();
};
struct Sps {
  unsigned profile = 66, constraints = 0, level = 0, id = 0;
  unsigned chroma = 1, lumaDepth = 8, chromaDepth = 8;
  bool separatePlanes = false, transformBypass = false;
  unsigned frameBits = 4, pocType = 2, pocBits = 4;
  bool fixedDelta = false;
  int nonReferenceOffset = 0, bottomOffset = 0;
  std::vector<int> referenceOffsets;
  unsigned maxRefs = 0;
  bool gaps = false;
  unsigned mbWidth = 0, mbHeight = 0;
  bool progressive = true, mbaff = false, direct8 = true;
  // Cropping in luma pixels, after applying chroma/field units.
  unsigned left = 0, right = 0, top = 0, bottom = 0;
  bool vui = false;
  Color color{};
  std::optional<unsigned> reorder, buffering;
  uint32_t timeScale = 0, tickUnits = 0;
  bool fixedFps = false;
  std::optional<Scaling> scaling;
  static Sps parse(ByteView nal);
  unsigned width() const { return 16 * mbWidth - left - right; }
  unsigned height() const { return 16 * mbHeight - top - bottom; }
  bool constraint(unsigned n) const {
    return n < 6 && (constraints & (128u >> n));
  }
};
struct Pps {
  unsigned id = 0, spsId = 0;
  bool cabac = false, bottomPoc = false;
  unsigned refs[2] = {1, 1};
  bool weighted = false;
  unsigned bipred = 0;
  int qp = 26, qs = 26, chromaOffset[2] = {};
  bool deblock = false, constrained = false, redundant = false,
       transform8 = false;
  Scaling scaling{};
  static Pps parse(ByteView nal, const Sps *sps = nullptr);
};
std::optional<unsigned> levelFor(unsigned width, unsigned height, Rational fps);
} // namespace ye::avc
