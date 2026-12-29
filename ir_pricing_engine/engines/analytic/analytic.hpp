#pragma once
#include "engines/analytic/volatility.hpp"
#include "engines/tree_fdm/hull_white_tree.hpp"

namespace ficc {

inline bool analytic_supported(const Trade& t) {
  static const std::set<std::string> supported = {
      "IRS", "CRS", "FRA", "BOND", "OIS", "CAP", "FLOOR", "SWAPTION", "FX_FORWARD"};
  return supported.count(t.type) > 0;
}

inline double projected_swap_rate(const Market& m, int projection, double start, double end) {
  const Curve& d = m.curves[m.base];
  const Curve& p = m.curves[projection];
  double sum = 0;
  for (int k = steps_of(start); k < steps_of(end); ++k)
    sum += TAU * d.df((k + 1) * TAU) * p.forward(k);
  return sum / annuity(d, start, end);
}

inline double par_rate(const Trade& t, const Market& m) {
  const Curve& d = m.curves[m.base];
  int n = steps_of(t.maturity);
  if (t.type == "IRS") {
    double s = steps_of(t.type == "IRS" ? 0 : t.expiry);
    return projected_swap_rate(m, t.projection, s * TAU, t.maturity) + t.spread;
  }
  if (t.type == "SWAPTION" || t.type == "BERMUDAN")
    return projected_swap_rate(m, t.projection, t.expiry, t.maturity) + t.spread;
  if (t.type == "FRA") return m.curves[t.projection].forward(steps_of(t.expiry));
  if (t.type == "OIS") {
    const Curve& o = m.curves[OIS::index(t, m)];
    double floating = 0, fixed = 0;
    int start = 0;
    for (int k = 0; k < n; ++k) {
      if ((k + 1) % 4 == 0 || k + 1 == n) {
        int end = k + 1;
        double compounded = o.df(start * TAU) / o.df(end * TAU) - 1;
        floating += d.df(end * TAU) * compounded;
        fixed += d.df(end * TAU) * TAU * (end - start);
        start = end;
      }
    }
    return floating / fixed;
  }
  if (t.type == "CRS") {
    // Par spread on the KRW floating leg.
    double krw = 0, foreign = 0, a = 0;
    double un = t.notional / t.fx_initial;
    const Curve& f = m.foreign_curve(t.eur);
    for (int k = 0; k < n; ++k) {
      double time = (k + 1) * TAU;
      double kr = TAU * (m.curves[t.projection].forward(k) + t.spread) * t.notional;
      double fr = TAU * (m.foreign_projection(t.eur).forward(k) + m.basis_at(k, t.eur) + t.foreign_spread) * un;
      if (k == n - 1) { kr += t.notional; fr += un; }
      krw += d.df(time) * kr;
      foreign += m.foreign_spot(t.eur) * f.df(time) * fr;
      a += d.df(time) * TAU * t.notional;
    }
    return t.spread + (foreign - krw) / a;
  }
  return t.fixed;
}

inline EngineResult analytic_price(const Trade& t, const Market& m, const Model& model) {
  require(analytic_supported(t), "해석적 가격평가를 지원하지 않는 상품: " + t.type);
  EngineResult out;
  out.engine = "해석적 평가";
  int b = m.base, n = steps_of(t.maturity);
  const Curve& d = m.curves[b];
  const Curve& p = m.curves[t.projection];
  double sign = t.direction, no = t.notional;

  auto add = [&](int k, int curve, double amount) {
    double pv;
    if (curve < 0) {
      bool eur = curve == -2;
      double fx_forward = m.foreign_spot(eur) * m.foreign_curve(eur).df(k * TAU) / d.df(k * TAU);
      amount *= fx_forward;  // input amount is in foreign currency
      pv = amount * d.df(k * TAU);
    } else {
      pv = amount * m.curves[curve].df(k * TAU);
    }
    out.pv += pv;
    out.cashflows.push_back({k, curve, amount, pv});
  };

  if (t.type == "IRS") {
    for (int k = 0; k < n; ++k)
      add(k + 1, b, sign * no * TAU * (t.fixed - p.forward(k) - t.spread));
  } else if (t.type == "CRS") {
    double un = no / t.fx_initial;
    for (int k = 0; k < n; ++k) {
      double krw = no * TAU * (p.forward(k) + t.spread);
      double fr = un * TAU * (m.foreign_projection(t.eur).forward(k) + m.basis_at(k, t.eur) + t.foreign_spread);
      if (k == n - 1) { krw += no; fr += un; }
      add(k + 1, b, sign * krw);
      add(k + 1, t.eur ? -2 : -1, -sign * fr);
    }
  } else if (t.type == "FRA") {
    int k = steps_of(t.expiry);
    double l = p.forward(k);
    // FRA settled at the start of the accrual period.
    double amount;
    if (t.projection == b) {
      // Discounted settlement value equals the end-of-period payoff discounted
      // at the end, adjusted? Use the standard approximation below.
      amount = sign * no * TAU * (l - t.fixed) / (1 + TAU * d.forward(k));
    } else {
      amount = sign * no * TAU * (l - t.fixed) / (1 + TAU * d.forward(k));
    }
    add(k, b, amount);
  } else if (t.type == "BOND") {
    for (int k = 1; k <= n; ++k)
      add(k, t.rating, sign * no * (TAU * t.fixed + (k == n ? 1 : 0)));
  } else if (t.type == "OIS") {
    const Curve& o = m.curves[OIS::index(t, m)];
    int start = 0;
    for (int k = 0; k < n; ++k) {
      if ((k + 1) % 4 == 0 || k + 1 == n) {
        int end = k + 1;
        double compounded = o.df(start * TAU) / o.df(end * TAU) - 1;
        add(end, b, sign * no * (t.fixed * TAU * (end - start) - compounded));
        start = end;
      }
    }
  } else if (t.type == "SWAPTION") {
    double f = projected_swap_rate(m, t.projection, t.expiry, t.maturity) + t.spread;
    require(f > 0 && t.fixed > 0, "스왑션 해석적 평가에는 양수 스왑금리와 행사금리가 필요합니다.");
    double vol = sabr_surface(model, t.expiry, t.maturity - t.expiry, t.fixed - f);
    vol *= m.vol_multipliers[t.projection];
    double a = annuity(d, t.expiry, t.maturity);
    double amount = sign * no * a * black(f, t.fixed, vol, t.expiry, t.option == "payer");
    add(steps_of(t.expiry), b, amount);
  } else if (t.type == "CAP" || t.type == "FLOOR") {
    bool call = t.type == "CAP";
    for (int k = 0; k < n; ++k) {
      double f = p.forward(k), time = k * TAU;
      double option = 0;
      if (!m.cap_expiries.empty()) {
        double vol = cap_quote(m, time, t.fixed) * m.vol_multipliers[t.projection];
        option = m.cap_quote_type == "normal"
                     ? bachelier(f, t.fixed, vol, time, call)
                     : black(f, t.fixed, vol, time, call);
      } else {
        double vol = model.forward_vol[k] * m.vol_multipliers[t.projection];
        option = black(f, t.fixed, vol, time, call);
      }
      add(k + 1, b, sign * no * TAU * option);
    }
  } else if (t.type == "FX_FORWARD") {
    double un = no / t.fx_initial;
    add(n, t.eur ? -2 : -1, sign * un);
    add(n, b, -sign * un * t.fixed);
  }
  return out;
}

}  // namespace ficc
