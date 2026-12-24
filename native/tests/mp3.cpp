#include "check.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <ye/mp3.hpp>
using namespace ye;
int main(int argc, char **argv) {
  for (auto rate : {48000u, 44100u, 32000u, 24000u, 22050u, 16000u, 12000u,
                    11025u, 8000u}) {
    for (auto channels : {1u, 2u}) {
      auto kbps = rate >= 32000 ? 192u : 64u;
      for (auto n : {1u, 576u, 4096u}) {
        Audio input{rate, uint16_t(channels), std::vector<float>(n * channels)};
        input.samples[0] = .5;
        input.samples.back() = -.25;
        if (n > 576)
          input.samples[577 * channels] = .75;
        auto packet = encodeMp3(input, kbps);
        auto probe = inspectMp3(packet);
        CHECK(probe.delay == 1057 && probe.frames == n &&
              probe.channels == channels && probe.rate == rate);
        auto output = decodeMp3(packet);
        CHECK(output.samples.size() == input.samples.size());
        for (auto v : output.samples)
          CHECK(std::isfinite(v));
        if (n == 4096) {
          auto peak =
              std::max_element(output.samples.begin(), output.samples.end());
          CHECK(*peak > .04f);
          CHECK(size_t(peak - output.samples.begin()) / channels == 577);
        }
        if (rate == 48000 && n == 4096 && channels == 2 && argc > 1) {
          std::ofstream(argv[1], std::ios::binary)
              .write(reinterpret_cast<const char *>(packet.data()),
                     std::streamsize(packet.size()));
        }
        rejects([&] { decodeMp3(packet, input.samples.size() - 1); });
        packet.pop_back();
        rejects([&] { decodeMp3(packet); });
      }
    }
  }
  rejects([] { encodeMp3({44100, 1, {0}}, 193); });
  rejects([] { encodeMp3({19000, 1, {0}}); });
  rejects([] { encodeMp3({44100, 1, {NAN}}); });
  rejects([] { decodeMp3(Bytes{'I', 'D', '3', 4, 0, 0, 0, 0, 1, 0}); });
  auto data = encodeMp3({44100, 1, {0}}, 128);
  data.insert(data.begin(), {'I', 'D', '3', 4, 0, 0, 0, 0, 0, 0});
  CHECK(decodeMp3(data).frames() == 1);
}
