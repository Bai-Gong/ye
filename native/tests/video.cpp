#include "check.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <ye/graph.hpp>
#include <ye/png.hpp>
#include <ye/video.hpp>
using namespace ye;
namespace {
void compare(const std::string &name, const Image &im, uint32_t hash) {
  auto actual = crc32(im.bytes());
  if (actual != hash)
    std::cerr << name << " got " << std::hex << actual << ", expected " << hash
              << std::dec << "\n";
  if (auto dir = std::getenv("YE_PIXEL_VERIFY_DIR")) {
    std::ifstream file(std::string(dir) + "/" + name + ".raw",
                       std::ios::binary);
    CHECK(file);
    Bytes data(std::istreambuf_iterator<char>(file), {});
    CHECK(data.size() == im.bytes().size());
    int maxDiff = 0;
    size_t diffs = 0;
    for (size_t i = 0; i < data.size(); i++) {
      int diff = std::abs(int(data[i]) - im.bytes()[i]);
      if (diff)
        diffs++;
      maxDiff = std::max(maxDiff, diff);
    }
    std::cout << name << ": " << data.size() << " bytes, " << diffs
              << " diffs, max " << maxDiff << "\n";
    CHECK(!diffs);
  }
  CHECK(actual == hash);
}
void oldFilters() {
  Image a(Pixel::Rgba8, 318, 182);
  auto raw = a.writable();
  for (size_t i = 0; i < raw.size(); i++)
    raw[i] = uint8_t((i * 7919 + i / 19) ^ (i >> 8));
  compare("source", a, 0x942b36e7);
  constexpr uint32_t yuvHash[] = {0x4b70f804, 0x7ff2316f, 0x277eb7fc,
                                  0xeb2870c4};
  constexpr uint32_t rgbaHash[] = {0x5dfaf260, 0x51eefde2, 0x0f4f7d11,
                                   0xbea12018};
  for (unsigned i = 0; i < 4; i++) {
    a.color.range = uint8_t(1 + i / 2);
    a.color.matrix = uint8_t(i % 2 ? 1 : 6);
    auto id = std::to_string(i / 2) + std::to_string(i % 2);
    auto yuv = convert(a, Pixel::Yuv420p);
    compare("yuv" + id, yuv, yuvHash[i]);
    auto rgba = convert(yuv, Pixel::Rgba8);
    compare("rgb" + id, rgba, rgbaHash[i]);
    auto bgr = convert(a, Pixel::Bgr24);
    CHECK(crc32(convert(bgr, Pixel::Yuv420p).bytes()) == yuvHash[i]);
    CHECK(crc32(convert(convert(yuv, Pixel::Bgra8), Pixel::Rgba8).bytes()) ==
          rgbaHash[i]);
    if (!i) {
      compare("crop", crop(yuv, 16, 18, 132, 52), 0x46f96ee2);
      struct Size {
        unsigned w, h;
        uint32_t yuv, rgba;
      };
      constexpr Size dims[] = {{128, 72, 0x8772c282, 0x5ff5be41},
                               {600, 402, 0x4394f30d, 0x4bc91064},
                               {318, 182, 0x4b70f804, 0x942b36e7},
                               {310, 186, 0xa13a0c6e, 0x2af0a870},
                               {12, 10, 0x6816d131, 0xc0aa19a8}};
      for (auto s : dims) {
        compare("scaled" + std::to_string(s.w), scale(yuv, s.w, s.h), s.yuv);
        compare("rgba" + std::to_string(s.w), scale(a, s.w, s.h), s.rgba);
      }
    }
  }
}
void edges() {
  Bytes ys{16, 235, 255, 99, 99, 17, 18, 19}, us{128, 128};
  YuvView v{3, 2, {ys, 5}, {us, 2}, {us, 2}};
  auto img = copyYuv(v);
  CHECK(img.bytes().size() == 10 && img.bytes()[3] == 17);
  auto col = convertYuv(v, Pixel::Rgba8);
  CHECK(col.bytes()[0] == 0 && col.bytes()[4] == 255 && col.bytes()[7] == 255);
  auto small = crop(col, 1, 1, 2, 1);
  CHECK(small.bytes()[0] == 2 && small.bytes()[4] == 3);
  CHECK(convert(col, Pixel::Yuv420p).bytes().size() == 10);
  for (auto p : {Pixel::Rgba8, Pixel::Yuv420p, Pixel::Rgb24}) {
    auto src = convert(col, p);
    for (auto degrees : {90u, 180u, 270u}) {
      auto t = rotate(rotate(src, degrees), 360 - degrees);
      CHECK(
          std::equal(t.bytes().begin(), t.bytes().end(), src.bytes().begin()));
    }
  }
  for (unsigned w = 1; w <= 24; w++)
    for (unsigned d = 1; d <= 24; d++) {
      Image mono(Pixel::Gray8, w, 9, Bytes(w * 9, 169));
      auto r = scale(mono, d, 13);
      CHECK(std::all_of(r.bytes().begin(), r.bytes().end(),
                        [](uint8_t x) { return x == 169; }));
    }
  v.y.stride = SIZE_MAX;
  rejects([&] { copyYuv(v); });
  v.y.stride = 2;
  rejects([&] { convertYuv(v, Pixel::Rgb24); });
  rejects([&] { crop(img, 1, 0, 2, 2); });
  rejects([&] { crop(col, 0, 1, UINT32_MAX, 1); });
  rejects([&] { scale(img, 2, 2); });
  rejects([&] { scale(col, 65536, 65536); });
  rejects([&] { rotate(col, 95); });
  rejects([&] { img.plane(3); });
  rejects([] { Image a(Pixel::Rgba8, 3, 2, Bytes(7)); });
  img.color.matrix = 9;
  rejects([&] { convert(img, Pixel::Rgba8); });
}
void graph() {
  FilterGraph g;
  CHECK(g.order().empty());
  FilterPort v{"picture", MediaType::Video}, a{"samples", MediaType::Audio};
  size_t crop = g.add({"crop", {v}, {v}, Crop{0, 0, 320, 180}});
  size_t source = g.add({"source", {}, {v, a}, {}});
  size_t fps = g.add({"fps", {v}, {v}, Fps{{30000, 1001}}});
  size_t gain = g.add({"volume", {a}, {a}, Gain{0.75f}});
  CHECK(g.nodes().size() == 4);
  rejects([&] { g.connect({source, 1}, {crop, 0}); });
  rejects([&] { g.connect({source, 2}, {gain, 0}); });
  rejects([&] { g.connect({4, 0}, {gain, 0}); });
  CHECK(g.edges().empty());
  g.connect({source, 0}, {crop, 0});
  g.connect({crop, 0}, {fps, 0});
  g.connect({crop, 0}, {fps, 0});
  CHECK(g.order() == std::vector<size_t>{source, gain, crop, fps});
  g.connect({source, 1}, {gain, 0});
  CHECK(g.order() == std::vector<size_t>{source, crop, gain, fps});
  g.connect({fps, 0}, {crop, 0});
  rejects([&] { g.order(); });
}
void timing() {
  std::vector<Timestamp> pts = {
      {1, {1, 1}}, {2, {1, 1}}, {4, {1, 2}}, {9, {1, 3}}};
  CHECK(frameIndices(pts, {2, 1}) == std::vector<size_t>{0, 0, 1, 1, 3});
  CHECK(nearestFrame(pts, {2001, {1, 1000}}) == 1);
  CHECK(nearestFrame(pts, {100, {1, 1}}) == 3);
  CHECK(frameIndices({}, {24, 1}).empty());
  rejects([&] { frameIndices(pts, {60000, 1001}, 10); });
  rejects([&] { frameIndices(pts, {}); });
  std::swap(pts[0], pts[1]);
  rejects([&] { frameIndices(pts, {1, 1}); });
  pts.clear();
  for (int i = 0; i < 240; i++)
    pts.push_back(Timestamp::fromFrame(i, {24000, 1001}));
  auto set = frameIndices(pts, {12000, 1001});
  CHECK(set.size() == 120 && set.back() == 238);
}
} // namespace
int main() {
  oldFilters();
  edges();
  timing();
  graph();
}
