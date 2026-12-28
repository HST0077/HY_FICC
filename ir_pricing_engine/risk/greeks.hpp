#pragma once
#include "engines/mc/monte_carlo.hpp"

namespace ficc {

struct CarryRisk {
  double theta = 0;
  double carry = 0;
  double rolldown = 0;
};

// Horizon carry and roll-down based on expected discounted cash flows.
// Option decay uses the vega approximation d(sigma) = -sigma * h / (2 * T).
inline CarryRisk carry_risk(const Trade& t, const Market& m, const Model& model,
                            const TradeStats& st, double vega, double h) {
  CarryRisk out;
  int c = registry().get(t.type).discount(t, m);
  const Curve& d = m.curves[c];
  const Curve& f = m.foreign_curve(t.eur);

  auto accumulate = [&](const Curve& curve, double time, double pv) {
    if (time <= 0 || pv == 0) return;
    double remaining = std::max(0.0, time - h);
    double old_df = curve.df(time);
    double carry_df = std::exp(-curve.zero(time) * remaining);
    double roll_df = curve.df(remaining);
    out.carry += pv * (carry_df / old_df - 1);
    out.rolldown += pv * ((roll_df - carry_df) / old_df);
  };
  for (size_t k = 1; k < st.pv_cf.size(); ++k) {
    accumulate(d, k * TAU, st.pv_cf[k]);
    accumulate(f, k * TAU, st.pv_usd[k]);
  }

  double decay = 0;
  bool option = t.type == "SWAPTION" || t.type == "BERMUDAN" || t.type == "CAP" ||
                t.type == "FLOOR" || t.type == "RANGE_ACCRUAL" ||
                t.type == "CAPPED_FLOATER" || t.type == "AUTOCALL" ||
                t.type == "CALLABLE_NOTE" || t.type == "CMS";
  if (option) {
    double expiry = (t.type == "SWAPTION" || t.type == "BERMUDAN" || t.type == "CALLABLE_NOTE")
                        ? t.expiry : std::max(TAU, t.maturity / 2);
    double vol = model.forward_vol[std::min(MAX_STEPS - 1, steps_of(expiry))] *
                 m.vol_multipliers[t.projection];
    double change = vol * (std::sqrt(std::max(0.0, 1 - h / expiry)) - 1);
    decay = vega * change / 0.01;
  }
  out.theta = out.carry + out.rolldown + decay;
  return out;
}

}  // namespace ficc
