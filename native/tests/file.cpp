#include "check.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>
#include <ye/file.hpp>
using namespace ye;
namespace fs = std::filesystem;
int main() {
  auto dir = fs::temp_directory_path() /
             ("ye-files-" +
              std::to_string(
                  std::chrono::steady_clock::now().time_since_epoch().count()));
  CHECK(fs::create_directory(dir));
  auto target = dir / fs::path(u8"演示 副本.mp4");
  Bytes first(16 * 1024 * 1024 + 33, 101), second(400, 255);
  {
    OutputTransaction partial(target);
    partial.write(second);
    CHECK(!fs::exists(target));
  }
  CHECK(fs::is_empty(dir));
  {
    OutputTransaction a(target), b(target);
    a.write(first);
    b.write(second);
    b.commit();
    rejects([&] { a.commit(); });
    rejects([&] { b.commit(); });
    rejects([&] { b.write(second); });
    rejects([&] { OutputTransaction c(target); });
  }
  {
    auto file = Input(target);
    auto copy = file;
    file = Input(first);
    CHECK(std::ranges::equal(copy.bytes(), second));
    CHECK(std::ranges::equal(file.bytes(), first));
  }
  CHECK(fs::remove(target));
  {
    OutputTransaction a(target), b(target);
    std::atomic<int> successes = 0;
    auto publish = [&](OutputTransaction &tx) {
      try {
        tx.commit();
        successes++;
      } catch (const std::system_error &) {
      }
    };
    a.write(first);
    b.write(second);
    std::thread worker(publish, std::ref(a));
    publish(b);
    worker.join();
    CHECK(successes == 1);
    Input result(target);
    CHECK(std::ranges::equal(result.bytes(), first) ||
          std::ranges::equal(result.bytes(), second));
  }
  CHECK(fs::remove(target));
  CHECK(fs::is_empty(dir));
  rejects([&] { Input file(dir); });
  rejects([&] { Input file(target); });
  rejects([&] { OutputTransaction out(dir / "absent" / "out"); });
  std::ofstream(target).close();
  rejects([&] { Input file(target); });
  CHECK(fs::remove(target));
  CHECK(fs::remove(dir));
}
