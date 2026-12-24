#pragma once
#include <ye/media.hpp>
namespace fixture {
using namespace ye;
inline auto collect(Bytes &d) {
  return [&](ByteView v) { d.insert(d.end(), v.begin(), v.end()); };
}
inline Audio pcm(unsigned rate = 48000, unsigned channels = 2) {
  Audio a{rate, uint16_t(channels),
          std::vector<float>(size_t(rate) * channels)};
  a.samples[0] = .5f;
  a.samples[a.samples.size() / 2] = -.25f;
  a.samples.back() = -.5f;
  return a;
}
inline Image image(unsigned index) {
  Image frame(Pixel::Yuv420p, 32, 18);
  std::fill(frame.writable().begin(), frame.writable().end(), uint8_t(128));
  auto y = frame.plane(0);
  for (unsigned i = 0; i < y.size(); i++)
    y[i] = uint8_t(32 + index * 15 + i % 32);
  return frame;
}
inline Bytes movie(unsigned rotation = 0, unsigned tracks = 1, unsigned gap = 0,
                   unsigned rate = 48000) {
  auto a = encodeM4a(pcm(rate));
  auto audio = inspectMp4(a).tracks.front();
  audio.id = 0;
  audio.leadIn = gap;
  audio.presentationDuration += gap;
  H264Encoder h({32, 18, {10}, 4, H264Quality::Qp, 12});
  auto video = Mp4Format::avc(32, 18, 1000, h.config());
  video.rotation = rotation;
  std::vector<Mp4Format> formats{video};
  formats.insert(formats.end(), tracks, audio);
  Bytes file;
  Mp4Writer writer(collect(file), formats);
  for (unsigned i = 0; i < 10; i++)
    writer.write(h.encode(image(i)));
  for (unsigned k = 1; k <= tracks; k++)
    for (auto &packet : audio.samples)
      writer.write(k, packet.bytes(a), packet.dts, packet.pts, packet.duration,
                   true);
  writer.finish();
  return file;
}
} // namespace fixture
