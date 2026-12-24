#pragma once
#include "aac.hpp"
#include "frame.hpp"
#include <functional>
#include <memory>
#include <string>
namespace ye {
enum class TrackKind { Audio, Video, Other };
struct Mp4Format {
  TrackKind kind = TrackKind::Other;
  std::string codec; // sample entry fourcc, e.g. avc1, avc3 or mp4a
  uint32_t id = 0, timescale = 0;
  uint16_t width = 0, height = 0, channels = 0;
  uint32_t rate = 0;
  unsigned rotation = 0;
  Color color{};
  Bytes config; // avcC, hvcC or AudioSpecificConfig without the enclosing box
  // All timings below are track ticks. Zero duration means use media extent.
  int64_t mediaStart = 0, leadIn = 0, presentationDuration = 0;
  Rational timeBase() const { return {1, timescale}; }
  static Mp4Format aac(AacConfig);
  static Mp4Format avc(uint16_t width, uint16_t height, uint32_t timescale,
                       Bytes avcc);
};
struct Mp4Sample {
  size_t offset{};
  uint32_t size{}, duration{};
  int64_t dts{}, pts{};
  bool keyframe{};
  ByteView bytes(ByteView file) const;
};
struct Mp4Track : Mp4Format {
  std::vector<Mp4Sample> samples;
  int64_t mediaDuration() const;
  int64_t duration() const;
  int64_t presentationTime(size_t sample) const;
  size_t keyframeBefore(Timestamp position) const;
  Packet packet(ByteView file, uint32_t stream, size_t sample) const;
};
struct Mp4Movie {
  uint32_t timescale = 0;
  int64_t duration = 0;
  bool fragmented = false, quickTime = false;
  std::vector<Mp4Track> tracks;
  const Mp4Track *first(TrackKind) const;
};
// The index contains offsets only. Pass the same immutable input to
// bytes/packet.
Mp4Movie inspectMp4(ByteView file, size_t maxSamples = 8 * 1024 * 1024);
enum class Mp4Layout { Progressive, Fragmented };
using ByteSink = std::function<void(ByteView)>;
class Mp4Writer {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  // The sink must consume each chunk before returning and throw on write
  // errors.
  Mp4Writer(ByteSink sink, std::vector<Mp4Format> formats,
            Mp4Layout mode = Mp4Layout::Progressive);
  ~Mp4Writer();
  Mp4Writer(const Mp4Writer &) = delete;
  Mp4Writer &operator=(const Mp4Writer &) = delete;
  void write(const Packet &packet);
  void write(size_t stream, ByteView data, int64_t dts, int64_t pts,
             uint32_t duration, bool keyframe);
  void flush();
  void finish();
};
void remuxMp4(ByteView file, ByteSink sink,
              Mp4Layout layout = Mp4Layout::Progressive);
Audio decodeMp4Audio(ByteView file, size_t maxSamples = 128 * 1024 * 1024);
Audio decodeMp4Audio(ByteView file, const Mp4Track &track, size_t maxSamples);
Bytes encodeM4a(const Audio &audio, unsigned kbps = 128,
                Mp4Layout layout = Mp4Layout::Progressive);
} // namespace ye
