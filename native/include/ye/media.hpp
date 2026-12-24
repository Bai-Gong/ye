#pragma once
#include "file.hpp"
#include "filter.hpp"
#include "h264.hpp"
#include "mp4.hpp"
#include <atomic>
#include <stdexcept>
#include <string_view>
namespace ye {
inline constexpr std::string_view version = "0.1.0";
inline const Rational microseconds{1, 1000000};
using StreamIndex = std::optional<unsigned>;
struct Cancelled : std::runtime_error {
  Cancelled() : std::runtime_error("cancelled") {}
};
struct Job {
  const std::atomic_bool *cancel = nullptr;
  std::function<void(int64_t processedUs, int64_t totalUs)> progress{};
  void check() const;
  void report(int64_t current, int64_t total) const;
};
enum class Codec { Unknown, H264, Aac, Pcm, Flac, Mp3 };
struct CodecInfo {
  Codec id;
  std::string_view name;
  TrackKind kind;
  bool decode, encode;
};
std::span<const CodecInfo> codecs();
const CodecInfo &codecInfo(Codec);
struct Stream {
  unsigned index{};
  TrackKind kind = TrackKind::Other;
  Codec codec = Codec::Unknown;
  std::string name;
  Timestamp start{}, duration{}; // Presentation length excludes leading gap.
  uint64_t frames = 0, bytes = 0;
  Rational frameRate{};
  unsigned width = 0, height = 0,
           rotation = 0; // Coded orientation, before rotation.
  uint32_t rate = 0;
  uint16_t channels = 0;
  Color color{};
  std::string decoderIssue; // Empty when the configuration is supported.
  Timestamp end() const { return start + duration; }
  unsigned displayWidth() const { return rotation % 180 ? height : width; }
  unsigned displayHeight() const { return rotation % 180 ? width : height; }
};
struct MediaHeader {
  std::string format;
  Timestamp duration{};
  std::vector<Stream> streams;
  const Stream &select(TrackKind, StreamIndex index = {}) const;
  std::vector<std::string> validate(bool video, bool audio) const;
};
// Copyable immutable input plus stream index. The decode cursors below keep
// the input alive and can seek independently on different worker threads.
class Media {
  struct Impl;
  std::shared_ptr<const Impl> impl;

public:
  explicit Media(Input input);
  explicit Media(Bytes bytes) : Media(Input(std::move(bytes))) {}
  explicit Media(const std::filesystem::path &file) : Media(Input(file)) {}
  ByteView bytes() const;
  const MediaHeader &header() const;
  const Mp4Movie *movie() const;
  const WaveInfo *wave() const;
};
class VideoReader {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  explicit VideoReader(Media input, StreamIndex index = {});
  ~VideoReader();
  const Stream &stream() const;
  // Seek to a sync sample. next() can deliver preroll before the target.
  void seek(Timestamp target);
  std::optional<VideoFrame> next(const Job &job = {});
};
using ImageSink = std::function<void(size_t index, const Image &frame)>;
void framesRgba(Media input, std::span<const int64_t> timesUs, ImageSink sink,
                StreamIndex stream = {}, const Job &job = {});
Image frameRgba(Media input, int64_t timeUs, StreamIndex stream = {},
                const Job &job = {});
Bytes framePng(Media input, int64_t timeUs, StreamIndex stream = {},
               const Job &job = {});
class AudioReader {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  explicit AudioReader(Media input, StreamIndex index = {});
  ~AudioReader();
  const Stream &stream() const;
  int64_t frames() const;
  int64_t position() const;
  void seek(int64_t frame);
  // Presentation-aligned interleaved PCM including silence for gaps. A
  // short read signals EOF. Values are in sample frames, not scalar samples.
  Audio read(size_t frames, const Job &job = {});
};
struct Waveform {
  uint32_t rate;
  uint16_t channels;
  size_t bucketFrames;
  Peaks peaks;
};
Waveform waveform(Media input, size_t buckets, StreamIndex stream = {},
                  const Job &job = {});
struct WaveExport {
  uint32_t rate;
  uint16_t channels;
  int64_t frames;
};
WaveExport exportWave(Media input, ByteSink sink, Pcm format = Pcm::S16,
                      StreamIndex stream = {}, const Job &job = {});
} // namespace ye
