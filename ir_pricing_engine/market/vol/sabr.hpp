#pragma once
#include "core/math/linear_algebra.hpp"
#include "market/curves/curve.hpp"

namespace ficc {
struct Sabr {
  double alpha = 0.04, beta = 0.5, rho = -0.2, nu = 0.3;

  double vol(double f, double k, double t) const {
    require(f > 0 && k > 0, "SABR 계산에는 양수 선도금리와 행사가가 필요합니다.");
    double fk = f * k;
    double logfk = std::log(f / k);
    double p = std::pow(fk, (1 - beta) / 2);
    double z = nu / alpha * p * logfk;
    double ratio = 1;
    if (std::abs(z) < 1e-5) {
      ratio = 1 - 0.5 * rho * z + (2 - 3 * rho * rho) * z * z / 12;
    } else {
      double x = std::log((std::sqrt(1 - 2 * rho * z + z * z) + z - rho) / (1 - rho));
      ratio = z / x;
    }
    double denom = p * (1 + (1 - beta) * (1 - beta) / 24 * logfk * logfk +
                        std::pow(1 - beta, 4) / 1920 * std::pow(logfk, 4));
    double corr = 1 + t * ((1 - beta) * (1 - beta) / 24 * alpha * alpha / (p * p) +
                           0.25 * rho * beta * nu * alpha / p +
                           (2 - 3 * rho * rho) / 24 * nu * nu);
    return alpha / denom * ratio * corr;
  }
};

struct Smile {
  double expiry = 1, tenor = 1;
  Vec offsets, vols;  // offsets in decimal rate
  bool normal = false;
};


} // namespace ficc
