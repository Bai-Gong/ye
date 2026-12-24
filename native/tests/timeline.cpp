#include "check.hpp"
#include "fixture.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <ye/timeline.hpp>
using namespace ye;
namespace {
Timestamp us(int64_t t) { return {t, microseconds}; }
Still solid(uint8_t r, uint8_t g, uint8_t b, unsigned width = 2,
            unsigned height = 2) {
  auto image = std::make_shared<Image>(Pixel::Rgba8, width, height);
  auto pixels = image->writable();
  for (size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i] = r;
    pixels[i + 1] = g;
    pixels[i + 2] = b;
    pixels[i + 3] = 255;
  }
  return image;
}
void animation() {
  Timeline edit{{4, 4, {30000, 1001}}, 1000000};
  edit.clips.push_back({solid(255, 0, 0),
                        {},
                        0,
                        500000,
                        0,
                        500000,
                        Transform{0, 0, 1, 0, 1, 1}});
  edit.clips.push_back(
      {solid(0, 255, 0, 4, 4), {}, 0, 600000, 0, 600000, Transform{}});
  auto &clip = edit.clips.front();
  clip.animation.fadeInUs = 200000;
  clip.animation.fadeOutUs = 100000;
  clip.animation.x = {{0, 0, Interpolation::Hold}, {33367, 1}, {200000, 0}};
  auto at = [&](Timestamp t) { return std::get<Transform>(evaluate(clip, t)); };
  CHECK(at({1, {1001, 30000}}).x == 0);
  CHECK(at(us(33367)).x == 1);
  CHECK(at(us(100000)).opacity == .5 && at(us(450000)).opacity == .5);
  CHECK(at(us(200000)).x == 0 && at(us(490000)).x == 0);
  CHECK(checkTimeline(edit).empty());
  TimelineRenderer r(edit);
  auto frame = r.frame(us(200000));
  CHECK(frame.bytes()[0] == 0 && frame.bytes()[1] == 255);
  CHECK(frame.bytes()[20] == 255 && frame.bytes()[21] == 0);
  CHECK(r.frame(us(450000)).bytes()[20] == 128);
  CHECK(r.frame(us(500000)).bytes()[21] == 255);
  CHECK(r.frame(us(600000)).bytes()[21] == 0);
  rejects([&] { r.frame(us(-1)); });
  rejects([&] { r.frame(us(edit.durationUs)); });
  rejects([&] { r.audio(-1, 1); });
  rejects([&] { r.audio(47999, 2); });
  rejects([&] { blend(frame, frame, Transform{}); });
  clip.animation.gain = {{1, 1}};
  clip.animation.x = {{100, 0}, {100, 2}};
  clip.animation.fadeOutUs = 400000;
  edit.video.width = 3;
  CHECK(checkTimeline(edit).size() >= 4);
  rejects([&] { TimelineRenderer bad(edit); });
  clip.animation.x = {{0, -1e308}, {2, 1e308}};
  CHECK(at(us(1)).x == 0);
}
void mix() {
  auto audio = fixture::pcm(48000, 1);
  std::fill(audio.samples.begin(), audio.samples.end(), .5f);
  Media m(encodeWave(audio, Pcm::F32));
  Timeline t{{8, 8}, 1000000};
  t.clips.push_back({m, {}, 0, 700000, 100000, 800000, AudioMix{2, 1}});
  t.clips.push_back({m, {}, 0, 500000, 200000, 700000, AudioMix{1, 0}});
  t.clips[1].animation.pan = {{0, 0}, {200000, -1}};
  t.clips[1].animation.gain = {{0, 1}, {200000, 2}};
  TimelineRenderer renderer(t);
  auto block = renderer.audio(0, timelineRate);
  auto sample = [&](unsigned ms, unsigned c) {
    return block.samples[ms * 96 + c];
  };
  CHECK(sample(0, 0) == 0 && sample(100, 0) == 0 && sample(100, 1) == 1);
  CHECK(sample(200, 0) == .5f && sample(200, 1) == 1);
  CHECK(sample(300, 0) == .75f && sample(500, 0) == 1);
  CHECK(sample(700, 0) == 0 && sample(700, 1) == 1 && sample(800, 1) == 0);
  for (unsigned first : {10240, 2048, 44100, 8001, 8192}) {
    auto slice = renderer.audio(first, 1111);
    CHECK(std::equal(slice.samples.begin(), slice.samples.end(),
                     block.samples.begin() + 2 * first));
  }
  t.audioKbps.reset();
  CHECK(TimelineRenderer(t).audio(5001, 1).samples[1] == 0);
}
void save(const std::filesystem::path &path, ByteView bytes) {
  std::ofstream stream(path, std::ios::binary);
  stream.write(reinterpret_cast<const char *>(bytes.data()),
               std::streamsize(bytes.size()));
  CHECK(stream.good());
}
Timeline arrangement(Media m, Media audio) {
  Timeline edit{{160, 96, {30000, 1001}, 12}, 1000000, {}, 128};
  edit.clips.push_back(
      {m, {}, 0, 900000, 0, 900000, Transform{-2, 3, .875, 0, 1, 0}});
  edit.clips.push_back({m,
                        {},
                        100000,
                        700000,
                        100000,
                        700000,
                        Transform{12, -4, .5, 16, .75, 2}});
  edit.clips.push_back({audio, {}, 0, 900000, 0, 900000, AudioMix{.75, .5}});
  edit.clips.push_back(
      {audio, {}, 1317, 601317, 100011, 700011, AudioMix{.375, -.5}});
  edit.clips[1].animation.fadeInUs = 200000;
  edit.clips[1].animation.x = {{0, 0}, {500000, 33, Interpolation::Hold}};
  edit.clips[2].animation.fadeOutUs = 60000;
  return edit;
}
void project(const char *folder) {
  namespace fs = std::filesystem;
  auto path = folder ? fs::path(folder) : fs::path{};
  auto pcm = fixture::pcm(44100, 2);
  for (unsigned i = 33; i < pcm.samples.size(); i += 917)
    pcm.samples[i] = float(int(i % 7) - 3) / 8;
  Media audio(encodeWave(pcm, Pcm::S16));
  Media film = folder ? Media(path / "in.mp4") : Media(fixture::movie());
  auto edit = arrangement(film, audio);
  TimelineRenderer renderer(edit);
  std::vector<Bytes> video;
  std::vector<float> samples;
  FrameSink sink;
  sink.video = [&](unsigned i, Timestamp t, Timestamp, const Image &image) {
    CHECK(i == 0 &&
          t == Timestamp::fromFrame(int64_t(video.size()), edit.video.rate));
    video.emplace_back(image.bytes().begin(), image.bytes().end());
  };
  sink.audio = [&](unsigned i, Timestamp t, const Audio &a) {
    CHECK(i == 1 &&
          t == Timestamp{int64_t(samples.size() / 2), {1, timelineRate}});
    samples.insert(samples.end(), a.samples.begin(), a.samples.end());
  };
  auto stats = renderer.renderFrames(sink);
  CHECK(stats.videoFrames == 30 && stats.audioFrames == 47 &&
        samples.size() == 96000);
  for (auto k : {28, 11, 0, 15, 12, 5, 22}) {
    auto out = renderer.frame(Timestamp::fromFrame(k, edit.video.rate));
    CHECK(std::ranges::equal(out.bytes(), video.at(k)));
  }
  for (unsigned i : {25996, 44000, 300, 6001, 8100, 25061, 16386}) {
    auto out = renderer.audio(i, 3339);
    CHECK(std::equal(out.samples.begin(), out.samples.end(),
                     samples.begin() + 2 * i));
  }
  CHECK(std::any_of(samples.begin(), samples.end(),
                    [](float v) { return v > .01f; }));
  Bytes file;
  stats = renderer.render(fixture::collect(file));
  Media rendered(file);
  CHECK(rendered.header().streams.size() == 2 && stats.videoFrames == 30);
  CHECK(rendered.header().duration == us(1000000));
  CHECK(decodeMp4Audio(file).frames() == 48000);
  VideoReader reader(rendered);
  unsigned count = 0;
  while (reader.next())
    ++count;
  CHECK(count == 30);
  std::atomic_bool token = false;
  rejects<Cancelled>([&] {
    renderer.render([](ByteView) {}, Job{&token, [&](int64_t n, int64_t) {
                                           if (n > 40000)
                                             token = true;
                                         }});
  });
  if (!folder)
    return;
  save(path / "audio.wav", audio.bytes());
  save(path / "timeline.mp4", file);
  Bytes joined;
  for (auto &frame : video)
    fixture::collect(joined)(frame);
  save(path / "timeline.rgba", joined);
  save(path / "timeline.f32",
       {reinterpret_cast<const uint8_t *>(samples.data()),
        samples.size() * sizeof(float)});
}
void series() {
  Media source(fixture::movie());
  Segment clips[] = {{source, 110000, 490000}, {source, 500000, 919000}};
  Bytes data;
  ComposeSettings settings{{32, 18, {10}}, 128};
  auto stats = compose(clips, settings, fixture::collect(data));
  CHECK(stats.videoFrames == 9 && stats.totalUs == 799000 &&
        stats.processedUs == 799000);
  auto audio = decodeMp4Audio(data);
  CHECK(audio.frames() == 38352 && audio.channels == 2);
  VideoReader v(Media{data});
  std::vector<unsigned> level;
  while (auto f = v.next())
    level.push_back(f->image.plane(0)[0]);
  CHECK(level.size() == 9 && level[4] > level[3]);
  auto first = level.front();
  CHECK(first >= 60 && first <= 65);
  rejects([&] { compose({}, settings, fixture::collect(data)); });
  clips[1].outUs = 1000001;
  rejects([&] { compose(clips, settings, fixture::collect(data)); });
  clips[1].outUs = 700000;
  clips[1].inUs = 610000;
  rejects([&] { compose(clips, settings, fixture::collect(data)); });
  clips[1] = {Media(fixture::movie(0, 1, 0, 44100)), 0, 500000};
  rejects([&] { compose(clips, settings, fixture::collect(data)); });
}
} // namespace
int main() {
  animation();
  mix();
  series();
  project(nullptr);
  if (auto dir = std::getenv("YE_TIMELINE_VERIFY_DIR"))
    project(dir);
}
