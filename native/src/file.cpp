#include <algorithm>
#include <atomic>
#include <cerrno>
#include <system_error>
#include <utility>
#include <ye/file.hpp>
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace ye {
namespace fs = std::filesystem;
namespace {
#ifdef _WIN32
using Handle = HANDLE;
const Handle invalid = INVALID_HANDLE_VALUE;
[[noreturn]] void systemError(const char *what) {
  throw std::system_error(int(GetLastError()), std::system_category(), what);
}
bool closeFile(Handle fd) { return CloseHandle(fd) != FALSE; }
unsigned long pid() { return GetCurrentProcessId(); }
#else
using Handle = int;
constexpr Handle invalid = -1;
[[noreturn]] void systemError(const char *what) {
  throw std::system_error(errno, std::generic_category(), what);
}
bool closeFile(Handle fd) { return close(fd) == 0; }
auto pid() { return getpid(); }
#endif
struct File {
  Handle fd = invalid;
  File() = default;
  File(const File &) = delete;
  File &operator=(const File &) = delete;
  void closeChecked() {
    if (fd != invalid && !closeFile(std::exchange(fd, invalid)))
      systemError("close");
  }
  ~File() {
    if (fd != invalid)
      closeFile(fd);
  }
};
} // namespace
Input::Input(Bytes bytes) {
  auto storage = std::make_shared<Bytes>(std::move(bytes));
  data = *storage;
  owner = std::move(storage);
}
Input::Input(const fs::path &path) {
  File file;
#ifdef _WIN32
  file.fd = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file.fd == invalid)
    systemError("open input");
  LARGE_INTEGER length;
  if (!GetFileSizeEx(file.fd, &length))
    systemError("input length");
  if (length.QuadPart <= 0 || uint64_t(length.QuadPart) > SIZE_MAX)
    throw std::invalid_argument("empty or oversized input");
  size_t size = size_t(length.QuadPart);
  File mapping;
  auto handle =
      CreateFileMappingW(file.fd, nullptr, PAGE_READONLY, 0, 0, nullptr);
  if (!handle)
    systemError("create mapping");
  mapping.fd = handle;
  auto address = MapViewOfFile(handle, FILE_MAP_READ, 0, 0, 0);
  if (!address)
    systemError("map input");
  owner = std::shared_ptr<void>(address, [](void *p) { UnmapViewOfFile(p); });
#else
  file.fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (file.fd == invalid)
    systemError("open input");
  struct stat info{};
  if (fstat(file.fd, &info) < 0)
    systemError("input length");
  if (!S_ISREG(info.st_mode) || info.st_size <= 0 ||
      uint64_t(info.st_size) > SIZE_MAX)
    throw std::invalid_argument("not a regular nonempty input file");
  size_t size = size_t(info.st_size);
  auto address = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, file.fd, 0);
  if (address == MAP_FAILED)
    systemError("map input");
  owner = std::shared_ptr<void>(address, [size](void *p) { munmap(p, size); });
#endif
  data = {static_cast<const uint8_t *>(address), size};
}
struct OutputTransaction::Impl {
  fs::path target, temporary;
  File file;
  bool failed = false;
  explicit Impl(const fs::path &out) : target(fs::absolute(out)) {
    if (!out.has_filename())
      throw std::invalid_argument("output filename missing");
    if (fs::exists(fs::symlink_status(target)))
      throw fs::filesystem_error("output exists", out,
                                 std::make_error_code(std::errc::file_exists));
    static std::atomic<uint64_t> next{0};
    for (;;) {
      temporary =
          target.parent_path() /
          (".ye-" + std::to_string(pid()) + "-" +
           std::to_string(next.fetch_add(1, std::memory_order_relaxed)) +
           ".tmp");
      if (temporary == target)
        continue;
#ifdef _WIN32
      file.fd = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (file.fd != invalid)
        break;
      if (GetLastError() != ERROR_FILE_EXISTS &&
          GetLastError() != ERROR_ALREADY_EXISTS)
        systemError("create output");
#else
      file.fd = open(temporary.c_str(), O_CREAT | O_WRONLY | O_EXCL | O_CLOEXEC,
                     0600);
      if (file.fd != invalid)
        break;
      if (errno != EEXIST)
        systemError("create output");
#endif
    }
  }
  ~Impl() {
    if (file.fd != invalid)
      closeFile(std::exchange(file.fd, invalid));
    if (!temporary.empty()) {
      std::error_code ec;
      fs::remove(temporary, ec);
    }
  }
  Handle writable() const {
    if (failed || file.fd == invalid)
      throw std::logic_error("output transaction closed");
    return file.fd;
  }
};
OutputTransaction::OutputTransaction(const fs::path &target)
    : impl(std::make_unique<Impl>(target)) {}
OutputTransaction::~OutputTransaction() = default;
void OutputTransaction::write(ByteView chunk) {
  auto fd = impl->writable();
  impl->failed = true;
  while (!chunk.empty()) {
    auto n = std::min<size_t>(chunk.size(), 16u * 1024 * 1024);
#ifdef _WIN32
    DWORD written = 0;
    if (!WriteFile(fd, chunk.data(), DWORD(n), &written, nullptr))
      systemError("write output");
#else
    auto written = ::write(fd, chunk.data(), n);
    if (written < 0 && errno == EINTR)
      continue;
    if (written < 0)
      systemError("write output");
#endif
    if (!written)
      throw std::runtime_error("empty output write");
    chunk = chunk.subspan(size_t(written));
  }
  impl->failed = false;
}
void OutputTransaction::commit() {
  auto fd = impl->writable();
  impl->failed = true;
#ifdef _WIN32
  if (!FlushFileBuffers(fd))
    systemError("sync output");
#else
  if (fsync(fd) < 0)
    systemError("sync output");
#endif
  impl->file.closeChecked();
#ifdef _WIN32
  if (!MoveFileExW(impl->temporary.c_str(), impl->target.c_str(),
                   MOVEFILE_WRITE_THROUGH))
    systemError("publish output");
  impl->temporary.clear();
#elif defined(__APPLE__)
  if (renamex_np(impl->temporary.c_str(), impl->target.c_str(), RENAME_EXCL) !=
      0)
    systemError("publish output");
  impl->temporary.clear();
#else
  fs::create_hard_link(impl->temporary, impl->target);
#endif
}
} // namespace ye
