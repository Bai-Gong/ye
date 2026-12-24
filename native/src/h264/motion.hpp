#pragma once
#include "picture.hpp"
namespace ye::avc {
// Quarter-luma motion units correspond to eighth-chroma samples in 4:2:0.
void interpolate(const Picture &, unsigned plane, int x, int y, Mv, int w,
                 int h, uint8_t *out, int stride);
void compensate(Picture &, unsigned index, const Mb &, const Slice &,
                const Lists &);
int distanceScale(int64_t poc, const Reference &past, const Reference &future);
Mv predictor(const Neighbors &, unsigned list, int reference);
Mv skipVector(const Neighbors &);
} // namespace ye::avc
