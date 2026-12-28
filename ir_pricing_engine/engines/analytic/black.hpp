#pragma once
#include "core/types/types.hpp"

namespace ficc {
inline double black(double f, double k, double vol, double t, bool payer) {
  if (t <= 0 || vol <= 0) return payer ? std::max(f - k, 0.0) : std::max(k - f, 0.0);
  double sd = vol * std::sqrt(t);
  double d1 = (std::log(f / k) + 0.5 * sd * sd) / sd;
  double d2 = d1 - sd;
  return payer ? f * normcdf(d1) - k * normcdf(d2)
               : k * normcdf(-d2) - f * normcdf(-d1);
}


} // namespace ficc
