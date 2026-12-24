#include "../src/h264/picture.hpp"
#include "check.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <ye/mp4.hpp>
using namespace ye;
using namespace ye::avc;
namespace {
Image decode(const Nals &nals, const Sps &s, const Pps &p) {
  Picture picture(s.mbWidth, s.mbHeight);
  Lists empty;
  for (auto v : nals) {
    auto h = NalHeader::parse(v);
    if (!h.vcl())
      continue;
    CHECK(h.type == 5);
    auto data = unescape(v.subspan(1));
    Reader r(data);
    auto a = Slice::parse(r, h, s, p);
    SliceDecoder(picture, s, p, a, r, empty).decode(dataBits(data));
  }
  deblock(picture);
  return picture.display(s);
}
void tiny() {
  // Single 16x16 black IDR, libx264 qp=23, in CAVLC and CABAC syntax.
  Bytes header{0x67, 0x64, 0x10, 0x0a, 0xac, 0xbb, 0xd8, 0x08, 0x80,
               0,    0,    3,    0,    0x80, 0,    0,    0x19, 2};
  Sps s = Sps::parse(header);
  for (bool arithmetic : {false, true}) {
    Bytes params{0x68, uint8_t(arithmetic ? 0xee : 0xce), 0x0f, 0x2c, 0x8b};
    Pps p = Pps::parse(params, &s);
    Bytes idr = arithmetic ? Bytes{0x65, 0x88, 0x84, 0x3f, 0xfe, 0xed,
                                   0xcf, 0xe0, 0x53, 0x2d, 0xa4, 0x31}
                           : Bytes{0x65, 0x88, 0x84, 0x3f, 0x26,
                                   0x28, 0,    0x09, 0x03, 0xe0};
    auto output = decode({idr}, s, p);
    CHECK(output.bytes().size() == 384);
    for (unsigned i = 0; i < 384; i++)
      CHECK(output.bytes()[i] == (i < 256 ? 16 : 128));
    rejects([&] { decode({idr, idr}, s, p); });
    rejects([&] { decode({ByteView(idr).first(5)}, s, p); });
  }
  rejects([] { Picture p(4096, 4096); });
  Writer raw;
  raw.ue(0);
  raw.ue(2);
  raw.ue(0);
  raw.put(0, 4);
  raw.ue(0);
  raw.put(0, 2);
  raw.se(0);
  raw.ue(25);
  raw.align();
  for (unsigned i = 0; i < 384; i++)
    raw.put(i % 256, 8);
  auto v = raw.nal(0x65);
  Sps simple;
  simple.mbWidth = simple.mbHeight = 1;
  auto pcm = decode({v}, simple, Pps{});
  for (unsigned i = 0; i < 384; i++)
    CHECK(pcm.bytes()[i] == (i % 256));
  simple.mbWidth = 2;
  rejects([&] { decode({v}, simple, Pps{}); });
}
void corpus() {
  auto dir = std::getenv("YE_IDR_VERIFY_DIR");
  if (!dir)
    return;
  unsigned frames = 0, files = 0;
  for (auto &path : std::filesystem::directory_iterator(dir)) {
    auto file = path.path();
    if (file.extension() != ".mp4")
      continue;
    std::ifstream input(file, std::ios::binary),
        reference(file.parent_path() / (file.stem().string() + ".yuv"),
                  std::ios::binary);
    CHECK(input && reference);
    Bytes source(std::istreambuf_iterator<char>(input), {});
    auto movie = inspectMp4(source);
    auto t = movie.first(TrackKind::Video);
    CHECK(t && t->codec == "avc1");
    auto c = Config::parse(t->config);
    auto s = Sps::parse(c.sequences.at(0));
    auto p = Pps::parse(c.pictures.at(0), &s);
    std::vector<size_t> order(t->samples.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
      return t->samples[a].pts < t->samples[b].pts;
    });
    for (size_t i = 0; i < order.size(); i++) {
      auto &sample = t->samples[order[i]];
      if (!sample.keyframe)
        continue;
      auto nals = splitAvcc(sample.bytes(source), c.lengthSize);
      if (std::none_of(nals.begin(), nals.end(), [](auto nal) {
            return NalHeader::parse(nal).type == 5;
          }))
        continue;
      try {
        auto image = decode(nals, s, p);
        Bytes expected(image.bytes().size());
        reference.seekg(std::streamoff(i * expected.size()));
        CHECK(reference.read(reinterpret_cast<char *>(expected.data()),
                             std::streamsize(expected.size())));
        CHECK(std::equal(expected.begin(), expected.end(),
                         image.bytes().begin()));
      } catch (...) {
        std::cerr << file << " frame " << i << "\n";
        throw;
      }
      frames++;
    }
    files++;
  }
  CHECK(files && frames);
  std::cout << files << " videos, " << frames << " pixel-exact IDR frames\n";
}
} // namespace
int main() {
  tiny();
  corpus();
}
