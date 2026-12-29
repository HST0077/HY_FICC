#pragma once
#include "market/market_data.hpp"

namespace ficc {

struct Scenario {
  std::string name, kind;
  int index = -1;
  int curve = -1;
  double amount = 0;
  Market market;
};

inline void shift_curve(Curve& c, double x) {
  for (double& z : c.zeros) z += x;
}

// -1 at or below 1Y, +1 at or above 10Y, linear in between.
inline double slope_weight(double t) {
  return std::clamp((t - 1.0) / 9.0, 0.0, 1.0) * 2.0 - 1.0;
}

inline Market slope_market(const Market& market, double amplitude_bp) {
  Market m = market;
  for (auto& c : m.curves)
    for (size_t k = 0; k < c.zeros.size(); ++k)
      c.zeros[k] += amplitude_bp * 0.0001 * slope_weight(c.tenors[k]);
  return m;
}

inline Vec parallel_shocks() {
  return {-200, -150, -100, -50, -25, 25, 50, 100, 150, 200};
}

}  // namespace ficc
