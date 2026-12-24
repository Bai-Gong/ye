#include "check.hpp"
#include <cmath>
#include <ye/audio.hpp>
using namespace ye;
int main() {
  Audio a{48000, 2, {-1, 0, .5, .25, -.5, -.25, 0, .75}};
  for (auto f : {Pcm::U8, Pcm::S16, Pcm::S24, Pcm::S32, Pcm::F32}) {
    auto b = encodeWave(a, f);
    auto info = inspectWave(b);
    CHECK(info.format == f && info.rate == a.rate && info.channels == 2 &&
          info.frames() == 4);
    CHECK(decodeWave(b).samples == a.samples);
    rejects([&] { decodeWave(b, 7); });
    for (size_t i = 0; i < b.size(); ++i)
      rejects([&] { inspectWave(ByteView(b).first(i)); });
    b[32] = 0;
    rejects([&] { decodeWave(b); });
  }
  a.reverse(1, 3);
  CHECK(a.samples == std::vector<float>{-1, 0, -.5, -.25, .5, .25, 0, .75});
  rejects([&] { a.reverse(3, 5); });
  CHECK(encodeWave({44100, 1, {0}}, Pcm::U8).size() == 46);
  CHECK(encodePcm(std::vector<float>{-2, 0, 2}, Pcm::S16) ==
        Bytes{0, 128, 0, 0, 255, 127});
  CHECK(encodePcm(std::vector<float>{-1, 0, 1}, Pcm::S24) ==
        Bytes{0, 0, 128, 0, 0, 0, 255, 255, 127});
  rejects([] { encodeWave({44100, 1, {NAN}}, Pcm::F32); });
  rejects([] { decodePcm(Bytes{0, 0, 128, 127}, Pcm::F32); });
  rejects([] { encodeWave({44100, 2, {1}}, Pcm::S16); });
  auto ex = encodeWave(a);
  ex.insert(ex.begin() + 36, {22, 0, 16, 0, 3,   0, 0, 0,   1, 0,  0,   0,
                              0,  0, 16, 0, 128, 0, 0, 170, 0, 56, 155, 113});
  ex[4] += 24;
  ex[16] = 40;
  ex[20] = 254;
  ex[21] = 255;
  CHECK(decodeWave(ex).samples == a.samples);
  ex[40] = 4;
  rejects([&] { inspectWave(ex); });
}
