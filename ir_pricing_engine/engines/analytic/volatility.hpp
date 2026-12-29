#pragma once
#include "model.hpp"
#include "market/vol/conversion.hpp"

namespace ficc {

inline std::pair<int, double> interpolation(const Vec& x, double v) {
  if (x.size() == 1 || v <= x.front()) return {0, 0};
  if (v >= x.back()) return {int(x.size()) - 1, 0};
  int j = int(std::upper_bound(x.begin(), x.end(), v) - x.begin()) - 1;
  return {j, (v - x[j]) / (x[j + 1] - x[j])};
}

inline double cap_quote(const Market& m, double expiry, double strike) {
  auto [i, a] = interpolation(m.cap_expiries, expiry);
  auto [j, b] = interpolation(m.cap_strikes, strike);
  int i1 = std::min(i + 1, int(m.cap_expiries.size()) - 1);
  int j1 = std::min(j + 1, int(m.cap_strikes.size()) - 1);
  return (1 - a) * ((1 - b) * m.cap_vols[i][j] + b * m.cap_vols[i][j1]) +
         a * ((1 - b) * m.cap_vols[i1][j] + b * m.cap_vols[i1][j1]);
}

}  // namespace ficc
