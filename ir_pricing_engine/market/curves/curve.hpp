#pragma once
#include "core/types/types.hpp"

namespace ficc {
struct Curve {
  Vec tenors, zeros;
  double zero(double t) const {
    if (t <= tenors.front()) return zeros.front();
    if (t >= tenors.back()) return zeros.back();
    auto it = std::upper_bound(tenors.begin(), tenors.end(), t);
    size_t j = size_t(it - tenors.begin());
    double w = (t - tenors[j - 1]) / (tenors[j] - tenors[j - 1]);
    return zeros[j - 1] + w * (zeros[j] - zeros[j - 1]);
  }
  template <class T>
  static T discount_factor(T zero, double t) {
    using std::exp;
    return exp(zero * (-t));
  }
  double df(double t) const { return t <= 0 ? 1.0 : discount_factor(zero(t), t); }
  double forward(int i) const {
    return (df(i * TAU) / df((i + 1) * TAU) - 1.0) / TAU;
  }
};


} // namespace ficc
