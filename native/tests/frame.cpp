#include "check.hpp"
#include <ye/frame.hpp>
using namespace ye;
int main() {
  auto nv = layout(Pixel::Nv12, 5, 3, 1);
  CHECK(nv.bytes == 27 && nv.planes[1].offset == 15 &&
        nv.planes[1].stride == 6);
  auto alpha = layout(Pixel::Yuva420p, 5, 3, 1);
  CHECK(alpha.bytes == 42 && alpha.planes[3].rows == 3);
  CHECK(layout(Pixel::Yuv420p10Le, 5, 3, 1).bytes == 54);
  CHECK(layout(Pixel::Rgb24, 5, 3).bytes == 192);
  for (unsigned i = 0; i <= unsigned(Pixel::Bgra8); ++i) {
    auto l = layout(Pixel(i), 641, 479);
    size_t size = 0;
    for (unsigned p = 0; p < l.count; ++p) {
      CHECK(l.planes[p].stride % 64 == 0 && l.planes[p].offset == size);
      size += l.planes[p].size;
    }
    CHECK(size == l.bytes);
  }
  rejects([] { layout(Pixel::Gray8, 0, 1); });
  rejects([] { layout(Pixel::Gray8, 1, 2, 3); });
  rejects([] { layout(Pixel::Rgba8, UINT32_MAX, UINT32_MAX); });
  rejects([] { bufferBytes(Sample::F32, 2, SIZE_MAX); });
  CHECK(planar(Sample::I16P) && !planar(Sample::I16));
  CHECK(bufferBytes(Sample::F64P, 2, 7) == 112);
}
