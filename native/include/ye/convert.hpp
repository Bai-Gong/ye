#pragma once
#include "media.hpp"
namespace ye {
struct Size {
  unsigned width, height;
};
struct VideoChain {
  std::optional<Pixel> format{};
  std::optional<Size> size{};
  Image apply(Image frame) const;
};
enum class AudioMode { Copy, Aac, Drop };
struct AudioSettings {
  AudioMode mode = AudioMode::Copy;
  unsigned kbps = 128;
  std::optional<AacConfig> output{};
};
struct ConvertOptions {
  bool video = true;
  std::optional<Size> size{};
  std::optional<Rational> frameRate{};
  unsigned gop = 250;
  H264Quality mode = H264Quality::Crf;
  int quality = 23;
  std::optional<uint32_t> bitrate{};
  AudioSettings audio{};
  // Without a selection, require exactly one video for video exports and
  // keep all audio streams. Indices identify the original container tracks.
  StreamIndex videoStream{}, audioStream{};
  Mp4Layout layout = Mp4Layout::Progressive;
};
struct ConvertStats {
  size_t streams = 0;
  uint64_t videoFrames = 0, audioFrames = 0; // audio packets or PCM blocks
  int64_t processedUs = 0, totalUs = 0;
};
struct FrameSink {
  std::function<void(unsigned stream, Timestamp pts, Timestamp duration,
                     const Image &)>
      video{};
  std::function<void(unsigned stream, Timestamp pts, const Audio &)> audio{};
};
std::vector<std::string> checkConvert(const Media &input,
                                      const ConvertOptions &options);
ConvertStats convertFrames(Media input, const VideoChain &chain,
                           const FrameSink &sink, const Job &job = {});
ConvertStats convertMedia(Media input, ByteSink sink,
                          const ConvertOptions &options = {},
                          const Job &job = {});
ConvertStats convertFile(const std::filesystem::path &input,
                         const std::filesystem::path &output,
                         const ConvertOptions &options = {},
                         const Job &job = {});
} // namespace ye
