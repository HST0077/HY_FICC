#pragma once
#include "model.hpp"

namespace ficc {

struct HullWhite {
  const Curve& curve;
  double a;
  double sigma;

  HullWhite(const Curve& c, double reversion, double volatility)
      : curve(c), a(reversion), sigma(volatility) {}

  double B(double t, double T) const {
    return (1 - std::exp(-a * (T - t))) / a;
  }
  double variance(double t) const {
    return sigma * sigma * (1 - std::exp(-2 * a * t)) / (2 * a);
  }
  double bond(double t, double T, double x) const {
    if (T <= t) return 1;
    double b = B(t, T);
    return curve.df(T) / curve.df(t) * std::exp(-b * x - 0.5 * b * b * variance(t));
  }
};

inline double hull_white_sigma(const Market& m, const Model& model) {
  if (m.hw_sigma > 0) return m.hw_sigma;
  double sum = 0;
  for (const auto& c : model.cal)
    sum += c.forward * c.sabr.vol(c.forward, c.forward, c.quote.expiry);
  return std::max(0.0001, sum / double(model.cal.size()));
}

}  // namespace ficc
