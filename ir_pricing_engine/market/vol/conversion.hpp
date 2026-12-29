#pragma once
#include "engines/analytic/black.hpp"

namespace ficc {

inline double normal_pdf(double x) {
  return std::exp(-0.5 * x * x) / std::sqrt(2 * PI);
}

inline double bachelier(double f, double k, double vol, double t, bool call) {
  double intrinsic = call ? std::max(f - k, 0.0) : std::max(k - f, 0.0);
  if (t <= 0 || vol <= 0) return intrinsic;
  double sd = vol * std::sqrt(t);
  double d = (f - k) / sd;
  return call ? (f - k) * normcdf(d) + sd * normal_pdf(d)
              : (k - f) * normcdf(-d) + sd * normal_pdf(d);
}

inline double implied_normal(double price, double f, double k, double t, bool call) {
  if (t <= 0) return 0;
  double lo = 0, hi = 1;
  for (int i = 0; i < 80; ++i) {
    double mid = 0.5 * (lo + hi);
    if (bachelier(f, k, mid, t, call) < price) lo = mid;
    else hi = mid;
  }
  return 0.5 * (lo + hi);
}

inline double implied_black(double price, double f, double k, double t, bool call) {
  if (t <= 0) return 0;
  double lo = 0, hi = 5;
  for (int i = 0; i < 80; ++i) {
    double mid = 0.5 * (lo + hi);
    if (black(f, k, mid, t, call) < price) lo = mid;
    else hi = mid;
  }
  return 0.5 * (lo + hi);
}

}  // namespace ficc
