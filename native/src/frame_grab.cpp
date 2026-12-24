#include "bitstream.hpp"
#include <ye/avc.hpp>
#include <ye/media.hpp>
#include <ye/png.hpp>
namespace ye {
using detail::expect;
struct VideoReader::Impl {
  Media input;
  const Stream &info;
  const Mp4Track &track;
  H264Decoder decoder;
  size_t sample = 0;
  bool drained = false;
  const Mp4Track &selectTrack() {
    expect(input.movie() && info.codec == Codec::H264, "unsupported video");
    if (!info.decoderIssue.empty())
      throw std::invalid_argument(info.decoderIssue);
    return input.movie()->tracks.at(info.index);
  }
  Impl(Media source, StreamIndex index)
      : input(std::move(source)),
        info(input.header().select(TrackKind::Video, index)),
        track(selectTrack()), decoder(track.config) {}
};
VideoReader::VideoReader(Media input, StreamIndex index)
    : impl(std::make_unique<Impl>(std::move(input), index)) {}
VideoReader::~VideoReader() = default;
const Stream &VideoReader::stream() const { return impl->info; }
void VideoReader::seek(Timestamp target) {
  auto start = impl->track.keyframeBefore(target);
  // MP4 can mark a recovery point in an open GOP as a sync sample.
  // The first pictures there may still depend on an earlier reference.
  // Only discard the decoded picture buffer at an actual IDR.
  auto length = avc::Config::parse(impl->track.config).lengthSize;
  for (;;) {
    const auto &sample = impl->track.samples[start];
    if (sample.keyframe) {
      const auto nals =
          avc::splitAvcc(sample.bytes(impl->input.bytes()), length);
      if (std::any_of(nals.begin(), nals.end(), [](ByteView nal) {
            return avc::NalHeader::parse(nal).type == 5;
          }))
        break;
    }
    expect(start > 0, "H264: no independent IDR before seek point");
    --start;
  }
  impl->sample = start;
  impl->drained = false;
  impl->decoder.reset();
}
std::optional<VideoFrame> VideoReader::next(const Job &job) {
  auto &d = *impl;
  auto &t = d.track;
  for (;;) {
    job.check();
    if (auto frame = d.decoder.pull()) {
      expect(frame->pts.has_value(), "missing video time");
      if (*frame->pts < d.info.start || *frame->pts >= d.info.end())
        continue;
      auto &c = frame->image.color;
      if (t.color.range)
        c.range = t.color.range;
      if (t.color.primaries != 2)
        c.primaries = t.color.primaries;
      if (t.color.matrix != 2)
        c.matrix = t.color.matrix;
      if (t.color.transfer != 2)
        c.transfer = t.color.transfer;
      if (t.color.chromaLocation)
        c.chromaLocation = t.color.chromaLocation;
      if (t.rotation)
        frame->image = rotate(frame->image, t.rotation);
      return frame;
    }
    if (d.drained)
      return {};
    if (d.sample >= t.samples.size()) {
      d.decoder.finish();
      d.drained = true;
      continue;
    }
    auto &s = t.samples[d.sample];
    d.decoder.push(s.bytes(d.input.bytes()),
                   Timestamp{t.presentationTime(d.sample), t.timeBase()},
                   Timestamp{s.duration, t.timeBase()});
    d.sample++;
  }
}
void framesRgba(Media input, std::span<const int64_t> times, ImageSink sink,
                StreamIndex stream, const Job &job) {
  job.check();
  if (times.empty())
    return;
  auto at = [&](size_t n) {
    return Timestamp{std::max<int64_t>(0, times[n]), microseconds};
  };
  expect(bool(sink), "missing frame sink");
  for (size_t i = 1; i < times.size(); i++)
    expect(at(i) >= at(i - 1), "frame times must be nondecreasing");
  VideoReader cursor(std::move(input), stream);
  cursor.seek(at(0));
  size_t next = 0;
  while (auto frame = cursor.next(job)) {
    if (*frame->pts < at(next))
      continue;
    auto rgba = convert(frame->image, Pixel::Rgba8);
    do {
      job.check();
      sink(next, rgba);
      job.check();
      if (++next == times.size())
        return;
    } while (*frame->pts >= at(next));
  }
  throw std::out_of_range("no video frame at or after requested time");
}
Image frameRgba(Media input, int64_t us, StreamIndex stream, const Job &job) {
  std::optional<Image> result;
  framesRgba(
      std::move(input), std::span(&us, 1),
      [&](size_t, const Image &image) { result = image; }, stream, job);
  return std::move(*result);
}
Bytes framePng(Media input, int64_t us, StreamIndex stream, const Job &job) {
  auto image = frameRgba(std::move(input), us, stream, job);
  auto png = encodePng(image.width(), image.height(), image.bytes());
  job.check();
  return png;
}
} // namespace ye
