#pragma once
#include "market/market_data.hpp"
#include "market/vol/conversion.hpp"

namespace ficc {
struct Calibration {
  Smile quote;
  double forward = 0;
  Sabr sabr;
  Vec strikes, fitted;
  double rmse = 0;
};

inline Sabr unpack(const std::array<double, 3>& x, double beta) {
  Sabr s;
  s.beta = beta;
  s.alpha = std::exp(std::clamp(x[0], -12.0, 3.0));
  s.rho = 0.995 * std::tanh(x[1]);
  s.nu = std::exp(std::clamp(x[2], -10.0, 2.0));
  return s;
}

inline Calibration calibrate(Smile q, double f, double beta) {
  if (q.normal) {
    for (size_t i = 0; i < q.vols.size(); ++i) {
      double k = f + q.offsets[i];
      require(f > 0 && k > 0, "SABR: 선도금리와 모든 행사가가 양수여야 합니다.");
      q.vols[i] = implied_black(bachelier(f, k, q.vols[i], q.expiry, true), f, k, q.expiry, true);
      require(q.vols[i] > 0, "정규 변동성을 Black 변동성으로 변환할 수 없습니다.");
    }
    q.normal = false;
  }
  Calibration c;
  c.quote = q;
  c.forward = f;
  for (size_t i = 0; i < q.vols.size(); ++i) {
    double k = f + q.offsets[i];
    require(f > 0 && k > 0, "SABR: 선도금리와 모든 행사가가 양수여야 합니다. 금리 또는 행사가 오프셋을 확인하세요.");
    c.strikes.push_back(k);
  }
  size_t atm = 0;
  for (size_t i = 1; i < q.offsets.size(); ++i)
    if (std::abs(q.offsets[i]) < std::abs(q.offsets[atm])) atm = i;

  auto residuals = [&](const std::array<double, 3>& x) {
    Sabr s = unpack(x, beta);
    Vec r;
    for (size_t i = 0; i < c.strikes.size(); ++i)
      r.push_back(s.vol(f, c.strikes[i], q.expiry) - q.vols[i]);
    return r;
  };
  auto cost = [](const Vec& r) {
    double v = 0;
    for (double x : r) v += x * x;
    return v;
  };

  double best = std::numeric_limits<double>::infinity();
  std::array<double, 3> bestx{};
  for (double initial_nu : {0.3, 0.8}) {
    std::array<double, 3> x{std::log(q.vols[atm] * std::pow(f, 1 - beta)), -0.1, std::log(initial_nu)};
    double lambda = 1e-3;
    Vec r = residuals(x);
    double current = cost(r);
    for (int it = 0; it < 80; ++it) {
      if (current < 1e-18) break;
      Mat jac(r.size(), Vec(3));
      for (int p = 0; p < 3; ++p) {
        auto y = x;
        y[p] += 1e-5;
        Vec rr = residuals(y);
        for (size_t i = 0; i < r.size(); ++i) jac[i][p] = (rr[i] - r[i]) / 1e-5;
      }
      Mat h(3, Vec(3, 0));
      Vec g(3, 0);
      for (size_t i = 0; i < r.size(); ++i)
        for (int p = 0; p < 3; ++p) {
          g[p] -= jac[i][p] * r[i];
          for (int k = 0; k < 3; ++k) h[p][k] += jac[i][p] * jac[i][k];
        }
      for (int p = 0; p < 3; ++p) h[p][p] += lambda * (h[p][p] + 1e-8);
      Vec d = solve(h, g);
      auto y = x;
      double change = 0;
      for (int p = 0; p < 3; ++p) {
        d[p] = std::clamp(d[p], -1.0, 1.0);
        y[p] += d[p];
        change += std::abs(d[p]);
      }
      Vec rr = residuals(y);
      double next = cost(rr);
      if (std::isfinite(next) && next < current) {
        double improvement = current - next;
        x = y;
        r = std::move(rr);
        current = next;
        lambda = std::max(1e-10, lambda / 3);
        if (improvement < 1e-16) break;
      } else {
        lambda *= 10;
        if (lambda > 1e10) break;
      }
      if (change < 1e-9) break;
    }
    if (current < best) {
      best = current;
      bestx = x;
    }
    if (best / q.vols.size() < 1e-12) break;
  }
  c.sabr = unpack(bestx, beta);
  double err = 0;
  for (size_t i = 0; i < c.strikes.size(); ++i) {
    double v = c.sabr.vol(f, c.strikes[i], q.expiry);
    c.fitted.push_back(v);
    err += (v - q.vols[i]) * (v - q.vols[i]);
  }
  c.rmse = std::sqrt(err / c.strikes.size());
  return c;
}


} // namespace ficc
