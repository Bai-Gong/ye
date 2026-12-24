#include <algorithm>
#include <charconv>
#include <cmath>
#include <csignal>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>
#include <ye/convert.hpp>
namespace {
using namespace ye;
using Path = std::filesystem::path;
using Args = std::vector<Path>;
constexpr auto usage = R"(ye — 百工·冶命令行
  ye probe FILE
  ye remux IN OUT
  ye convert IN OUT [--size 320x240] [--vb 800] [--audio copy|aac:128] [--no-video]
  ye export-wav IN OUT [--format u8|s16|s24|s32|f32] [--stream INDEX]
  ye --help
  ye --version

probe 显示媒体和轨道参数。remux 将 H.264 和 AAC 重封装到 MP4。
convert 输出 H.264 Baseline 和 AAC，码率单位为 kbps，默认直通 AAC。
WAV 转 M4A 使用 --no-video --audio aac:128。export-wav 默认输出 16 位 PCM。
文件名以短横线开头时，可在文件名前加 --。输出文件必须尚未存在。
)";
std::atomic_bool stopped = false;
static_assert(std::atomic_bool::is_always_lock_free);
void interrupt(int) { stopped.store(true, std::memory_order_relaxed); }
std::string utf8(const Path &path) {
  auto s = path.u8string();
  return {reinterpret_cast<const char *>(s.data()), s.size()};
}
struct UsageError : std::invalid_argument {
  using std::invalid_argument::invalid_argument;
};
unsigned number(std::string_view value, const std::string &option,
                unsigned minimum, unsigned maximum = UINT32_MAX) {
  unsigned n = 0;
  auto end = value.data() + value.size();
  auto result = std::from_chars(value.data(), end, n);
  if (result.ec != std::errc{} || result.ptr != end || n < minimum ||
      n > maximum)
    throw UsageError(option + " 数值超出范围或格式错误");
  return n;
}
Size parseSize(std::string_view value) {
  auto x = value.find('x');
  if (x == value.npos)
    throw UsageError("--size 需要宽x高");
  auto w = number(value.substr(0, x), "--size", 1),
       h = number(value.substr(x + 1), "--size", 1);
  if (w % 2 || h % 2)
    throw UsageError("--size 宽高必须为正偶数");
  return {w, h};
}
Pcm pcm(std::string_view format) {
  if (format == "u8")
    return Pcm::U8;
  if (format == "s16")
    return Pcm::S16;
  if (format == "s24")
    return Pcm::S24;
  if (format == "s32")
    return Pcm::S32;
  if (format == "f32")
    return Pcm::F32;
  throw UsageError("--format 仅支持 u8、s16、s24、s32、f32");
}
struct Parsed {
  std::string command;
  Args files;
  ConvertOptions options{};
  Pcm format = Pcm::S16;
  StreamIndex stream{};
};
Parsed parse(const Args &args) {
  if (args.empty())
    throw UsageError("缺少子命令");
  Parsed p;
  p.command = utf8(args.front());
  bool convert = p.command == "convert", wave = p.command == "export-wav";
  if (!convert && !wave && p.command != "probe" && p.command != "remux")
    throw UsageError("未知命令 " + p.command);
  bool pathsOnly = false;
  std::set<std::string> seen;
  for (size_t i = 1; i < args.size(); i++) {
    auto token = utf8(args[i]);
    if (pathsOnly || !token.starts_with('-')) {
      p.files.push_back(args[i]);
      continue;
    }
    if (token == "--") {
      pathsOnly = true;
      continue;
    }
    if (!seen.insert(token).second)
      throw UsageError(token + " 只能出现一次");
    auto value = [&] {
      if (++i >= args.size())
        throw UsageError(token + " 缺少参数");
      return utf8(args[i]);
    };
    if (convert && token == "--size")
      p.options.size = parseSize(value());
    else if (convert && token == "--vb")
      p.options.bitrate = number(value(), token, 1, 4000000) * 1000;
    else if (convert && token == "--no-video")
      p.options.video = false;
    else if (convert && token == "--audio") {
      auto audio = value();
      if (audio.starts_with("aac:"))
        p.options.audio = {AudioMode::Aac,
                           number(audio.substr(4), token, 1, 4000000)};
      else if (audio != "copy")
        throw UsageError("--audio 需要 copy 或 aac:kbps");
    } else if (wave && token == "--format")
      p.format = pcm(value());
    else if (wave && token == "--stream")
      p.stream = number(value(), token, 0);
    else
      throw UsageError("未知选项 " + token);
  }
  if (p.files.size() != (p.command == "probe" ? 1 : 2))
    throw UsageError(p.command + " 文件参数数量错误");
  if (!p.options.video) {
    p.options.size.reset();
    p.options.bitrate.reset();
  }
  return p;
}
std::string codec(const Stream &s) {
  switch (s.codec) {
  case Codec::H264:
    return "h264";
  case Codec::Aac:
    return "aac";
  case Codec::Mp3:
    return "mp3";
  case Codec::Flac:
    return "flac";
  case Codec::Pcm:
    return "pcm";
  default:
    return s.name;
  }
}
void probe(const MediaHeader &h, const Path &file) {
  std::cout << utf8(file) << ": " << (h.format == "fmp4" ? "mp4" : h.format)
            << ", " << h.streams.size() << " 路流\n";
  for (auto &s : h.streams) {
    auto video = s.kind == TrackKind::Video, audio = s.kind == TrackKind::Audio;
    auto time = s.duration;
    auto seconds = time.seconds();
    std::cout << "流 #" << s.index << " ["
              << (video   ? "视频"
                  : audio ? "音频"
                          : "其他")
              << "] codec=" << codec(s) << " 时基=" << time.base.num() << "/"
              << time.base.den() << " 时长=" << std::fixed
              << std::setprecision(3) << seconds << "s (" << time.ticks
              << " tick) 样例数=" << s.frames;
    if (video) {
      if (seconds > 0)
        std::cout << " 帧率≈" << double(s.frames) / seconds
                  << "（样例数÷时长近似，VFR 文件有偏差）";
      std::cout << " 尺寸=" << s.width << "x" << s.height;
    } else if (audio)
      std::cout << " 声道=" << s.channels << " 采样率=" << s.rate << "Hz";
    if (seconds > 0)
      std::cout << " 码率=" << std::setprecision(0)
                << std::round(double(s.bytes) * 8 / seconds) << "bps";
    std::cout << '\n';
  }
}
void execute(const Parsed &p) {
  Media input(p.files[0]);
  if (p.command == "probe") {
    probe(input.header(), p.files[0]);
    return;
  }
  OutputTransaction output(p.files[1]);
  Job job{&stopped};
  auto write = [&](ByteView bytes) {
    job.check();
    output.write(bytes);
  };
  std::ostringstream result;
  result << utf8(p.files.front()) << " → " << utf8(p.files.back()) << ": ";
  if (p.command == "remux") {
    if (!input.movie())
      throw std::invalid_argument("重封装需要 MP4 或 MOV");
    remuxMp4(input.bytes(), write);
    size_t count = 0;
    for (auto &t : input.movie()->tracks)
      count += t.samples.size();
    result << "MP4, " << input.header().streams.size() << " 路流, " << count
           << " 样例直通（不转码）";
  } else if (p.command == "export-wav") {
    auto s = exportWave(input, write, p.format, p.stream, job);
    result << "WAV, " << s.rate << "Hz, " << s.channels << " channels, "
           << s.frames << " samples/channel";
  } else {
    int64_t last = -1000000;
    job.progress = [&](int64_t t, int64_t total) {
      if (t - last >= 1000000 || t == total) {
        last = t;
        std::cerr << "ye: 转码进度 " << t << "/" << total << " µs\n";
      }
    };
    const auto &o = p.options;
    auto s = convertMedia(input, write, o, job);
    result << "MP4, " << s.streams << " 路流, 视频 " << s.videoFrames
           << " 帧重编码";
    if (o.video) {
      result << "（H.264";
      if (o.size)
        result << " " << o.size->width << "x" << o.size->height;
      if (o.bitrate)
        result << "，码率封顶 " << *o.bitrate / 1000 << "kbps";
      result << "）";
    } else
      result << "，视频剥除";
    result << ", 音频 " << s.audioFrames << " 包";
    if (o.audio.mode == AudioMode::Copy)
      result << "直通";
    else
      result << "AAC-LC 重编码（目标 " << o.audio.kbps << "kbps）";
  }
  job.check();
  output.commit();
  std::cout << result.str() << '\n';
}
template <typename Char> int run(int argc, Char **argv) {
  std::signal(SIGINT, interrupt);
  std::signal(SIGTERM, interrupt);
  Parsed parsed;
  try {
    Args args(argv + 1, argv + argc);
    if (!args.empty()) {
      if (args[0] == "--help" || args[0] == "-h") {
        std::cout << usage;
        return 0;
      }
      if (args[0] == "--version" || args[0] == "-V") {
        std::cout << "ye " << version << '\n';
        return 0;
      }
    }
    parsed = parse(args);
    execute(parsed);
    return 0;
  } catch (const UsageError &e) {
    std::cerr << "ye: " << e.what() << "\n\n" << usage;
    return 2;
  } catch (const std::exception &e) {
    std::cerr << "ye: ";
    for (auto &path : parsed.files)
      std::cerr << utf8(path) << " ";
    std::cerr << e.what() << '\n';
    return 1;
  }
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t **argv) { return run(argc, argv); }
#else
int main(int argc, char **argv) { return run(argc, argv); }
#endif
