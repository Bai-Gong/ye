#include "check.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <ye/avc.hpp>
#include <ye/h264.hpp>
#include <ye/mp4.hpp>
using namespace ye;
namespace {
void settings() {
  H264Settings s{16, 16};
  for (auto bad : {0u, 1u, 17u, 8192u}) {
    rejects([=] { H264Encoder enc({bad, bad}); });
  }
  for (auto bad : {-1, 0, 52}) {
    s.quality = bad;
    rejects([=] { H264Encoder enc(s); });
  }
  s.quality = 1;
  s.rate = {0};
  rejects([=] { H264Encoder enc(s); });
  s.rate = {25};
  s.gop = 0;
  rejects([=] { H264Encoder enc(s); });
  s.gop = 1;
  s.bitrate = 0;
  rejects([=] { H264Encoder enc(s); });
  s.bitrate.reset();
  H264Encoder enc(s);
  rejects([&] { enc.reconstruction(); });
  rejects([&] { enc.encode(Image(Pixel::Yuv420p, 32, 16)); });
  rejects([&] { enc.encode(Image(Pixel::Rgb24, 16, 16)); });
  rejects([&] { enc.encode(YuvView{16, 16, {}, {}, {}}); });
  Image image(Pixel::Yuv420p, 16, 16);
  CHECK(enc.encode(image).keyframe && enc.encode(image).keyframe);
}
// Same 320x240 alternating checkerboard and gradient as the Rust rate test.
Image pattern(unsigned t, unsigned w = 320, unsigned h = 240) {
  Image frame(Pixel::Yuv420p, w, h);
  auto luma = frame.plane(0);
  auto u = frame.plane(1);
  auto v = frame.plane(2);
  for (unsigned y = 0; y < h; y++)
    for (unsigned x = 0; x < w; x++) {
      unsigned a = x - 2 * t, b = y - (4 + t);
      luma[y * w + x] = (t % 2 && a < 160 && b < 112)
                            ? ((a / 8 + b / 8) % 2 ? 224 : 32)
                            : uint8_t(16 + x / 4 + y / 6 + t);
      if (x < w / 2 && y < h / 2) {
        u[y * (w / 2) + x] = uint8_t(64 + x / 4);
        v[y * (w / 2) + x] = uint8_t(128 + y / 6);
      }
    }
  return frame;
}
void write(std::ostream &out, ByteView bytes) {
  out.write(reinterpret_cast<const char *>(bytes.data()),
            std::streamsize(bytes.size()));
  CHECK(out.good());
}
void sequence(unsigned w, unsigned h, int qp, unsigned n,
              const std::string &name) {
  H264Settings s{w,  h,  {30000, 1001},       29, H264Quality::Qp,
                 qp, {}, Color{1, 1, 1, 1, 1}};
  H264Encoder encoder(s);
  auto avcc = avc::Config::parse(encoder.config());
  auto sps = avc::Sps::parse(avcc.sequences.at(0));
  CHECK(sps.width() == w && sps.height() == h && sps.timeScale == 60000 &&
        sps.tickUnits == 1001 && sps.fixedFps);
  CHECK(sps.color.matrix == 1 && sps.color.range == 1 &&
        sps.color.chromaLocation == 1);
  H264Decoder decoder(encoder.config());
  auto path = std::getenv("YE_ENCODE_VERIFY_DIR");
  Bytes movie;
  std::ofstream yuv;
  auto format =
      Mp4Format::avc(uint16_t(w), uint16_t(h), 30000, encoder.config());
  format.color = s.color;
  Mp4Writer mux(
      [&](ByteView chunk) {
        movie.insert(movie.end(), chunk.begin(), chunk.end());
      },
      {format});
  if (path)
    yuv.open(std::filesystem::path(path) / (name + ".yuv"), std::ios::binary);
  unsigned last = 0;
  double error = 0;
  uint32_t seed = 1;
  for (unsigned i = 0; i < n; i++) {
    auto input = pattern(i, w, h);
    if (i % 9 == 7)
      for (auto &x : input.writable()) {
        seed = seed * 1664525 + 1013904223;
        x = uint8_t(seed >> 24);
      }
    auto packet = encoder.encode(input, i == 38);
    if (i == 38 || i - last == s.gop)
      last = i;
    CHECK(packet.keyframe == (last == i));
    CHECK(packet.pts == Timestamp::fromFrame(i, s.rate) &&
          packet.pts == packet.dts);
    mux.write(packet);
    auto expected = encoder.reconstruction();
    decoder.push(packet);
    auto output = decoder.pull();
    CHECK(output && output->pts == packet.pts);
    CHECK(std::ranges::equal(expected.bytes(), output->image.bytes()));
    if (path)
      write(yuv, expected.bytes());
    for (size_t k = 0; k < input.bytes().size(); k++) {
      int d = input.bytes()[k] - expected.bytes()[k];
      error += d * d;
    }
  }
  decoder.finish();
  CHECK(!decoder.pull());
  mux.finish();
  auto track = inspectMp4(movie).tracks.at(0);
  CHECK(track.samples.size() == n && track.duration() == int64_t(n) * 1001);
  if (path) {
    std::ofstream mp4(std::filesystem::path(path) / (name + ".mp4"),
                      std::ios::binary);
    write(mp4, movie);
  }
  double psnr =
      10 * std::log10(255. * 255 * n * w * h * 1.5 / std::max(1., error));
  std::cout << name << " PSNR " << psnr << std::endl;
  if (qp <= 24)
    CHECK(psnr > 34);
}
int64_t rate(unsigned target, H264Quality mode) {
  H264Settings s{320, 240, {25}, 12, mode, mode == H264Quality::Crf ? 18 : 24};
  if (target)
    s.bitrate = target;
  H264Encoder encoder(s);
  H264Decoder decoder(encoder.config());
  int64_t bits = 0;
  for (unsigned i = 0; i < 90; i++) {
    auto packet = encoder.encode(pattern(i));
    bits += int64_t(packet.data.size()) * 8;
    decoder.push(packet);
    auto decoded = decoder.pull();
    CHECK(decoded && std::ranges::equal(decoded->image.bytes(),
                                        encoder.reconstruction().bytes()));
  }
  int64_t bps = bits * 25 / 90;
  std::cout << (mode == H264Quality::Crf ? "CRF" : "QP") << " target " << target
            << " rate " << bps << std::endl;
  return bps;
}
void strided() {
  H264Settings s{34, 18};
  auto input = pattern(6, s.width, s.height);
  Bytes storage[3];
  auto pad = [&](unsigned k) {
    size_t width = s.width >> (k != 0), height = s.height >> (k != 0),
           stride = width + 7 + k;
    storage[k].assign(stride * (height - 1) + width, 0xff);
    for (size_t y = 0; y < height; y++)
      std::copy_n(input.plane(k).data() + width * y, width,
                  storage[k].data() + stride * y);
    return PlaneView{storage[k], stride};
  };
  YuvView view{s.width, s.height, pad(0), pad(1), pad(2)};
  H264Encoder a(s), b(s);
  CHECK(a.config() == b.config());
  CHECK(a.encode(input).data == b.encode(view).data);
  auto original = a.reconstruction();
  auto skipped = a.encode(original);
  CHECK(!skipped.keyframe && skipped.data.size() <= 16);
  CHECK(skipped.data == b.encode(original).data);
}
void limits() {
  auto low = rate(300000, H264Quality::Qp);
  auto high = rate(800000, H264Quality::Qp);
  auto capped = rate(300000, H264Quality::Crf);
  auto free = rate(0, H264Quality::Crf);
  CHECK(low >= 225000 && low <= 375000);
  CHECK(high > low);
  CHECK(capped <= 360000 && capped * 2 <= free);
}
} // namespace
int main() {
  settings();
  sequence(2, 2, 1, 12, "tiny");
  sequence(48, 32, 4, 18, "fine");
  sequence(174, 90, 24, 68, "cropped");
  sequence(144, 96, 51, 22, "coarse");
  strided();
  limits();
}
