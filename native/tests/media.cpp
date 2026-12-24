#include "check.hpp"
#include "fixture.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <ye/flac.hpp>
#include <ye/mp3.hpp>
using namespace ye;
namespace {
void recovery() {
  Bytes result;
  H264Encoder h({32, 18, {10}, 8, H264Quality::Qp, 24});
  Mp4Writer w(fixture::collect(result),
              {Mp4Format::avc(32, 18, 1000, h.config())});
  for (unsigned i = 0; i < 8; i++) {
    auto packet = h.encode(fixture::image(i));
    if (i == 4)
      packet.keyframe = true;
    w.write(packet);
  }
  w.finish();
  VideoReader cursor(Media{std::move(result)});
  cursor.seek(Timestamp{5, {1, 10}});
  CHECK(cursor.next()->pts == Timestamp{0, {1, 10}});
}
void video() {
  auto file = Media(fixture::movie(90, 2, 2400));
  auto &head = file.header();
  CHECK(head.format == "mp4" && head.duration == Timestamp{105, {1, 100}});
  CHECK(head.streams.size() == 3);
  CHECK(head.validate(true, false).empty() &&
        head.validate(false, true).size() == 1);
  CHECK(head.select(TrackKind::Video).frameRate == Rational{10});
  CHECK(head.select(TrackKind::Video).displayWidth() == 18);
  rejects([&] { AudioReader ambiguous(file); });
  rejects([&] { VideoReader wrong(file, 2); });
  auto png = framePng(file, -1);
  CHECK(png.size() > 60 && png[0] == 137 && png[1] == 'P');
  VideoReader r(file);
  std::vector<Bytes> reference;
  while (auto f = r.next()) {
    CHECK(f->pts == Timestamp{int64_t(reference.size()), {1, 10}});
    CHECK(f->image.width() == 18 && f->image.height() == 32);
    auto rgba = convert(f->image, Pixel::Rgba8);
    reference.emplace_back(rgba.bytes().begin(), rgba.bytes().end());
  }
  CHECK(reference.size() == 10);
  int64_t times[] = {-1, 0, 1, 100000, 100000, 100001, 899999, 900000};
  unsigned indices[] = {0, 0, 1, 1, 1, 2, 9, 9};
  unsigned called = 0;
  framesRgba(file, times, [&](size_t i, const Image &out) {
    CHECK(i == called++ &&
          std::ranges::equal(out.bytes(), reference[indices[i]]));
  });
  CHECK(called == 8);
  CHECK(std::ranges::equal(frameRgba(file, 500001).bytes(), reference[6]));
  rejects([&] { frameRgba(file, 900001); });
  int64_t bad[] = {1, 0};
  rejects([&] { framesRgba(file, bad, [](size_t, const Image &) {}); });
  std::atomic_bool cancel = false;
  rejects<Cancelled>([&] {
    framesRgba(
        file, times, [&](size_t, const Image &) { cancel = true; }, 0,
        Job{&cancel});
  });
  AudioReader audio(file, 2);
  CHECK(audio.frames() == 50400 &&
        audio.stream().start == Timestamp{1, {1, 20}});
  auto decoded =
      decodeMp4Audio(file.bytes(), file.movie()->tracks.at(2), 200000);
  auto waveformData = waveform(file, 507, 2);
  CHECK(waveformData.peaks == peaksByCount(decoded.samples, 2, 507));
  std::vector<float> pcm;
  while (audio.position() < audio.frames()) {
    auto a = audio.read(777);
    pcm.insert(pcm.end(), a.samples.begin(), a.samples.end());
  }
  CHECK(pcm == decoded.samples);
  CHECK(std::all_of(pcm.begin(), pcm.begin() + 4800,
                    [](float v) { return v == 0; }));
  for (int64_t n : {2100, 2400, 0, 10020, 49010, 50400}) {
    audio.seek(n);
    auto part = audio.read(2010);
    CHECK(std::equal(part.samples.begin(), part.samples.end(),
                     pcm.data() + 2 * n));
  }
  rejects([&] { audio.seek(-1); });
  rejects([&] { audio.seek(50401); });
}
void sound() {
  Audio original = fixture::pcm(44100, 1);
  auto check = [&](Bytes data, Codec expected) {
    Media media(std::move(data));
    AudioReader r(media);
    CHECK(r.stream().codec == expected &&
          media.header().validate(false, true).empty());
    auto a = r.read(100000);
    CHECK(a.frames() >= 44100);
    r.seek(100);
    auto b = r.read(42);
    CHECK(std::equal(b.samples.begin(), b.samples.end(),
                     a.samples.begin() + 100));
    CHECK(waveform(media, 103).peaks == peaksByCount(a.samples, 1, 103));
    Bytes wav;
    auto stats = exportWave(media, fixture::collect(wav), Pcm::S24);
    CHECK(stats.frames == int64_t(a.frames()) &&
          wav == encodeWave(a, Pcm::S24));
  };
  check(encodeWave(original), Codec::Pcm);
  check(encodeMp3(original, 128), Codec::Mp3);
  check(encodeFlac(original), Codec::Flac);
  check(encodeAac(original), Codec::Aac);
  check(encodeM4a(original), Codec::Aac);
  original.samples.resize(8193);
  Media wave(encodeWave(original, Pcm::F32));
  for (auto f : {Pcm::S16, Pcm::S24, Pcm::S32, Pcm::U8, Pcm::F32}) {
    Bytes result;
    exportWave(wave, fixture::collect(result), f);
    CHECK(result == encodeWave(original, f));
  }
  rejects([&] { waveform(wave, 0); });
  rejects([&] { waveform(wave, 8193); });
  std::atomic_bool token = false;
  rejects<Cancelled>([&] {
    waveform(wave, 100, {},
             Job{&token, [&](int64_t, int64_t) { token = true; }});
  });
  rejects<Cancelled>(
      [&] { exportWave(wave, [](ByteView) {}, Pcm::F32, {}, Job{&token}); });
}
void external(const std::filesystem::path &dir) {
  size_t n = 0;
  for (auto &f : std::filesystem::directory_iterator(dir)) {
    if (f.path().extension() != ".mp4")
      continue;
    Media media(f.path());
    CHECK(media.header().validate(true, false).empty());
    VideoReader reader(media);
    std::vector<Timestamp> times;
    std::vector<Bytes> frames;
    while (auto frame = reader.next()) {
      if (!times.empty())
        CHECK(times.back() <= *frame->pts);
      times.push_back(*frame->pts);
      auto rgba = convert(frame->image, Pixel::Rgba8);
      frames.emplace_back(rgba.bytes().begin(), rgba.bytes().end());
    }
    CHECK(!frames.empty());
    for (auto k :
         {frames.size() - 1, frames.size() / 2, frames.size() / 4, size_t(0)})
      CHECK(std::ranges::equal(
          frameRgba(media, times[k].rescale(microseconds, Rounding::Down).ticks)
              .bytes(),
          frames[k]));
    ++n;
  }
  CHECK(n);
  std::cout << n << " videos, " << 4 * n << " seeks\n";
}
} // namespace
int main() {
  CHECK(codecs().size() == 5);
  rejects([] { Media media(Bytes{0, 1, 2, 3}); });
  recovery();
  video();
  sound();
  if (auto dir = std::getenv("YE_MEDIA_VERIFY_DIR"))
    external(dir);
}
