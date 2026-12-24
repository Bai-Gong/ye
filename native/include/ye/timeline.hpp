#pragma once
#include "convert.hpp"
#include <variant>
namespace ye {
struct Transform {
  double x = 0, y = 0, scale = 1, rotation = 0, opacity = 1;
  int z = 0;
};
struct AudioMix {
  double gain = 1, pan = 0;
};
enum class Interpolation { Linear, Hold };
struct Keyframe {
  int64_t timeUs;
  double value;
  Interpolation interpolation = Interpolation::Linear;
};
using Curve = std::vector<Keyframe>;
struct ClipAnimation {
  Curve x, y, scale, rotation, opacity, gain, pan;
  int64_t fadeInUs = 0, fadeOutUs = 0;
};
using Still = std::shared_ptr<const Image>;
using Layer = std::variant<Transform, AudioMix>;
struct TimelineClip {
  std::variant<Media, Still> input;
  StreamIndex stream;
  int64_t sourceInUs, sourceOutUs, startUs, endUs;
  Layer layer;
  ClipAnimation animation{};
};
struct Timeline {
  H264Settings video;
  int64_t durationUs;
  std::vector<TimelineClip> clips{};
  std::optional<unsigned> audioKbps = 192;
};
inline constexpr unsigned timelineRate = 48000;
std::vector<std::string> checkTimeline(const Timeline &timeline);
Layer evaluate(const TimelineClip &clip, Timestamp globalTime);
// Overlay straight RGBA onto an opaque RGBA canvas. Positive rotation is
// clockwise, x/y are offsets in canvas pixels from the centered position.
void blend(Image &canvas, const Image &source, const Transform &transform);
// A renderer owns its copy of the edit decisions and the active cursors.
// Use separate renderers for concurrent preview and export.
class TimelineRenderer {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  explicit TimelineRenderer(Timeline timeline);
  ~TimelineRenderer();
  const Timeline &timeline() const;
  Image frame(Timestamp time, const Job &job = {});
  Audio audio(int64_t first, size_t frames, const Job &job = {});
  ConvertStats renderFrames(const FrameSink &sink, const Job &job = {});
  ConvertStats render(ByteSink sink, const Job &job = {},
                      Mp4Layout layout = Mp4Layout::Progressive);
};
struct Segment {
  Media input;
  int64_t inUs, outUs;
  StreamIndex videoStream{}, audioStream{};
};
struct ComposeSettings {
  H264Settings video;
  std::optional<unsigned> audioKbps{};
  Mp4Layout layout = Mp4Layout::Progressive;
};
ConvertStats compose(std::span<const Segment> segments,
                     const ComposeSettings &settings, ByteSink sink,
                     const Job &job = {});
} // namespace ye
