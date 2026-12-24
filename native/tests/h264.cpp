#include "../src/h264/bits.hpp"
#include "check.hpp"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <ye/h264.hpp>
#include <ye/mp4.hpp>
using namespace ye;
using namespace ye::avc;
namespace {
Config parameters() {
  Writer s;
  s.put(77, 8);
  s.put(0, 8);
  s.put(30, 8);
  s.ue(0);
  s.ue(0);
  s.ue(0);
  s.ue(0);
  s.ue(2);
  s.bit(false);
  s.ue(0);
  s.ue(0);
  s.bit(true);
  s.bit(true);
  s.bit(true);
  s.ue(0);
  s.ue(1);
  s.ue(0);
  s.ue(1);
  s.bit(true);
  s.put(0, 8);
  s.bit(true);
  s.bit(true);
  s.ue(0);
  s.ue(0);
  s.ue(8);
  s.ue(8);
  s.ue(1);
  s.ue(2);
  Writer p;
  p.ue(0);
  p.ue(0);
  p.bit(false);
  p.bit(false);
  p.ue(0);
  p.ue(0);
  p.ue(0);
  p.put(0, 3);
  p.se(0);
  p.se(0);
  p.se(0);
  p.put(0, 3);
  return Config{77, 0, 30, 4, {s.nal(0x67)}, {p.nal(0x68)}, {}};
}
Bytes unit(unsigned kind, unsigned poc) {
  Writer w;
  w.ue(0);
  w.ue(kind);
  w.ue(0);
  w.put(kind == 2 ? 0 : kind + 1, 4);
  if (kind == 2)
    w.ue(0);
  w.put(poc, 4);
  if (kind == 1)
    w.bit(true);
  if (kind < 2) {
    w.bit(false);
    w.bit(false);
    if (kind)
      w.bit(false);
  }
  if (kind == 2)
    w.put(0, 2);
  if (!kind)
    w.bit(false);
  w.se(0);
  if (kind == 2) {
    w.ue(25);
    w.align();
    for (unsigned i = 0; i < 384; i++)
      w.put(i % 256, 8);
  } else
    w.ue(1);
  return w.nal(kind == 2 ? 0x65 : kind == 1 ? 0x01 : 0x41);
}
void synthetic() {
  auto config = parameters();
  Bytes idr = unit(2, 0), p = unit(0, 4), b = unit(1, 2);
  H264Decoder d(config.serialize());
  for (int pass = 0; pass < 2; pass++) {
    d.reset();
    auto feed = [&](ByteView nal, int pts) {
      d.push(avcc({nal}), Timestamp{pts, {1, 24}}, Timestamp{1, {1, 24}});
    };
    feed(idr, 0);
    CHECK(!d.pull());
    feed(p, 2);
    feed(b, 1);
    d.finish();
    d.finish();
    for (int i = 0; i < 3; i++) {
      auto v = d.pull();
      CHECK(v && v->poc == 2 * i && v->pts->ticks == i &&
            v->duration->ticks == 1 && v->keyframe == (i == 0));
      CHECK(v->image.width() == 14 && v->image.height() == 14);
      for (unsigned y = 0; y < 14; y++)
        for (unsigned x = 0; x < 14; x++)
          CHECK(v->image.bytes()[14 * y + x] == 16 * y + x);
    }
    CHECK(!d.pull());
    rejects([&] { feed(p, 1); });
  }
  d.reset();
  rejects([&] { d.push(avcc({p})); });
  rejects([&] { d.push(avcc({idr})); });
  d.reset();
  d.push(avcc({idr}));
  d.finish();
  CHECK(d.pull());
  H264Decoder raw;
  raw.push(annexB({config.sequences[0], config.pictures[0], idr, p, b}));
  raw.finish();
  CHECK(raw.pull()->poc == 0 && raw.pull()->poc == 2 && raw.pull()->poc == 4 &&
        !raw.pull());
  H264Decoder small(config.serialize(), 32);
  rejects([&] { small.push(avcc({idr})); });
  for (size_t length = 1; length < idr.size(); length += 7) {
    d.reset();
    rejects([&] {
      d.push(avcc({ByteView(idr).first(length)}));
      d.finish();
    });
  }
}
void corruption() {
  auto config = parameters();
  H264Decoder decoder(config.serialize());
  auto valid = unit(2, 0);
  // Try malformed packet headers and slice syntax, then recover at an IDR.
  for (size_t offset = 0; offset < 6; offset++) {
    for (unsigned value = 0; value < 256; value += 7) {
      decoder.reset();
      auto bad = valid;
      bad[offset] = uint8_t(value);
      try {
        decoder.push(avcc({bad}));
        decoder.finish();
        if (auto v = decoder.pull())
          CHECK(v->image.width() == 14);
      } catch (const std::invalid_argument &) {
      }
      decoder.reset();
      decoder.push(avcc({valid}));
      decoder.finish();
      CHECK(decoder.pull()->keyframe);
    }
  }
}
void verify(const std::filesystem::path &path, size_t &count) {
  std::ifstream in(path, std::ios::binary);
  auto yuv = path;
  std::ifstream ref(yuv.replace_extension(".yuv"), std::ios::binary);
  CHECK(in && ref);
  Bytes data(std::istreambuf_iterator<char>(in), {});
  auto movie = inspectMp4(data);
  auto stream = movie.first(TrackKind::Video);
  CHECK(stream && stream->codec == "avc1");
  H264Decoder decoder(stream->config);
  std::vector<size_t> order(stream->samples.size());
  std::iota(order.begin(), order.end(), 0);
  std::stable_sort(order.begin(), order.end(), [&](size_t i, size_t j) {
    return stream->samples[i].pts < stream->samples[j].pts;
  });
  size_t output = 0;
  auto drain = [&] {
    while (auto frame = decoder.pull()) {
      auto &sample = stream->samples[order.at(output++)];
      CHECK(frame->pts == Timestamp{sample.pts, stream->timeBase()});
      CHECK(frame->duration == Timestamp{sample.duration, stream->timeBase()});
      auto &image = frame->image;
      CHECK(image.width() == stream->width &&
            image.height() == stream->height &&
            image.format() == Pixel::Yuv420p);
      Bytes expected(image.bytes().size());
      CHECK(ref.read(reinterpret_cast<char *>(expected.data()),
                     std::streamsize(expected.size())));
      CHECK(
          std::equal(expected.begin(), expected.end(), image.bytes().begin()));
    }
  };
  try {
    for (size_t i = 0; i < order.size(); i++) {
      decoder.push(stream->packet(data, 0, i));
      drain();
    }
    decoder.finish();
    drain();
    CHECK(output == order.size() && ref.peek() == EOF);
  } catch (...) {
    std::cerr << path << " after " << output << " frames\n";
    throw;
  }
  count += output;
}
} // namespace
int main() {
  synthetic();
  corruption();
  if (auto dir = std::getenv("YE_H264_VERIFY_DIR")) {
    size_t files = 0, frames = 0;
    for (auto &e : std::filesystem::directory_iterator(dir)) {
      if (e.path().extension() == ".mp4") {
        verify(e.path(), frames);
        files++;
      }
    }
    CHECK(files && frames);
    std::cout << files << " videos, " << frames
              << " exact YUV frames and timestamps\n";
  }
}
