#pragma once
#include "instruments/registry.hpp"

namespace ficc {

// Linear control variates built from discounted zero bonds, whose expectations
// are known from the initial curves.
struct ControlTerm {
  int payment;
  int curve;       // cash-flow column; -1 = USD
  int discount;
  int time;
  double coefficient;
};

struct Control {
  std::vector<ControlTerm> terms;
  bool exact = false;
  double expected = 0;
};

inline Control make_control(const Trade& t, const Market& m) {
  Control c;
  int n = steps_of(t.maturity);
  int b = m.base;
  auto add = [&](int payment, int curve, int discount, int time, double coefficient) {
    if (coefficient == 0) return;
    c.terms.push_back({payment, curve, discount, time, coefficient});
    double e = curve < 0
        ? m.foreign_spot(curve == -2) * m.foreign_curve(curve == -2).df(time * TAU)
        : m.curves[discount].df(time * TAU);
    c.expected += coefficient * e;
  };
  double sign = t.direction;
  double no = t.notional;
  int fc = t.eur ? -2 : -1;

  auto floating = [&](int k, double coefficient) {
    // coefficient * tau * L_k * D(k+1) = coefficient * (D(k) - D(k+1))
    add(k + 1, b, b, k, coefficient);
    add(k + 1, b, b, k + 1, -coefficient);
  };

  if (t.type == "IRS") {
    c.exact = t.projection == b;
    for (int k = 0; k < n; ++k) {
      double basis = c.exact ? 0 : m.curves[t.projection].forward(k) - m.curves[b].forward(k);
      add(k + 1, b, b, k + 1, sign * no * TAU * (t.fixed - t.spread - basis));
      floating(k, -sign * no);
    }
  } else if (t.type == "CRS") {
    c.exact = t.projection == b;
    double un = no / t.fx_initial;
    for (int k = 0; k < n; ++k) {
      double basis = c.exact ? 0 : m.curves[t.projection].forward(k) - m.curves[b].forward(k);
      double krw = no * TAU * (t.spread + basis);
      double usd = un * TAU * (m.foreign_projection(t.eur).forward(k) + m.basis_at(k, t.eur) + t.foreign_spread);
      if (k == n - 1) { krw += no; usd += un; }
      floating(k, sign * no);
      add(k + 1, b, b, k + 1, sign * krw);
      add(k + 1, fc, b, k + 1, -sign * usd);
    }
  } else if (t.type == "FX_FORWARD") {
    c.exact = true;
    double un = no / t.fx_initial;
    add(n, fc, b, n, sign * un);
    add(n, b, b, n, -sign * un * t.fixed);
  } else if (t.type == "BOND") {
    c.exact = true;
    for (int k = 1; k <= n; ++k)
      add(k, t.rating, t.rating, k, sign * no * (TAU * t.fixed + (k == n ? 1 : 0)));
  } else if (t.type == "OIS") {
    int o = OIS::index(t, m);
    c.exact = o == b;
    int start = 0;
    for (int k = 0; k < n; ++k) {
      if ((k + 1) % 4 == 0 || k + 1 == n) {
        int end = k + 1;
        add(end, b, b, end, sign * no * (t.fixed * TAU * (end - start) + 1));
        add(end, b, b, start, -sign * no);
        start = end;
      }
    }
  } else if (t.type == "RANGE_ACCRUAL" || t.type == "CAPPED_FLOATER" || t.type == "AUTOCALL") {
    const auto* bond = dynamic_cast<const StructuredBond*>(&registry().get(t.type));
    for (int k = 0; k < n; ++k) {
      double coupon = bond ? bond->coupon(t, m.curves[t.projection].forward(k)) : t.fixed;
      double amount = no * TAU * coupon + (k == n - 1 ? no : 0);
      add(k + 1, t.rating, t.rating, k + 1, sign * amount);
    }
  } else if (t.type == "SWAPTION") {
    int e = steps_of(t.expiry);
    add(e, b, b, e, sign * no);
  }
  return c;
}

inline double control_value(const Control& c, const Path& p) {
  double v = 0;
  for (const auto& term : c.terms) {
    double d = p.defl(term.discount, term.time);
    if (term.curve == -1) d *= p.fx[term.time];
    if (term.curve == -2) d *= p.fx_eur[term.time];
    v += term.coefficient * d;
  }
  return v;
}

}  // namespace ficc
