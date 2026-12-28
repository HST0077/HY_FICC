#pragma once
#include "instruments/instrument.hpp"

namespace ficc {

// Foreign rates are deterministic. Converted foreign money-market account,
// divided by the domestic numeraire, is a martingale under the domestic measure.
struct HybridFX {
  Vec foreign_deflator;
  double spot = 1;
  double volatility = 0;
  double martingale = 1;

  HybridFX(const Curve& foreign, double fx, double vol, int steps)
      : foreign_deflator(steps + 1, 1), spot(fx), volatility(vol), martingale(fx) {
    for (int k = 0; k < steps; ++k)
      foreign_deflator[k + 1] = foreign_deflator[k] / (1 + TAU * foreign.forward(k));
  }

  double advance(int next, double domestic_deflator, double z) {
    martingale *= std::exp(-0.5 * volatility * volatility * TAU +
                           volatility * std::sqrt(TAU) * z);
    return martingale * foreign_deflator[next] / domestic_deflator;
  }
};

}  // namespace ficc
