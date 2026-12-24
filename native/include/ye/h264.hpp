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
} // namespace ye
