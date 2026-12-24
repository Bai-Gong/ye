#pragma once
#include "video.hpp"
#include <memory>
namespace ye {
struct VideoFrame {
  Image image;
  std::optional<Timestamp> pts, duration;
  int64_t poc;
  bool keyframe;
};
class H264Decoder {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  // avcC selects length-prefixed input. An empty configuration or an
  // Annex B parameter block selects Annex B. Supply complete NAL units.
  explicit H264Decoder(ByteView config = {},
                       size_t pictureBudget = 768u * 1024 * 1024);
  ~H264Decoder();
  H264Decoder(const H264Decoder &) = delete;
  H264Decoder &operator=(const H264Decoder &) = delete;
  void push(ByteView data, std::optional<Timestamp> pts = {},
            std::optional<Timestamp> duration = {});
  void push(const Packet &packet) {
    push(packet.data, packet.pts, packet.duration);
  }
  // Returns no value while waiting for another reference or after draining.
  std::optional<VideoFrame> pull();
  void finish();
  // Seek or recover at an IDR. Retains the latest SPS/PPS.
  void reset();
};
enum class H264Quality { Qp, Crf };
struct H264Settings {
  unsigned width, height;
  Rational rate{25, 1};
  unsigned gop = 50;
  H264Quality mode = H264Quality::Crf;
  int quality = 23;
  // Target with Qp, soft ceiling with Crf. Omit for unconstrained quality.
  std::optional<uint32_t> bitrate{};
  Color color{};
};
class H264Encoder {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  explicit H264Encoder(H264Settings settings);
  ~H264Encoder();
  H264Encoder(const H264Encoder &) = delete;
  H264Encoder &operator=(const H264Encoder &) = delete;
  const Bytes &config() const;
  // One progressive 8-bit 4:2:0 frame per call, one AVCC access unit out.
  Packet encode(YuvView input, bool forceKeyframe = false);
  Packet encode(const Image &input, bool forceKeyframe = false) {
    return encode(input.yuv(), forceKeyframe);
  }
  // The last deblocked picture, cropped to the requested display size.
  Image reconstruction() const;
};
} // namespace ye
