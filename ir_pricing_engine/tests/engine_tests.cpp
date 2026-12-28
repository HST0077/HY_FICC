#include <cassert>
#include <iostream>
#include "risk/analysis.hpp"

using namespace ficc;

static void check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
  }
}

int main() {
  Curve c{{1, 2, 5}, {0.03, 0.03, 0.03}};
  check(std::abs(c.df(2) - std::exp(-0.06)) < 1e-12, "flat curve discount factor");
  check(std::abs(c.df(0) - 1) < 1e-12, "discount factor at valuation date");

  Dual<double> x(0.03, 1.0);
  auto y = x * x + x;
  check(std::abs(y.derivative - 1.06) < 1e-12, "dual-number derivative");

  check(Date::parse("2024-01-31").add_months(1).str() == "2024-02-29", "leap-day date");

  double f = 0.032, k = 0.030, t = 2, v = 0.25;
  double call = black(f, k, v, t, true), put = black(f, k, v, t, false);
  check(std::abs((call - put) - (f - k)) < 1e-12, "Black put-call parity");
  double normal = implied_normal(call, f, k, t, true);
  check(std::abs(bachelier(f, k, normal, t, true) - call) < 1e-10, "normal volatility conversion");
  check(std::abs(implied_black(call, f, k, t, true) - v) < 1e-8, "Black volatility conversion");

  Sobol sobol(8);
  for (int d = 0; d < 8; ++d) {
    std::set<int> buckets;
    for (uint32_t i = 0; i < 16; ++i)
      buckets.insert(int(sobol.uniform(i, d, 0) * 16));
    check(buckets.size() == 16, "Sobol one-dimensional stratification");
  }

  HullWhite hw(c, 0.03, 0.008);
  HullWhiteTree tree(hw, 20);
  check(std::abs(tree.zero_bond(20) - c.df(5)) < 0.001, "Hull-White tree reprices zero bond");

  check(registry().items.size() == 15, "instrument registry");
  std::cout << "All C++ engine tests passed.\n";
  return 0;
}
