#include "common.hpp"
#include <complex>
#include <numbers>
namespace ye::aac {
namespace {
using Complex = std::complex<double>;
constexpr double pi = std::numbers::pi;
double bessel(double x) {
  double sum = 1, term = 1;
  for (int k = 1; k < 128; k++) {
    term *= x * x / (4 * k * k);
    sum += term;
    if (term < 1e-16 * sum)
      break;
  }
  return sum;
}
// DCT-IV as a pre/post rotated 2N-point FFT. Tables are shared by all streams.
template <unsigned N> struct Transform {
  std::array<double, N> sine{}, kbd{};
  std::array<Complex, N> roots{}, post{};
  std::array<unsigned, 2 * N> reversed{};
  Transform() {
    double sum = 0;
    for (unsigned i = 0; i < N; i++) {
      sine[i] = std::sin(pi * (i + .5) / (2 * N));
      auto t = 2. * i / N - 1;
      sum += bessel(pi * (N == 128 ? 6 : 4) * std::sqrt(1 - t * t));
      kbd[i] = sum;
      roots[i] = std::polar(1., -pi * i / N);
      post[i] = std::polar(1., -pi * (i + .5) / (2 * N));
    }
    for (auto &k : kbd)
      k = std::sqrt(k / (sum + 1));
    for (unsigned i = 1; i < 2 * N; i++)
      reversed[i] = (reversed[i >> 1] >> 1) + ((i & 1) * N);
  }
  double window(unsigned i, bool shape) const {
    return shape ? kbd[i] : sine[i];
  }
  std::array<double, N> dct(const double *in) const {
    std::array<Complex, 2 * N> v{};
    const auto shift = std::polar(1., pi / (4 * N));
    for (unsigned i = 0; i < N; i++)
      v[reversed[i]] = in[i] * (post[i] * shift);
    for (unsigned half = 1; half <= N; half *= 2) {
      for (unsigned base = 0; base < 2 * N; base += 2 * half) {
        for (unsigned j = 0; j < half; j++) {
          auto a = v[base + j], b = v[base + half + j] * roots[j * (N / half)];
          v[base + j] = a + b;
          v[base + half + j] = a - b;
        }
      }
    }
    std::array<double, N> result;
    for (unsigned i = 0; i < N; i++)
      result[i] = (post[i] * v[i]).real();
    return result;
  }
  std::array<double, 2 * N> inverse(const double *in) const {
    auto v = dct(in);
    std::array<double, 2 * N> result;
    // Unfold the antisymmetric extension and undo the PCM input scale.
    for (unsigned i = 0; i < N; i++) {
      double x = v[i] * (2. / (N * 65536.));
      result[3 * N / 2 - 1 - i] = -x;
      if (i < N / 2)
        result[3 * N / 2 + i] = -x;
      else
        result[i - N / 2] = x;
    }
    return result;
  }
};
const Transform<1024> longWin;
const Transform<128> shortWin;
} // namespace
Spectrum analyze(const Spectrum &prev, const Spectrum &now) {
  Spectrum folded;
  for (unsigned i = 0; i < 512; i++) {
    folded[i] = -now[511 - i] * longWin.sine[512 + i] -
                now[512 + i] * longWin.sine[511 - i];
    folded[512 + i] =
        prev[i] * longWin.sine[i] - prev[1023 - i] * longWin.sine[1023 - i];
  }
  return longWin.dct(folded.data());
}
Spectrum synthesize(const Spectrum &coeffs, unsigned seq, bool prev, bool curr,
                    Spectrum &tail) {
  std::array<double, 2048> out{};
  if (seq == 2) {
    for (unsigned w = 0; w < 8; w++) {
      auto samples = shortWin.inverse(coeffs.data() + 128 * w);
      unsigned base = 448 + 128 * w;
      for (unsigned j = 0; j < 128; j++) {
        out[base + j] += samples[j] * shortWin.window(j, w ? curr : prev);
        out[base + 255 - j] += samples[255 - j] * shortWin.window(j, curr);
      }
    }
  } else {
    out = longWin.inverse(coeffs.data());
    auto shape = [](unsigned i, bool shortEdge, bool kbd) {
      if (!shortEdge)
        return longWin.window(i, kbd);
      if (i < 448)
        return 0.;
      if (i >= 576)
        return 1.;
      return shortWin.window(i - 448, kbd);
    };
    for (unsigned i = 0; i < 1024; i++) {
      out[i] *= shape(i, seq == 3, prev);
      out[2047 - i] *= shape(i, seq == 1, curr);
    }
  }
  Spectrum result;
  for (unsigned i = 0; i < 1024; i++) {
    result[i] = out[i] + tail[i];
    tail[i] = out[i + 1024];
  }
  return result;
}
} // namespace ye::aac
