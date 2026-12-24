#include "checks.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <ye/file.hpp>
#include <ye/h264.hpp>
#include <ye/mp4.hpp>
#ifdef _WIN32
#include <process.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif
namespace {
using namespace checks;
using namespace std;
namespace fs = std::filesystem;

string utf8(const fs::path &p) {
  auto s = p.u8string();
  return string(s.begin(), s.end());
}

struct Temp {
  fs::path path;
  Temp() {
    std::random_device rd;
    for (int n = 0; n < 10; n++) {
      auto candidate =
          fs::temp_directory_path() /
          ("ye-reference-" + to_string(rd()) + "-" + to_string(rd()));
      if (fs::create_directory(candidate)) {
        path = candidate;
        return;
      }
    }
    throw runtime_error("cannot create reference directory");
  }
  ~Temp() {
    error_code ec;
    fs::remove_all(path, ec);
  }
  Temp(const Temp &) = delete;
};
bool reference(const fs::path &input, const fs::path &dir, const string &kind) {
  // Pass each argument directly. No shell, no evaluation of manifest recipes.
  vector<fs::path> args{fs::path(u8"" YE_CMAKE),
                        fs::path("-DINPUT=").concat(input.native()),
                        fs::path("-DDIR=").concat(dir.native()),
                        "-DKIND=" + kind,
                        "-P",
                        fs::path(u8"" YE_REFERENCE)};
#ifdef _WIN32
  vector<wstring> quoted;
  for (auto &arg : args)
    quoted.push_back(L"\"" + arg.native() + L"\"");
  vector<const wchar_t *> argv;
  for (auto &s : quoted)
    argv.push_back(s.c_str());
  argv.push_back(nullptr);
  return _wspawnv(_P_WAIT, args[0].c_str(), argv.data()) == 0;
#else
  vector<char *> argv;
  for (auto &s : args)
    argv.push_back(const_cast<char *>(s.c_str()));
  argv.push_back(nullptr);
  pid_t pid{};
  if (posix_spawn(&pid, argv.front(), nullptr, nullptr, argv.data(), environ))
    return false;
  int status = 0;
  while (waitpid(pid, &status, 0) < 0)
    if (errno != EINTR)
      return false;
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}
string profile(const avc::Sps &s) {
  switch (s.profile) {
  case 66:
    return s.constraint(1) ? "Constrained Baseline" : "Baseline";
  case 77:
    return "Main";
  case 100:
    return "High";
  default:
    return "profile_idc " + to_string(s.profile);
  }
}
void properties(const fs::path &path, const avc::Sps &s) {
  ifstream stream(path);
  map<string, string> fields;
  string line;
  while (getline(stream, line)) {
    if (line.ends_with('\r'))
      line.pop_back();
    auto i = line.find('=');
    if (i != string::npos)
      fields[line.substr(0, i)] = line.substr(i + 1);
  }
  auto level = stod(fields["level"]);
  if (fields["profile"] != profile(s) ||
      fields["width"] != to_string(s.width()) ||
      fields["height"] != to_string(s.height()) ||
      !(abs(level - s.level) <= .001 || abs(level * 10 - s.level) <= .001))
    throw runtime_error("SPS differs from ffprobe: " + profile(s) + " level=" +
                        to_string(s.level) + " width=" + to_string(s.width()) +
                        " height=" + to_string(s.height()));
}
void bitstream(avc::Nals a, avc::Nals b) {
  for (auto seq : {&a, &b}) {
    if (seq->empty())
      throw runtime_error("no NAL units");
    auto &tail = seq->back();
    while (!tail.empty() && tail.back() == 0)
      tail = tail.first(tail.size() - 1);
    if (getenv("YE_CONFORMANCE_DEBUG_NALS")) {
      cerr << (seq == &a ? "native" : "reference") << " NALs=" << seq->size()
           << '\n';
      size_t index = 0;
      for (auto nal : *seq)
        cerr << index++ << " type=" << avc::NalHeader::parse(nal).type
             << " len=" << nal.size() << '\n';
    }
  }
  if (a.size() != b.size())
    throw runtime_error("different NAL counts " + to_string(a.size()) + " vs " +
                        to_string(b.size()));
  for (size_t i = 0; i < a.size(); i++)
    if (!ranges::equal(a[i], b[i]))
      throw runtime_error("NAL mismatch at " + to_string(i));
}
Delta video(ByteView data, const fs::path &dir, ByteView ref) {
  auto movie = inspectMp4(data);
  auto track = movie.first(TrackKind::Video);
  if (!track)
    throw runtime_error("no video");
  auto config = avc::Config::parse(track->config);
  auto sps = avc::Sps::parse(config.sequences.at(0));
  if (sps.chroma != 1 || sps.lumaDepth != 8 || sps.chromaDepth != 8)
    throw runtime_error("expected 8-bit 420");
  properties(dir / "stream", sps);
  avc::Nals nals;
  for (auto &sample : track->samples) {
    auto items = avc::splitAvcc(sample.bytes(data), config.lengthSize);
    nals.insert(nals.end(), items.begin(), items.end());
  }
  Input stream(dir / "annexb");
  bitstream(checks::align(nals, config), avc::splitAnnexB(stream.bytes()));
  H264Decoder decoder(track->config);
  Delta delta;
  auto drain = [&] {
    while (auto out = decoder.pull()) {
      auto &img = out->image;
      auto native = img.bytes();
      if (img.width() != sps.width() || img.height() != sps.height() ||
          img.format() != Pixel::Yuv420p || ref.size() < native.size())
        throw runtime_error("unexpected frame format or count at " +
                            to_string(delta.frames));
      delta.yuv(native, ref.first(native.size()), img.width(), img.height());
      ref = ref.subspan(native.size());
    }
  };
  for (auto &sample : track->samples) {
    decoder.push(sample.bytes(data));
    drain();
  }
  decoder.finish();
  drain();
  if (!ref.empty() || !delta.frames)
    throw runtime_error("YUV length mismatch after " + to_string(delta.frames) +
                        " frames");
  return delta;
}
Delta audio(ByteView data, bool mp4, ByteView ref) {
  Delta delta;
  auto compare = [&](const Audio &a) {
    auto bytes = encodePcm(a.samples, Pcm::S16);
    auto n = size_t(2048) * a.channels;
    if (!n || bytes.size() % n || bytes.size() > ref.size())
      throw runtime_error("PCM length mismatch");
    for (size_t i = 0; i < bytes.size(); i += n) {
      delta.pcm(ByteView(bytes).subspan(i, n), ref.first(n), a.channels);
      ref = ref.subspan(n);
    }
  };
  if (mp4) {
    auto movie = inspectMp4(data);
    auto track = movie.first(TrackKind::Audio);
    if (!track)
      throw runtime_error("no audio");
    AacDecoder decoder(AacConfig::parseAsc(track->config));
    for (auto &s : track->samples)
      compare(decoder.decode(s.bytes(data)));
  } else
    compare(decodeAac(data));
  if (!ref.empty() || !delta.frames)
    throw runtime_error("PCM length mismatch after " + to_string(delta.frames) +
                        " frames");
  return delta;
}
struct Report {
  size_t ran = 0, skipped = 0, failed = 0, shaOk = 0;
  void test(const fs::path &cache, const Entry &e) {
    auto file = cache / (e.name + "." + e.container);
    auto archive = cache / "native-failures" / (e.name + ".fail.txt");
    auto label = "[" + e.name + "] ";
    cout << label;
    try {
      if (!fs::exists(file)) {
        ++skipped;
        cout << "SKIP not_fetched\n";
        return;
      }
      Temp tmp;
      bool supported = e.codec == "h264" || e.codec == "aac";
      bool ok = reference(file, tmp.path, supported ? e.codec : "unknown");
      string sha;
      ifstream(tmp.path / "sha") >> sha;
      if (sha == e.sha)
        ++shaOk;
      else
        cout << "WARN sha_mismatch expected=" << e.sha << " actual=" << sha
             << "\n"
             << label;
      if (!ok)
        throw runtime_error("external reference failed");
      if (!supported) {
        ++skipped;
        cout << "SKIP unsupported_codec\n";
        return;
      }
      if (!fs::exists(tmp.path / "reference")) {
        ++skipped;
        cout << "SKIP oracle_missing\n";
        return;
      }
      Input source(file), ref(tmp.path / "reference");
      auto d = e.codec == "h264"
                   ? video(source.bytes(), tmp.path, ref.bytes())
                   : audio(source.bytes(), e.container == "mp4", ref.bytes());
      if (fs::is_regular_file(archive))
        fs::remove(archive);
      cout << "PASS frames=" << d.frames << " max_abs=" << d.maxAbs
           << (e.codec == "h264" ? " changed=" : " outside_one=") << d.changed
           << "\n";
    } catch (const exception &error) {
      ++failed;
      cout << "FAIL " << error.what() << "\n";
      try {
        fs::create_directories(archive.parent_path());
        // Only touch diagnostic files belonging to this test tool.
        if (fs::is_regular_file(archive))
          fs::remove(archive);
        OutputTransaction out(archive);
        auto message = label + error.what() + "\n";
        out.write(ByteView(reinterpret_cast<const uint8_t *>(message.data()),
                           message.size()));
        out.commit();
      } catch (const exception &err) {
        cerr << "archive: " << err.what() << "\n";
      }
    }
    ++ran;
  }
};
int run(vector<fs::path> args) {
  auto root = fs::path(u8"" YE_VECTORS);
  auto manifest = root / "manifest.toml", cache = root / ".cache";
#ifdef _WIN32
  if (auto p = _wgetenv(L"YE_CONFORMANCE_CACHE"))
    cache = p;
#else
  if (auto p = getenv("YE_CONFORMANCE_CACHE"))
    cache = p;
#endif
  string selected = "all";
  for (size_t i = 0; i < args.size(); i += 2) {
    if (i + 1 == args.size())
      throw invalid_argument(
          "expected --manifest PATH / --cache DIR / --set NAME");
    if (args[i] == "--manifest")
      manifest = args[i + 1];
    else if (args[i] == "--cache")
      cache = args[i + 1];
    else if (args[i] == "--set")
      selected = utf8(args[i + 1]);
    else
      throw invalid_argument("invalid option " + utf8(args[i]));
  }
  ifstream stream(manifest);
  if (!stream)
    throw runtime_error("cannot open " + utf8(manifest));
  auto list = Manifest::parse(stream);
  auto match = [&](const Entry &e) {
    return selected == "all" || (!selected.empty() && selected == e.set);
  };
  auto n = count_if(list.vectors.begin(), list.vectors.end(), match);
  cout << "conformance: manifest=" << utf8(manifest) << " set=" << selected
       << " selected=" << n << "/" << list.vectors.size()
       << " cache=" << utf8(cache) << '\n';
  if (!n && selected != "all")
    throw invalid_argument("empty selection: " + selected);
  for (auto &s : list.pending)
    cout << "[" << s << "] PENDING\n";
  Report report;
  for (auto &e : list.vectors)
    if (match(e))
      report.test(fs::absolute(cache), e);
  cout << "CONFORMANCE ran=" << report.ran << " skipped=" << report.skipped
       << " failed=" << report.failed << " sha_ok=" << report.shaOk << '\n'
       << "CONFORMANCE pending=" << list.pending.size()
       << "（待网络清册，不参与断言）\n";
  return report.failed ? 1 : 0;
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t **argv) try {
#else
int main(int argc, char **argv) try {
#endif
  return run({argv + 1, argv + argc});
} catch (const std::exception &e) {
  std::cerr << "ye: " << e.what() << '\n';
  return 2;
}
