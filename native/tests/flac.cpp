#include "check.hpp"
#include <cmath>
#include <fstream>
#include <ye/flac.hpp>
using namespace ye;
int main(int argc, char **argv) {
  for (auto channels : {1, 2, 6, 8}) {
    Audio a{44100, uint16_t(channels),
            std::vector<float>(size_t(channels) * 8319)};
    for (size_t i = 0; i < a.frames(); i++) {
      a.samples[i * channels] = (i % 2 ? .25f : -.5f);
      if (channels > 1)
        a.samples[i * channels + 1] = float(int(i % 401) - 200) / 512;
    }
    for (unsigned depth : {16u, 24u}) {
      auto data = encodeFlac(a, depth);
      CHECK(inspectFlac(data).depth == depth);
      CHECK(decodeFlac(data).samples == a.samples);
      rejects([&] { decodeFlac(data, a.samples.size() - 1); });
      for (size_t i = 0; i < 56; i++)
        rejects([&] { decodeFlac(ByteView(data).first(i)); });
      data.back() ^= 1;
      rejects([&] { decodeFlac(data); });
    }
  }
  Audio silent{48000, 2, std::vector<float>(2 * 525000)};
  auto bytes = encodeFlac(silent);
  CHECK(bytes.size() < 4096);
  CHECK(decodeFlac(bytes).samples == silent.samples);
  CHECK(decodeFlac(encodeFlac({8000, 1, {.25f}})).samples[0] == .25f);
  rejects([] { encodeFlac({44100, 1, {NAN}}); });
  if (argc == 2) {
    std::ofstream(argv[1], std::ios::binary)
        .write(reinterpret_cast<const char *>(bytes.data()),
               std::streamsize(bytes.size()));
  } else if (argc == 3) {
    std::ifstream file(argv[2], std::ios::binary);
    Bytes external{std::istreambuf_iterator<char>(file), {}};
    auto check = decodeFlac(external);
    CHECK(check.samples == silent.samples);
  }
}
