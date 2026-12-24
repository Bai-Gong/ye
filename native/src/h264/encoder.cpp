#include "encode.hpp"
namespace ye::avc {
namespace {
Config parameters(const H264Settings &s) {
  expect(s.width && s.height && !(s.width % 2 || s.height % 2),
         "H264: 4:2:0 requires nonzero even dimensions");
  expect(s.gop && s.quality >= 1 && s.quality <= 51 &&
             (s.mode == H264Quality::Qp || s.mode == H264Quality::Crf),
         "H264: GOP or quality out of range");
  expect(!s.bitrate || *s.bitrate, "H264: zero bit rate");
  auto level = levelFor(s.width, s.height, s.rate);
  expect(level.has_value(),
         "H264: invalid frame rate or dimensions above level 5.2");
  auto color = s.color;
  expect(color.chromaLocation <= 6 && color.range <= 2,
         "H264: invalid color description");
  Writer w;
  w.put(66, 8);
  w.put(0x80, 8);
  w.put(*level, 8);
  w.ue(0);
  w.ue(0);
  w.ue(2);
  w.ue(1);
  w.bit(false);
  unsigned x = (s.width + 15) / 16, y = (s.height + 15) / 16;
  w.ue(x - 1);
  w.ue(y - 1);
  w.bit(true);
  w.bit(true);
  bool crop = x * 16 != s.width || y * 16 != s.height;
  w.bit(crop);
  if (crop) {
    w.ue(0);
    w.ue((x * 16 - s.width) / 2);
    w.ue(0);
    w.ue((y * 16 - s.height) / 2);
  }
  // VUI carries color, exact frame rate, and no frame reordering.
  w.bit(true);
  w.bit(false);
  w.bit(false);
  bool signal = color.range || color.primaries != 2 || color.matrix != 2 ||
                color.transfer != 2;
  w.bit(signal);
  if (signal) {
    w.put(5, 3);
    w.bit(color.range == 2);
    w.bit(true);
    w.put(color.primaries, 8);
    w.put(color.transfer, 8);
    w.put(color.matrix, 8);
  }
  w.bit(color.chromaLocation != 0);
  if (color.chromaLocation) {
    w.ue(color.chromaLocation - 1u);
    w.ue(color.chromaLocation - 1u);
  }
  w.bit(true);
  w.put(unsigned(s.rate.den()), 32);
  w.put(unsigned(s.rate.num()) * 2, 32);
  w.bit(true);
  w.put(0, 3);
  w.bit(true);
  w.bit(true);
  w.ue(0);
  w.ue(0);
  w.ue(10);
  w.ue(10);
  w.ue(0);
  w.ue(1);
  Writer p;
  p.ue(0);
  p.ue(0);
  p.put(0, 2);
  p.ue(0);
  p.ue(0);
  p.ue(0);
  p.put(0, 3);
  p.se(0);
  p.se(0);
  p.se(0);
  p.put(0, 3);
  return {66, 0x80, uint8_t(*level), 4, {w.nal(0x67)}, {p.nal(0x68)}, {}};
}
int activity(const YuvView &input) {
  auto plane = input.y.bytes.data();
  uint64_t sum = 0;
  for (unsigned y = 0; y < input.height; y++) {
    auto row = plane + y * input.y.stride;
    for (unsigned x = 1; x < input.width; x++)
      sum += unsigned(std::abs(row[x] - row[x - 1]));
    if (y) {
      auto previous = row - input.y.stride;
      for (unsigned x = 0; x < input.width; x++)
        sum += unsigned(std::abs(row[x] - previous[x]));
    }
  }
  auto n = 2ull * input.width * input.height - input.width - input.height;
  return std::min(4, int(sum / n / 8));
}
struct RateControl {
  int64_t perFrame = 0, target = 0, deviation = 0;
  int next = 0;
  explicit RateControl(const H264Settings &s) {
    if (s.bitrate) {
      target = *s.bitrate;
      perFrame = target * s.rate.den() / s.rate.num();
    }
  }
  int select(const H264Settings &s, const YuvView &frame) const {
    if (s.mode == H264Quality::Qp)
      return next ? next : s.quality;
    return std::min(51, std::max(next, s.quality + activity(frame)));
  }
  void report(int qp, size_t bytes) {
    if (!target)
      return;
    // Two seconds of virtual buffer, half full at the start of a sequence.
    deviation =
        std::clamp(deviation + int64_t(bytes) * 8 - perFrame, -target, target);
    int step =
        std::clamp(int(deviation / std::max<int64_t>(1, target / 4)), -4, 4);
    next = std::clamp(qp + step, 1, 51);
  }
};
Bytes encodePicture(Picture &pic, const Picture *reference,
                    const YuvView &input, const Pps &pps, int qp,
                    unsigned frameNumber, unsigned idrId) {
  bool idr = !reference;
  Writer w;
  w.ue(0);
  w.ue(idr ? 7 : 5);
  w.ue(0);
  w.put(frameNumber % 16, 4);
  if (idr) {
    w.ue(idrId);
    w.put(0, 2);
  } else
    w.put(0, 3); // No list override, modifications or marking operations.
  w.se(qp - 26);
  pic.slices.emplace_back();
  if (reference)
    pic.slices[0].referenceId[0][0] = reference->id;
  BlockEncoder encoder(pic, reference, pps, qp);
  unsigned skip = 0;
  for (unsigned i = 0; i < pic.blocks.size(); i++) {
    auto &m = pic.blocks[i];
    m.slice = 1;
    m.qp = qp;
    SourceBlock source(input, i % pic.width, i / pic.width);
    Neighbors neighbors(pic, i, 1);
    Levels levels;
    encoder.process(i, source, neighbors, levels);
    ++pic.decoded;
    if (m.skip) {
      ++skip;
      continue;
    }
    if (!idr)
      w.ue(std::exchange(skip, 0));
    writeBlock(w, m, neighbors, levels, idr);
  }
  if (skip)
    w.ue(skip);
  deblock(pic);
  return w.nal(idr ? 0x65 : 0x41);
}
} // namespace
} // namespace ye::avc
namespace ye {
struct H264Encoder::Impl {
  H264Settings settings;
  avc::Config avcC;
  Bytes config;
  avc::Sps sps;
  avc::Pps pps;
  avc::RateControl control;
  std::unique_ptr<avc::Picture> previous;
  int64_t index = 0;
  unsigned inGop = 0, id = 0;
  explicit Impl(H264Settings s)
      : settings(s), avcC(avc::parameters(s)), config(avcC.serialize()),
        sps(avc::Sps::parse(avcC.sequences.front())),
        pps(avc::Pps::parse(avcC.pictures.front(), &sps)), control(s) {}
};
H264Encoder::H264Encoder(H264Settings settings)
    : impl(std::make_unique<Impl>(settings)) {}
H264Encoder::~H264Encoder() = default;
const Bytes &H264Encoder::config() const { return impl->config; }
Packet H264Encoder::encode(YuvView input, bool forceKeyframe) {
  auto &state = *impl;
  auto &s = state.settings;
  detail::expect(input.width == s.width && input.height == s.height &&
                     state.index < INT64_MAX,
                 "H264: mismatched input size or too many frames");
  input.check();
  int qp = state.control.select(s, input);
  bool idr = forceKeyframe || !state.previous || state.inGop >= s.gop;
  auto pic =
      std::make_unique<avc::Picture>(state.sps.mbWidth, state.sps.mbHeight);
  pic->id = uint64_t(state.index) + 1;
  pic->image.color = s.color;
  auto nal =
      avc::encodePicture(*pic, idr ? nullptr : state.previous.get(), input,
                         state.pps, qp, idr ? 0 : state.inGop, state.id);
  Packet packet;
  packet.keyframe = idr;
  packet.pts = packet.dts = Timestamp::fromFrame(state.index, s.rate);
  packet.duration = Timestamp::fromFrame(1, s.rate);
  if (idr) {
    packet.data = avc::avcc(
        {state.avcC.sequences.front(), state.avcC.pictures.front(), nal});
    state.id = (state.id + 1) % 65536;
    state.inGop = 0;
  } else
    packet.data = avc::avcc({nal});
  state.control.report(qp, packet.data.size());
  state.previous = std::move(pic);
  ++state.inGop;
  ++state.index;
  return packet;
}
Image H264Encoder::reconstruction() const {
  detail::expect(bool(impl->previous), "H264: no encoded pictures");
  return impl->previous->display(impl->sps);
}
} // namespace ye
