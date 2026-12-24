#pragma once
#include "bitstream.hpp"
#include <ye/convert.hpp>
namespace ye::detail {
struct VideoFeed {
  H264Settings settings;
  Timestamp start, duration;
  int64_t frames;
  std::function<Image(int64_t index, Timestamp time, const Job &)> frame;
};
struct AudioFeed {
  AacConfig config;
  int64_t frames;
  unsigned kbps;
  std::function<Audio(int64_t start, size_t count, const Job &)> block;
  const Mp4Track *copy = nullptr;
  ByteView file{};
  int64_t leadIn = 0;
};
struct RenderPlan {
  std::optional<VideoFeed> video;
  std::vector<AudioFeed> audio;
  int64_t totalUs = 0;
};
ConvertStats render(RenderPlan &plan, ByteSink output, Mp4Layout layout,
                    const FrameSink &frames, const Job &job);
// Maintains at most two displayed frames. Requests must be chronological.
class VideoSampler {
  VideoReader reader;
  Timestamp begin, end;
  std::optional<VideoFrame> held, pending;
  bool drained = false;

public:
  VideoSampler(Media input, StreamIndex index, Timestamp begin, Timestamp end,
               std::optional<Timestamp> seek = {});
  const Image *at(Timestamp time, Timestamp offset, bool holdFirst,
                  const Job &job);
};
} // namespace ye::detail
