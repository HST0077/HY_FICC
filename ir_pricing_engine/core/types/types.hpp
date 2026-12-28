#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <set>
#include "core/types/json.hpp"

namespace ficc {
using Vec = std::vector<double>;
using Mat = std::vector<Vec>;
constexpr double TAU = 0.25;
constexpr int FACTORS = 3;
constexpr int MAX_STEPS = 80;  // 20 years
constexpr double PI = 3.14159265358979323846;

inline void require(bool ok, const std::string& msg) {
  if (!ok) throw std::runtime_error(msg);
}
inline double normcdf(double x) { return 0.5 * std::erfc(-x / std::sqrt(2.0)); }

// Forward-mode dual number for future automatic differentiation.
template <class T = double>
struct Dual {
  T value{};
  T derivative{};
  Dual() = default;
  Dual(T v, T d = T{}) : value(v), derivative(d) {}
};
template <class T>
Dual<T> operator+(Dual<T> a, Dual<T> b) { return {a.value+b.value, a.derivative+b.derivative}; }
template <class T>
Dual<T> operator-(Dual<T> a, Dual<T> b) { return {a.value-b.value, a.derivative-b.derivative}; }
template <class T>
Dual<T> operator*(Dual<T> a, Dual<T> b) { return {a.value*b.value, a.derivative*b.value+a.value*b.derivative}; }
template <class T>
Dual<T> operator/(Dual<T> a, Dual<T> b) { return {a.value/b.value, (a.derivative*b.value-a.value*b.derivative)/(b.value*b.value)}; }
} // namespace ficc
