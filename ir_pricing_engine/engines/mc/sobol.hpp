#pragma once
#include "core/math/random.hpp"

namespace ficc {

inline double inverse_normal(double p) {
  // Acklam's rational approximation.
  static const double a[] = {-3.969683028665376e+01, 2.209460984245205e+02,
      -2.759285104469687e+02, 1.383577518672690e+02, -3.066479806614716e+01,
      2.506628277459239e+00};
  static const double b[] = {-5.447609879822406e+01, 1.615858368580409e+02,
      -1.556989798598866e+02, 6.680131188771972e+01, -1.328068155288572e+01};
  static const double c[] = {-7.784894002430293e-03, -3.223964580411365e-01,
      -2.400758277161838e+00, -2.549732539343734e+00, 4.374664141464968e+00,
      2.938163982698783e+00};
  static const double d[] = {7.784695709041462e-03, 3.224671290700398e-01,
      2.445134137142996e+00, 3.754408661907416e+00};
  p = std::clamp(p, 1e-12, 1 - 1e-12);
  if (p < 0.02425) {
    double q = std::sqrt(-2 * std::log(p));
    return (((((c[0]*q+c[1])*q+c[2])*q+c[3])*q+c[4])*q+c[5]) /
           ((((d[0]*q+d[1])*q+d[2])*q+d[3])*q+1);
  }
  if (p > 1 - 0.02425) return -inverse_normal(1 - p);
  double q = p - 0.5, r = q * q;
  return (((((a[0]*r+a[1])*r+a[2])*r+a[3])*r+a[4])*r+a[5])*q /
         (((((b[0]*r+b[1])*r+b[2])*r+b[3])*r+b[4])*r+1);
}

class Sobol {
 public:
  explicit Sobol(int dimensions) : dir(dimensions) {
    for (int k = 0; k < 32; ++k) dir[0][k] = uint32_t(1) << (31 - k);
    int dim = 1;
    for (int degree = 1; dim < dimensions; ++degree) {
      // Enumerate primitive polynomials x^degree + ... + 1 over GF(2).
      for (uint32_t middle = 0; middle < (uint32_t(1) << (degree - 1)) && dim < dimensions; ++middle) {
        uint32_t poly = (uint32_t(1) << degree) | (middle << 1) | 1;
        if (!primitive(poly, degree)) continue;
        std::array<uint32_t, 32> m{};
        for (int k = 0; k < 32; ++k) {
          if (k < degree) {
            // Distinct odd initial direction numbers reduce dependence between dimensions.
            RNG init(uint64_t(dim) * 1009 + uint64_t(k) * 9176 + 17);
            uint32_t mask = (uint32_t(1) << k) - 1;
            m[k] = k == 0 ? 1 : ((uint32_t(init.next()) & mask) << 1) | 1;
          } else {
            uint32_t v = (m[k - degree] << degree) ^ m[k - degree];
            for (int j = 1; j < degree; ++j) {
              if ((poly >> (degree - j)) & 1)
                v ^= m[k - j] << j;
            }
            m[k] = v;
          }
          dir[dim][k] = m[k] << (31 - k);
        }
        ++dim;
      }
    }
  }

  double uniform(uint32_t index, int dim, uint32_t shift) const {
    uint32_t gray = index ^ (index >> 1);
    uint32_t x = 0;
    for (int k = 0; gray; ++k, gray >>= 1)
      if (gray & 1) x ^= dir[dim][k];
    x ^= shift;
    return (double(x) + 0.5) / 4294967296.0;
  }

 private:
  std::vector<std::array<uint32_t, 32>> dir;

  static bool primitive(uint32_t poly, int degree) {
    // Polynomial recurrence state; check the period of the linear recurrence.
    uint32_t state = 1;
    uint32_t period = (uint32_t(1) << degree) - 1;
    for (uint32_t i = 0; i < period; ++i) {
      uint32_t feedback = (state >> (degree - 1)) & 1;
      state = (state << 1) & period;
      if (feedback) state ^= poly & period;
      if (state == 1) return i + 1 == period;
      if (state == 0) return false;
    }
    return false;
  }
};

}  // namespace ficc
