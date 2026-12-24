#include "../src/h264/syntax.hpp"
#include "check.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <ye/mp4.hpp>
using namespace ye;
using namespace ye::avc;
namespace {
const Bytes baseline{0x67, 0x42, 0xc0, 0x1e, 0xda, 0x79},
    pps{0x68, 0xce, 0x3c, 0x80};
void parameters() {
  auto s = Sps::parse(baseline);
  CHECK(s.profile == 66 && s.width() == 16 && s.height() == 16 &&
        s.pocType == 2 && s.frameBits == 4 && s.maxRefs == 1 && s.progressive);
  CHECK(s.constraint(0) && s.constraint(1) && !s.constraint(2) &&
        !s.constraint(6));
  auto p = Pps::parse(pps, &s);
  CHECK(p.qp == 26 && !p.cabac && p.deblock && p.refs[0] == 1 &&
        p.refs[1] == 1);
  auto cropped = Sps::parse(Bytes{0x67, 0x4d, 0, 0x1e, 0xf9, 0x7a, 0xaa});
  CHECK(cropped.width() == 30 && cropped.height() == 14 && cropped.left == 2 &&
        cropped.top == 2);
  // Legacy handcrafted 4:4:4 sample missed the gaps flag: it claims
  // a VUI extension but ends before the last flags and rbsp_stop_one_bit.
  rejects(
      [] { Sps::parse(Bytes{0x67, 0x64, 0, 0x28, 0x91, 0x96, 0xbc, 0x80}); });
  auto high = Sps::parse(Bytes{0x67, 0x64, 0, 0x28, 0x91, 0x96, 0x9e, 0x40});
  CHECK(high.width() == 16 && high.height() == 16 && high.chroma == 3 &&
        high.lumaDepth == 8);
  auto poc = Sps::parse(Bytes{0x67, 0x42, 0xc0, 0x0a, 0xd2, 0x9b, 0x44, 0x79});
  CHECK(poc.pocType == 1 && poc.referenceOffsets == std::vector<int>{-1, 1} &&
        poc.bottomOffset == 1);
  CHECK(levelFor(176, 144, {15, 1}) == 10);
  CHECK(levelFor(1920, 1080, {30000, 1001}) == 40);
  CHECK(levelFor(3840, 2160, {60, 1}) == 52);
  CHECK(!levelFor(8192, 4320, {60, 1}));
  CHECK(!levelFor(UINT32_MAX, UINT32_MAX, {60, 1}));
  rejects([] { Sps::parse(pps); });
  rejects([] { Pps::parse(baseline); });
  for (size_t i = 0; i < baseline.size(); i++)
    rejects([&] { Sps::parse(ByteView(baseline).first(i)); });
  for (size_t i = 0; i < pps.size(); i++)
    rejects([&] { Pps::parse(ByteView(pps).first(i)); });
}
void packaging() {
  auto annex = annexB({baseline, pps});
  for (unsigned n = 1; n <= 4; n++) {
    auto packet = avcc(splitAnnexB(annex), n);
    CHECK(annexB(splitAvcc(packet, n)) == annex);
    Config c{66, 192, 30, n, {baseline}, {pps}, {}};
    auto extra = c.serialize();
    CHECK(Config::parse(extra).serialize() == extra);
    for (size_t i = 0; i < extra.size(); i++)
      rejects([&] { Config::parse(ByteView(extra).first(i)); });
  }
  auto mixed = Bytes{0, 0, 1, 0x65, 0x34, 0, 0, 0, 0, 1, 0x41, 0x56};
  CHECK(avcc(splitAnnexB(mixed), 1) == Bytes{2, 0x65, 0x34, 2, 0x41, 0x56});
  rejects([] { NalHeader::parse(Bytes{128}); });
  rejects([] { splitAvcc(Bytes{1, 0}); });
  rejects([] { splitAvcc(Bytes{0}, 1); });
  rejects([] { splitAvcc(Bytes{2, 5}, 1); });
  rejects([] { splitAnnexB(Bytes{9, 0, 0, 1, 2}); });
  rejects([] { avcc({Bytes(256)}, 1); });
  rejects([] { avcc({}, 5); });
  Bytes a{0, 0, 0, 0, 1, 0, 0, 2, 0, 0, 3, 0, 0, 4, 3, 0, 0, 0, 0, 0, 0};
  CHECK(unescape(escape(a)) == a);
  Writer bits;
  for (int i = -65535; i <= 65535; i++)
    bits.se(i);
  bits.se(INT_MAX);
  bits.se(-INT_MAX);
  bits.ue(UINT_MAX - 1);
  Reader r(bits.bytes());
  for (int i = -65535; i <= 65535; i++)
    CHECK(r.se() == i);
  CHECK(r.se() == INT_MAX && r.se() == -INT_MAX && r.ue() == UINT_MAX - 1);
  rejects([&] { bits.se(INT_MIN); });
  rejects([&] { bits.ue(UINT_MAX); });
  rejects([] {
    Bytes zero(8);
    Reader(zero).ue();
  });
}
void malformed() {
  std::mt19937 gen(1308321);
  for (unsigned i = 0; i < 2048; i++) {
    Bytes b(2 + gen() % 96);
    for (auto &v : b)
      v = uint8_t(gen());
    b[0] = uint8_t(i & 1 ? 0x67 : 0x68);
    try {
      if (i & 1) {
        auto s = Sps::parse(b);
        CHECK(s.width() > 0 && s.height() > 0 && s.id < 32);
      } else {
        auto p = Pps::parse(b);
        CHECK(p.id < 256 && p.spsId < 32);
      }
    } catch (const std::invalid_argument &) {
    }
    CHECK(unescape(escape(b)) == b);
  }
}
void corpus() {
  auto dir = std::getenv("YE_AVC_VERIFY_DIR");
  if (!dir)
    return;
  size_t files = 0, packets = 0, slices[3] = {};
  for (auto &path : std::filesystem::directory_iterator(dir)) {
    if (path.path().extension() != ".mp4")
      continue;
    std::ifstream in(path.path(), std::ios::binary);
    Bytes data(std::istreambuf_iterator<char>(in), {});
    auto movie = inspectMp4(data);
    auto t = movie.first(TrackKind::Video);
    if (!t || t->codec != "avc1")
      continue;
    auto c = Config::parse(t->config);
    CHECK(c.serialize() == t->config);
    auto s = Sps::parse(c.sequences.at(0));
    CHECK(s.width() == t->width && s.height() == t->height);
    auto p = Pps::parse(c.pictures.at(0), &s);
    CHECK(p.spsId == s.id);
    for (auto &sample : t->samples) {
      auto packet = sample.bytes(data);
      auto result = avcc(splitAvcc(packet, c.lengthSize), c.lengthSize);
      CHECK(std::equal(packet.begin(), packet.end(), result.begin(),
                       result.end()));
      for (auto nal : splitAvcc(packet, c.lengthSize)) {
        auto nh = NalHeader::parse(nal);
        if (!nh.vcl())
          continue;
        auto rbsp = unescape(nal.subspan(1));
        Reader reader(rbsp);
        auto sh = Slice::parse(reader, nh, s, p);
        CHECK(reader.position() < rbsp.size() * 8);
        slices[sh.type]++;
      }
      ++packets;
    }
    files++;
  }
  std::cout << files << " avcC records and " << packets << " packets\n";
  std::cout << "slices I/P/B " << slices[2] << "/" << slices[0] << "/"
            << slices[1] << "\n";
  CHECK(files && packets);
}
} // namespace
int main() {
  parameters();
  packaging();
  malformed();
  corpus();
}
