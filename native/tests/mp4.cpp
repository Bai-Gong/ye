#include "check.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <string_view>
#include <ye/mp4.hpp>
using namespace ye;
namespace {
auto sink(Bytes &d) {
  return [&](ByteView v) { d.insert(d.end(), v.begin(), v.end()); };
}
size_t findTag(ByteView bytes, std::string_view tag) {
  auto p = std::search(bytes.begin(), bytes.end(), tag.begin(), tag.end());
  CHECK(p != bytes.end());
  return size_t(p - bytes.begin());
}
void save(const char *file, ByteView bytes) {
  std::ofstream f(file, std::ios::binary);
  f.write(reinterpret_cast<const char *>(bytes.data()),
          std::streamsize(bytes.size()));
  CHECK(f.good());
}
} // namespace
int main(int argc, char **argv) {
  for (auto mode : {Mp4Layout::Progressive, Mp4Layout::Fragmented}) {
    for (auto rate : {96000u, 44100u, 7350u}) {
      for (size_t n : {1, 1023, 1024, 1025, 4041}) {
        Audio a{rate, 2, std::vector<float>(n * 2)};
        a.samples[0] = .4f;
        a.samples.back() = -.6f;
        auto file = encodeM4a(a, 192, mode);
        auto m = inspectMp4(file);
        CHECK(m.tracks.size() == 1);
        auto &t = m.tracks[0];
        CHECK(m.fragmented == (mode == Mp4Layout::Fragmented) &&
              t.rate == rate && t.channels == 2);
        CHECK(t.duration() == int64_t(n) && t.mediaStart == 1024);
        CHECK(t.samples.size() == (n + 1023) / 1024 + 1);
        CHECK(t.mediaDuration() == int64_t(1024 + n));
        CHECK(t.presentationTime(0) == -1024 && t.presentationTime(1) == 0);
        auto out = decodeMp4Audio(file, t, 2 * n);
        CHECK(out.frames() == n && out.rate == a.rate);
        CHECK(out.samples.front() > .04f && out.samples.back() < -.06f);
        if (n == 4041 && rate == 44100 && argc >= 3)
          save(argv[mode == Mp4Layout::Fragmented ? 2 : 1], file);
        rejects([&] { inspectMp4(file, 1); });
        rejects([&] { decodeMp4Audio(file, n); });
        file.pop_back();
        rejects([&] { inspectMp4(file); });
      }
    }
    auto video =
        Mp4Format::avc(1280, 720, 30000, {1, 100, 0, 31, 255, 225, 0, 1});
    video.rotation = 90;
    video.color = {1, 1, 1, 2};
    auto audio = Mp4Format::aac({48000, 2});
    Bytes file;
    Mp4Writer w(sink(file), {video, audio}, mode);
    for (unsigned i = 0; i < 91; i++) {
      auto dts = int64_t(i) * 1001;
      auto pts = dts + ((i % 3 == 0) ? 0 : (i % 3 == 1 ? 1001 : -1001));
      w.write(0, Bytes{uint8_t(i), 20}, dts, pts, 1001, i % 30 == 0);
      w.write({1,
               Timestamp{int64_t(i) * 1024, {1, 48000}},
               Timestamp{int64_t(i) * 1024, {1, 48000}},
               Timestamp{8, {1, 375}},
               true,
               {0, 1, 2}});
      if (i % 23 == 0)
        w.flush();
    }
    w.finish();
    rejects([&] { w.finish(); });
    auto m = inspectMp4(file);
    CHECK(m.tracks.size() == 2);
    auto &t = m.tracks[0];
    CHECK(t.width == 1280 && t.height == 720 && t.rotation == 90 &&
          t.color.range == 2);
    CHECK(t.config == video.config && t.samples.size() == 91);
    CHECK(t.keyframeBefore({15, {1, 10}}) == 30);
    CHECK(t.keyframeBefore({-1, {1, 1}}) == 0);
    CHECK(t.samples[1].pts == 2002 && t.samples[2].pts == 1001 &&
          t.samples[2].dts == 2002);
    CHECK(m.tracks[1].samples[8].duration == 1024);
    for (size_t i = 0; i < 91; i++)
      CHECK(t.packet(file, 0, i).data == Bytes{uint8_t(i), 20});
    Bytes copy;
    remuxMp4(file, sink(copy),
             m.fragmented ? Mp4Layout::Progressive : Mp4Layout::Fragmented);
    auto other = inspectMp4(copy);
    CHECK(m.fragmented != other.fragmented);
    CHECK(other.tracks[0].samples[2].pts == 1001);
    CHECK(other.tracks[1].packet(copy, 1, 76).data == Bytes{0, 1, 2});
    rejects([&] { t.packet({}, 0, 1); });
    auto tag = findTag(file, m.fragmented ? "trun" : "stco");
    std::fill_n(file.begin() + std::ptrdiff_t(tag) + 12, 4, 0);
    rejects([&] { inspectMp4(file); });
  }
  {
    // A gap in a fragmented input is silence in presentation time. A raw
    // decoder concatenating the two frames would move the impulse forward.
    Bytes file;
    AacConfig c{48000, 1};
    auto fmt = Mp4Format::aac(c);
    fmt.leadIn = 127;
    fmt.presentationDuration = 4355;
    Mp4Writer gap(sink(file), {fmt}, Mp4Layout::Fragmented);
    AacEncoder encoder(c, 128);
    std::vector<float> first(1024);
    first[400] = .5;
    gap.write(0, encoder.encode(first), 0, 0, 3204, true);
    gap.flush();
    gap.write(0, encoder.encode({}), 3204, 3204, 1024, true);
    gap.finish();
    auto a = decodeMp4Audio(file);
    CHECK(a.frames() == 4355);
    CHECK(std::max_element(a.samples.begin(), a.samples.end()) -
              a.samples.begin() ==
          127 + 3204 + 400);
    CHECK(std::all_of(a.samples.begin() + 127 + 1024,
                      a.samples.begin() + 127 + 3204,
                      [](float f) { return f == 0; }));
    for (size_t i = 0; i < file.size(); i += 9) {
      auto changed = file;
      changed[i] ^= 0x80;
      try {
        auto m = inspectMp4(changed, 256);
        for (auto &t : m.tracks)
          for (auto &sample : t.samples)
            (void)sample.bytes(changed);
      } catch (const std::invalid_argument &) {
      } catch (const std::overflow_error &) {
      }
    }
  }
  bool fail = false;
  Mp4Writer w(
      [&](ByteView) {
        if (fail)
          throw std::runtime_error("full");
      },
      {Mp4Format::aac({48000, 2})});
  rejects([&] { w.write(0, {}, 0, 0, 1024, true); });
  rejects([&] { w.write(0, Bytes{1}, 1, 1, 1024, true); });
  rejects([&] { w.write(0, Bytes{1}, 0, INT64_MIN, 1024, true); });
  w.write(0, Bytes{1}, 0, 0, 1024, true);
  fail = true;
  rejects<std::runtime_error>([&] { w.finish(); });
  fail = false;
  rejects([&] { w.finish(); });
  for (Bytes bad : {Bytes{}, Bytes{0, 0, 0, 4, 'm', 'o', 'o', 'v'},
                    Bytes{0, 0, 0, 1, 'm', 'd', 'a', 't'}})
    rejects([&] { inspectMp4(bad); });
}
