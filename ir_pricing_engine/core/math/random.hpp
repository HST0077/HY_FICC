#pragma once
#include "core/types/types.hpp"

namespace ficc {
struct RNG {
  uint64_t state;
  explicit RNG(uint64_t seed) : state(seed) {}
  uint64_t next() {
    uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
  }
  double uniform() { return (double(next() >> 11) + 0.5) * (1.0 / 9007199254740992.0); }
  void normals(double& a, double& b) {
    double u = uniform(), v = uniform();
    double r = std::sqrt(-2 * std::log(u));
    a = r * std::cos(2 * PI * v);
    b = r * std::sin(2 * PI * v);
  }
};

} // namespace ficc
