#include "../conformance/checks.hpp"
#include "check.hpp"
#include <sstream>
using namespace checks;
int main() {
  const std::string head = "manifest_version = 1\n";
  const std::string entry = "[[vector]]\nname=\"test1\"\ncodec="
                            "\"h264\"\ncontainer=\"mp4\"\nsha256=\"" +
                            std::string(64, '0') + "\"\n";
  const std::string src = "source=\"local\"\n";
  const std::string gen = "generate=\"test recipe\"\n";
  const std::string version = "ffmpeg_version=\"test\"\n";
  const std::string future =
      "[[pending_vector]]\nname=\"unknown\"\nsource=\"local\"\n";
  auto parse = [](const std::string &s) {
    std::istringstream in(s);
    return Manifest::parse(in);
  };
  auto m = parse(head + entry + gen + version + "set=\"ip30\"\n" + future);
  CHECK(m.vectors.size() == 1 && m.vectors[0].set == "ip30" &&
        m.pending.size() == 1);
  CHECK(parse(head + entry + src).vectors.front().set.empty());
  CHECK(parse(head + future).vectors.empty());
  for (auto &bad :
       {entry + src, head + entry, head + entry + gen,
        head + entry + src + version, head + entry + gen + src + version,
        head + entry + src + src, head + entry + src + "key=\"unsupported\"\n",
        head + entry + src + entry + src, head + entry + src + "[[vector]]\n",
        head + entry.substr(0, entry.size() - 3) + "\"\n" + src,
        head + "[[pending_vector]]\nname=\"../bad\"\n" + src})
    rejects<std::invalid_argument>([&] { parse(bad); });
  avc::Config c;
  c.sequences = {{0x67}};
  c.pictures = {{0x68}};
  Bytes idr{0x65}, sei{0x06}, p{0x41};
  auto aligned = checks::align({sei, idr, idr, c.sequences[0], idr}, c);
  CHECK(aligned.size() == 10 && aligned[0][0] == 6 && aligned[1][0] == 0x67 &&
        aligned[8][0] == 0x68);
  CHECK(checks::align({p}, c).size() == 3);
  CHECK(checks::align({c.sequences[0], c.pictures[0], idr}, c).size() == 3);
  Delta d;
  Bytes zero(16 * 64 * 3 / 2), native = zero;
  native[1] = 1;
  d.yuv(native, zero, 16, 64);
  CHECK(d.frames == 1 && d.maxAbs == 1 && d.changed == 1);
  native[4] = 1;
  rejects([&] { d.yuv(native, zero, 16, 64); });
  native[4] = 0;
  native[1] = 2;
  rejects([&] { d.yuv(native, zero, 16, 64); });
  rejects([&] { d.yuv(native, zero, 32, 64); });
  Bytes ref(2048), pcm = ref;
  pcm[0] = 4;
  d.pcm(pcm, ref, 1);
  CHECK(d.frames == 2 && d.maxAbs == 4 && d.changed == 2);
  pcm[2] = 2;
  rejects([&] { d.pcm(pcm, ref, 1); });
  pcm[0] = 5;
  pcm[2] = 0;
  rejects([&] { d.pcm(pcm, ref, 1); });
  pcm[0] = 255;
  pcm[1] = 255;
  d.pcm(pcm, ref, 1);
  pcm[1] = 127;
  ref[1] = 128;
  rejects([&] { d.pcm(pcm, ref, 1); });
}
