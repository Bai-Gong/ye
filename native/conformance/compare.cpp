#include "checks.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace checks {
using namespace std;
avc::Nals align(const avc::Nals &in, const avc::Config &cfg) {
  avc::Nals out;
  bool sequence = false, picture = false, idr = false;
  auto parameters = [&] {
    if (!sequence)
      for (auto &nal : cfg.sequences)
        out.emplace_back(nal);
    if (!picture)
      for (auto &nal : cfg.pictures)
        out.emplace_back(nal);
  };
  for (auto nal : in) {
    switch (avc::NalHeader::parse(nal).type) {
    case 5:
      idr = true;
      parameters();
      sequence = picture = false;
      break;
    case 7:
      sequence = true;
      break;
    case 8:
      picture = true;
      break;
    }
    out.push_back(nal);
  }
  if (!idr && !sequence) {
    out.clear();
    picture = false;
    parameters();
    out.insert(out.end(), in.begin(), in.end());
  }
  return out;
}
void Delta::yuv(ByteView a, ByteView b, unsigned w, unsigned h) {
  if (!w || !h || w > 65536 || h > 65536 || w % 2 || h % 2 ||
      a.size() != size_t(w) * h * 3 / 2 || a.size() != b.size())
    throw runtime_error("invalid YUV420 frame length");
  size_t n = 0, first = 0;
  unsigned peak = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    unsigned d = unsigned(abs(int(a[i]) - int(b[i])));
    peak = max(peak, d);
    if (d && ++n == 1)
      first = i;
  }
  if (peak > 1 || n > a.size() / 1000) {
    size_t ysize = size_t(w) * h;
    unsigned scale = first >= ysize ? 2 : 1;
    auto index = scale == 2 ? (first - ysize) % (ysize / 4) : first;
    throw runtime_error("YUV frame=" + to_string(frames) + " first_mb=(" +
                        to_string(index % (w / scale) * scale / 16) + "," +
                        to_string(index / (w / scale) * scale / 16) +
                        ") max_abs=" + to_string(peak) +
                        " changed=" + to_string(n) + "/" + to_string(a.size()) +
                        " limit=1 exact>=999/1000");
  }
  ++frames;
  changed += n;
  maxAbs = max(peak, maxAbs);
}
void Delta::pcm(ByteView a, ByteView b, unsigned channels) {
  if (!channels || channels > 2 || a.size() != size_t(channels) * 2048 ||
      a.size() != b.size())
    throw runtime_error("invalid AAC PCM frame length");
  size_t n = 0, pos = 0;
  unsigned peak = 0;
  auto sample = [](ByteView v, size_t i) {
    return int(int16_t(int(v[i]) + 256 * int(v[i + 1])));
  };
  for (size_t i = 0; i < a.size(); i += 2) {
    auto d = unsigned(abs(sample(a, i) - sample(b, i)));
    if (d > peak) {
      peak = d;
      pos = i / 2;
    }
    if (d > 1)
      ++n;
  }
  if (peak > 4 || n > a.size() / 2000)
    throw runtime_error(
        "PCM frame=" + to_string(frames) + " sample=" + to_string(pos) +
        " max_abs=" + to_string(peak) + " outside_one=" + to_string(n) + "/" +
        to_string(a.size() / 2) + " limit=4 within_one>=999/1000");
  ++frames;
  changed += n;
  maxAbs = max(peak, maxAbs);
}
} // namespace checks
