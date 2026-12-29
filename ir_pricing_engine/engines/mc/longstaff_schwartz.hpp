#pragma once
#include "instruments/registry.hpp"

namespace ficc {

struct ExerciseRecord {
  // All values below are for a long position, before applying trade direction.
  Vec deflator;
  Vec state;
  Vec exercise;
};

struct EarlyResult {
  double pv = 0, se = 0;
  Vec expected, pv_cf;
  Vec distribution;
};

inline Vec regression(const std::vector<std::array<double, 3>>& x, const Vec& y) {
  Mat a(3, Vec(3, 0));
  Vec b(3, 0);
  for (size_t i = 0; i < x.size(); ++i) {
    for (int p = 0; p < 3; ++p) {
      b[p] += x[i][p] * y[i];
      for (int q = 0; q < 3; ++q) a[p][q] += x[i][p] * x[i][q];
    }
  }
  for (int p = 0; p < 3; ++p) a[p][p] += 1e-10 * std::max(1.0, double(x.size()));
  return solve(a, b);
}

inline ExerciseRecord make_exercise_record(int n) {
  return {Vec(n + 1, 1), Vec(n + 1, 0), Vec(n + 1, 0)};
}

inline void record_exercise(const Trade& t, const Market& m, const Path& p, ExerciseRecord& r) {
  int n = steps_of(t.maturity);
  const auto& ins = registry().get(t.type);
  int c = ins.discount(t, m);
  r.deflator[0] = 1;
  for (int k = 1; k <= n; ++k) r.deflator[k] = p.defl(c, k);

  for (int k = 1; k < n; ++k) {
    if (!exercise_date(t, k)) continue;
    int slot = p.snapshot_slot[k];
    if (t.type == "BERMUDAN") {
      double df = 1, swap = 0;
      for (int q = k; q < n; ++q) {
        df /= 1 + TAU * p.state(slot, m.base, q);
        swap += TAU * df * (p.state(slot, t.projection, q) + t.spread - t.fixed);
      }
      double sign = t.option == "payer" ? 1 : -1;
      r.state[k] = sign * swap;
      r.exercise[k] = t.notional * std::max(0.0, sign * swap);
    } else {
      // Regression state: current short rate of the issuer curve.
      r.state[k] = p.fixing(c, k);
      r.exercise[k] = t.notional;
    }
  }
}

inline EarlyResult longstaff_schwartz(const Trade& t, const std::vector<ExerciseRecord>& paths) {
  int n = steps_of(t.maturity);
  int count = int(paths.size());
  bool callable = t.type == "CALLABLE_NOTE";

  // stop[path] = exercise time; 0 means never exercised.
  std::vector<int> stop(count, 0);
  // Value at time 0 of cash flows strictly after the current decision time,
  // excluding the coupon paid at the current time.
  Vec future(count, 0);

  auto coupon = [&](int k) {
    return t.notional * TAU * t.fixed + (k == n ? t.notional : 0);
  };

  if (callable) {
    for (int i = 0; i < count; ++i) future[i] = paths[i].deflator[n] * coupon(n);
  }

  for (int k = n - 1; k >= 1; --k) {
    if (exercise_date(t, k)) {
      std::vector<int> candidates;
      for (int i = 0; i < count; ++i) {
        if (callable || paths[i].exercise[k] > 0) candidates.push_back(i);
      }
      if (!candidates.empty()) {
        double mean = 0, var = 0;
        for (int i : candidates) mean += paths[i].state[k];
        mean /= candidates.size();
        for (int i : candidates) var += std::pow(paths[i].state[k] - mean, 2);
        double sd = std::sqrt(var / candidates.size());
        if (sd < 1e-12) sd = 1;

        std::vector<std::array<double, 3>> x;
        Vec y;
        x.reserve(candidates.size());
        y.reserve(candidates.size());
        for (int i : candidates) {
          double z = (paths[i].state[k] - mean) / sd;
          x.push_back({1, z, z * z});
          y.push_back(future[i] / paths[i].deflator[k]);
        }
        Vec beta = regression(x, y);
        for (size_t j = 0; j < candidates.size(); ++j) {
          int i = candidates[j];
          double continuation = beta[0] + beta[1] * x[j][1] + beta[2] * x[j][2];
          double ex = paths[i].exercise[k];
          bool exercise = callable ? continuation > ex : ex > continuation;
          if (exercise) {
            stop[i] = k;
            future[i] = paths[i].deflator[k] * ex;
          }
        }
      }
    }
    if (callable) {
      // Move to the previous decision time: add coupon paid at k.
      for (int i = 0; i < count; ++i)
        future[i] += paths[i].deflator[k] * coupon(k);
    }
  }

  EarlyResult out;
  out.expected.assign(n + 1, 0);
  out.pv_cf.assign(n + 1, 0);
  out.distribution.resize(count);
  Vec pair(count / 2, 0);
  for (int i = 0; i < count; ++i) {
    const auto& r = paths[i];
    double pv = 0;
    auto add = [&](int k, double amount) {
      amount *= t.direction;
      double v = amount * r.deflator[k];
      out.expected[k] += amount / count;
      out.pv_cf[k] += v / count;
      pv += v;
    };
    if (callable) {
      int end = stop[i] ? stop[i] : n;
      for (int k = 1; k <= end; ++k) {
        double amount = coupon(k);
        if (stop[i] && k == end) amount += t.notional;
        add(k, amount);
      }
    } else if (stop[i]) {
      add(stop[i], r.exercise[stop[i]]);
    }
    out.pv += pv / count;
    out.distribution[i] = pv;
    pair[i / 2] += 0.5 * pv;
  }
  double var = 0;
  for (double v : pair) var += (v - out.pv) * (v - out.pv);
  if (pair.size() > 1) out.se = std::sqrt(var / (pair.size() - 1) / pair.size());
  return out;
}

}  // namespace ficc
