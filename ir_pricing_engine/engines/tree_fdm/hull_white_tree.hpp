#pragma once
#include "instruments/registry.hpp"
#include "models/short_rate/hull_white.hpp"

namespace ficc {

struct DeterministicCashflow {
  int step;
  int curve;
  double amount;
  double pv;
};

struct EngineResult {
  double pv = 0;
  double se = 0;
  std::vector<DeterministicCashflow> cashflows;
  std::string engine;
};

// Recombining trinomial tree for the Hull-White model.
class HullWhiteTree {
 public:
  HullWhite hw;
  int n;
  double dx;
  std::vector<std::array<double, 3>> probabilities;

  HullWhiteTree(HullWhite model, int steps) : hw(model), n(steps) {
    double variance = hw.variance(TAU);
    dx = std::sqrt(3 * std::max(variance, 1e-16));
  }

  int offset(int k, int j) const { return j + k; }

  std::array<double, 3> probs(int j) const {
    return probs_at(0, j);
  }
  std::array<double, 3> probs_at(int k, int j) const {
    // x(t) = r(t) - f(0,t), with dx = (y(t) - a*x) dt + sigma dW.
    double t = k * TAU;
    double decay = std::exp(-hw.a * TAU);
    double y0 = hw.variance(t);
    double y1 = hw.variance(t + TAU);
    double mean = j * dx * (decay - 1) + 0.5 * (y0 + y1) * TAU;
    double q = mean / dx;
    double up = 1.0 / 6 + (q * q + q) / 2;
    double down = 1.0 / 6 + (q * q - q) / 2;
    double mid = 2.0 / 3 - q * q;
    // At extreme nodes, use a stable fallback while preserving the mean.
    if (up < 0 || down < 0 || mid < 0) {
      q = std::clamp(q, -1.0, 1.0);
      up = 0.5 * (q * q + q);
      down = 0.5 * (q * q - q);
      mid = 1 - q * q;
    }
    return {down, mid, up};
  }

  double zero_bond(int maturity) const {
    Vec v(2 * maturity + 1, 1);
    for (int k = maturity - 1; k >= 0; --k) {
      Vec prev(2 * k + 1, 0);
      for (int j = -k; j <= k; ++j) {
        auto p = probs_at(k, j);
        double cont = p[0] * v[offset(k + 1, j - 1)] +
                      p[1] * v[offset(k + 1, j)] +
                      p[2] * v[offset(k + 1, j + 1)];
        prev[offset(k, j)] = hw.bond(k * TAU, (k + 1) * TAU, j * dx) * cont;
      }
      v.swap(prev);
    }
    return v[0];
  }

  EngineResult price(const Trade& t, const Market& m) const {
    int end = steps_of(t.maturity);
    int c = registry().get(t.type).discount(t, m);
    bool callable = t.type == "CALLABLE_NOTE";
    // Value at each node excludes cash flows already paid at that node.
    Vec value(2 * end + 1, 0);
    double sign = t.option == "payer" ? 1 : -1;

    for (int k = end; k >= 0; --k) {
      Vec current(2 * k + 1, 0);
      for (int j = -k; j <= k; ++j) {
        double x = j * dx;
        double time = k * TAU;
        double continuation = 0;
        if (k < end) {
          auto p = probs_at(k, j);
          double next = p[0] * value[offset(k + 1, j - 1)] +
                        p[1] * value[offset(k + 1, j)] +
                        p[2] * value[offset(k + 1, j + 1)];
          double coupon = callable ? t.notional * TAU * t.fixed : 0;
          if (callable && k + 1 == end) coupon += t.notional;
          continuation = hw.bond(time, (k + 1) * TAU, x) * (coupon + next);
        }
        double v = continuation;
        if (k > 0 && exercise_date(t, k)) {
          if (callable) {
            // Issuer calls at par after paying the current coupon.
            v = std::min(continuation, t.notional);
          } else {
            double swap = 0;
            double prev_bond = 1;
            for (int q = k; q < end; ++q) {
              double bond = hw.bond(time, (q + 1) * TAU, x);
              double forward = (prev_bond / bond - 1) / TAU;
              if (t.projection != c) {
                double spread = m.curves[t.projection].forward(q) - m.curves[c].forward(q);
                forward += spread;
              }
              swap += TAU * bond * (forward + t.spread - t.fixed);
              prev_bond = bond;
            }
            v = std::max(continuation, std::max(0.0, sign * t.notional * swap));
          }
        }
        current[offset(k, j)] = v;
      }
      value.swap(current);
    }

    EngineResult out;
    out.pv = t.direction * value[0];
    out.engine = "Hull-White 트리";

    // Report forward-curve cash flows, scaled only in aggregate? Keep contractual
    // projected cash flows and attach the model value separately.
    if (callable) {
      for (int k = 1; k <= end; ++k) {
        double amount = t.direction * t.notional * (TAU * t.fixed + (k == end ? 1 : 0));
        out.cashflows.push_back({k, c, amount, amount * m.curves[c].df(k * TAU)});
      }
    } else {
      int e = steps_of(t.expiry);
      double amount = out.pv / m.curves[c].df(e * TAU);
      out.cashflows.push_back({e, c, amount, out.pv});
    }
    return out;
  }
};

}  // namespace ficc
