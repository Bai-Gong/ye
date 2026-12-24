#include "check.hpp"
#include "fixture.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <ye/convert.hpp>
using namespace ye;
namespace fs = std::filesystem;
namespace {
Bytes run(Media input, ConvertOptions options, ConvertStats &stats) {
  Bytes out;
  int64_t previous = -1;
  Job job{nullptr, [&](int64_t n, int64_t total) {
            CHECK(n >= previous && n <= total);
            previous = n;
          }};
  stats = convertMedia(input, fixture::collect(out), options, job);
  CHECK(previous == stats.totalUs && previous == stats.processedUs);
  return out;
}
void audioOnly() {
  auto input = Media(encodeWave(fixture::pcm(44100, 1), Pcm::S24));
  ConvertOptions opt;
  CHECK(!checkConvert(input, opt).empty());
  opt.video = false;
  CHECK(!checkConvert(input, opt).empty());
  opt.audio = {AudioMode::Aac, 128, AacConfig{48000, 2}};
  CHECK(checkConvert(input, opt).empty());
  ConvertStats stats;
  auto data = run(input, opt, stats);
  auto pcm = decodeMp4Audio(data);
  CHECK(pcm.rate == 48000 && pcm.channels == 2 && pcm.frames() == 48000);
  CHECK(stats.streams == 1 && stats.videoFrames == 0 &&
        stats.audioFrames == 48);
  CHECK(stats.totalUs == 1000000);
  opt.audio.mode = AudioMode::Drop;
  rejects([&] { run(input, opt, stats); });
  opt.audio = {AudioMode::Aac, 128, AacConfig{12345, 1}};
  CHECK(!checkConvert(input, opt).empty());
}
void transcode() {
  auto media = Media(fixture::movie(90, 2, 4410, 44100));
  ConvertOptions opt;
  ConvertStats stats;
  auto copy = run(media, opt, stats);
  CHECK(stats.streams == 3 && stats.videoFrames == 10 &&
        stats.totalUs == 1100000);
  auto output = Media(copy);
  auto &s = output.header().select(TrackKind::Video);
  CHECK(s.rotation == 0 && s.width == 18 && s.height == 32);
  for (unsigned i : {1, 2}) {
    auto &src = media.movie()->tracks[i];
    auto &dst = output.movie()->tracks[i];
    CHECK(dst.leadIn == 4410 && dst.mediaStart == 1024 &&
          dst.samples.size() == src.samples.size());
    for (size_t j = 0; j < src.samples.size(); j++)
      CHECK(std::ranges::equal(src.samples[j].bytes(media.bytes()),
                               dst.samples[j].bytes(copy)));
  }
  opt.size = Size{64, 36};
  opt.frameRate = Rational{30000, 1001};
  opt.audio = {AudioMode::Aac, 128, AacConfig{48000, 1}};
  opt.audioStream = 2;
  opt.gop = 12;
  auto changed = run(media, opt, stats);
  CHECK(stats.streams == 2 && stats.videoFrames == 30 &&
        stats.totalUs == 1100000);
  auto result = Media(changed);
  auto &video = result.header().select(TrackKind::Video);
  CHECK(video.end() == Timestamp{1, {1}} && video.frameRate == *opt.frameRate);
  CHECK(video.width == 64 && video.height == 36);
  auto audio = decodeMp4Audio(changed);
  CHECK(audio.frames() == 52800 && audio.channels == 1 && audio.rate == 48000);
  CHECK(result.movie()->tracks.at(1).leadIn == 4800);
  CHECK(std::abs(audio.samples.at(4800)) > .04f);
  CHECK(std::all_of(audio.samples.begin(), audio.samples.begin() + 4800,
                    [](float x) { return x == 0; }));
  VideoReader r(result);
  unsigned n = 0;
  while (auto frame = r.next()) {
    CHECK(frame->keyframe == (n % 12 == 0));
    CHECK(frame->pts == Timestamp::fromFrame(n, *opt.frameRate));
    ++n;
  }
  CHECK(n == 30);
  opt.audio = {AudioMode::Drop};
  opt.audioStream.reset();
  opt.layout = Mp4Layout::Fragmented;
  auto muted = Media(run(media, opt, stats));
  CHECK(muted.movie()->fragmented && muted.header().streams.size() == 1);
  CHECK(muted.header().select(TrackKind::Video).end() == Timestamp{1, {1}});
  opt.frameRate = Rational{0};
  CHECK(!checkConvert(media, opt).empty());
  opt.frameRate = Rational{25};
  opt.size = Size{31, 30};
  CHECK(!checkConvert(media, opt).empty());
  opt.size.reset();
  opt.videoStream = 1;
  CHECK(!checkConvert(media, opt).empty());
}
void frames() {
  auto input = Media(fixture::movie());
  Timestamp last{};
  unsigned count = 0, samples = 0;
  FrameSink sink;
  sink.video = [&](unsigned index, Timestamp time, Timestamp duration,
                   const Image &img) {
    CHECK(index == 0 && time >= last && duration == Timestamp{1, {1, 10}});
    last = time;
    CHECK(img.format() == Pixel::Rgba8 && img.width() == 17 &&
          img.height() == 9);
    ++count;
  };
  sink.audio = [&](unsigned index, Timestamp time, const Audio &block) {
    CHECK(index == 1 && time >= last && block.channels == 2);
    last = time;
    samples += unsigned(block.frames());
  };
  auto stats = convertFrames(input, {Pixel::Rgba8, Size{17, 9}}, sink);
  CHECK(count == 10 && samples == 48000 && stats.streams == 2 &&
        stats.audioFrames == 47);
  rejects([&] { convertFrames(input, {}, {}); });
  rejects([&] {
    convertMedia(input,
                 [](ByteView) { throw std::runtime_error("sink failed"); });
  });
}
void file() {
  auto dir = fs::temp_directory_path() /
             ("ye-export-" +
              std::to_string(
                  std::chrono::steady_clock::now().time_since_epoch().count()));
  CHECK(fs::create_directory(dir));
  auto input = dir / "src.mp4", out = dir / "out.mp4";
  auto bytes = fixture::movie();
  {
    OutputTransaction file(input);
    file.write(bytes);
    file.commit();
  }
  std::atomic_bool token = false;
  rejects<Cancelled>([&] {
    convertFile(input, out, {}, Job{&token, [&](int64_t t, int64_t) {
                                      if (t > 200000)
                                        token = true;
                                    }});
  });
  CHECK(token && !fs::exists(out));
  rejects([&] { convertFile(input, input); });
  rejects([&] { convertFile(input, dir / "absent" / "out.mp4"); });
  CHECK(std::ranges::equal(Input(input).bytes(), bytes));
  convertFile(input, out);
  rejects([&] { convertFile(input, out); });
  CHECK(Media(out).header().streams.size() == 2);
  CHECK(fs::remove(out) && fs::remove(input) && fs::remove(dir));
}
} // namespace
int main() {
  frames();
  audioOnly();
  transcode();
  file();
  if (auto folder = std::getenv("YE_CONVERT_VERIFY_DIR")) {
    fs::path dir(folder);
    ConvertOptions opt;
    opt.size = Size{128, 72};
    opt.frameRate = Rational{30000, 1001};
    opt.audio = {AudioMode::Aac, 128, AacConfig{48000, 2}};
    for (auto &f : fs::directory_iterator(dir)) {
      if (f.path().extension() != ".mp4")
        continue;
      auto out = dir / "result" / f.path().filename();
      auto stats = convertFile(f.path(), out, opt);
      auto source = Media(f.path()), result = Media(out);
      auto &src = source.header().select(TrackKind::Video);
      auto &dst = result.header().select(TrackKind::Video);
      CHECK(std::abs(src.end().seconds() - dst.end().seconds()) < 0.000002);
      CHECK(stats.videoFrames == dst.frames);
      VideoReader r(result);
      size_t n = 0;
      while (r.next())
        n++;
      CHECK(n == dst.frames);
    }
  }
}
