#pragma once
#include "market/vol/calibration.hpp"

namespace ficc {
using Loadings = std::array<double, FACTORS>;

inline Loadings tenor_loadings(int i) {
  double t = i * TAU;
  Loadings l{1.0, 0.55 * (1.0 - 2.0 * std::exp(-t / 3.0)),
             0.20 * std::sin(t / 3.0)};
  double norm = 0;
  for (double x : l) norm += x * x;
  for (double& x : l) x /= std::sqrt(norm);
  return l;
}

inline double dot(const Loadings& a, const Loadings& b) {
  double s = 0;
  for (int k = 0; k < FACTORS; ++k) s += a[k] * b[k];
  return s;
}

struct Model {
  std::vector<Calibration> cal;
  Vec forward_vol;
  std::vector<Loadings> loadings;
  Mat corr_root;
  Vec rebonato;
  double lmm_rmse = 0;
  int horizon = 0;
};

inline double interpolate_weights(const Model& model, double expiry, double tenor,
                                  std::vector<std::pair<int, double>>& out) {
  // Bilinear interpolation over a rectangular expiry/tenor grid.
  std::set<double> es, ts;
  for (const auto& c : model.cal) {
    es.insert(c.quote.expiry);
    ts.insert(c.quote.tenor);
  }
  Vec e(es.begin(), es.end()), t(ts.begin(), ts.end());
  auto bracket = [](const Vec& v, double x, double& w) -> std::pair<double, double> {
    if (x <= v.front()) { w = 0; return {v.front(), v.front()}; }
    if (x >= v.back()) { w = 0; return {v.back(), v.back()}; }
    size_t j = size_t(std::upper_bound(v.begin(), v.end(), x) - v.begin());
    w = (x - v[j - 1]) / (v[j] - v[j - 1]);
    return {v[j - 1], v[j]};
  };
  double we, wt;
  auto be = bracket(e, expiry, we);
  auto bt = bracket(t, tenor, wt);
  auto find = [&](double a, double b) {
    for (size_t i = 0; i < model.cal.size(); ++i)
      if (model.cal[i].quote.expiry == a && model.cal[i].quote.tenor == b) return int(i);
    return -1;
  };
  out.clear();
  int i00 = find(be.first, bt.first), i01 = find(be.first, bt.second);
  int i10 = find(be.second, bt.first), i11 = find(be.second, bt.second);
  if (i00 >= 0 && i01 >= 0 && i10 >= 0 && i11 >= 0) {
    out = {{i00, (1 - we) * (1 - wt)}, {i01, (1 - we) * wt},
           {i10, we * (1 - wt)}, {i11, we * wt}};
    return 1;
  }
  // Nonrectangular grids: inverse-distance interpolation.
  double sum = 0;
  for (size_t i = 0; i < model.cal.size(); ++i) {
    double d = std::pow(model.cal[i].quote.expiry - expiry, 2) +
               std::pow(model.cal[i].quote.tenor - tenor, 2);
    if (d < 1e-14) { out = {{int(i), 1}}; return 1; }
    out.push_back({int(i), 1 / d});
    sum += 1 / d;
  }
  for (auto& p : out) p.second /= sum;
  return 1;
}

inline double sabr_surface(const Model& model, double expiry, double tenor, double strike_offset) {
  std::vector<std::pair<int, double>> w;
  interpolate_weights(model, expiry, tenor, w);
  double v = 0;
  for (auto [i, weight] : w) {
    if (weight == 0) continue;
    const auto& c = model.cal[i];
    double k = c.forward + strike_offset;
    if (k <= 0) k = c.forward * 0.01;
    v += weight * c.sabr.vol(c.forward, k, c.quote.expiry);
  }
  return v;
}

inline Vec swap_weights(const Curve& c, int s, int e) {
  double ps = c.df(s * TAU), pe = c.df(e * TAU);
  double a = annuity(c, s * TAU, e * TAU);
  double sw = (ps - pe) / a;
  Vec w(e - s, 0);
  double tail = 0;
  for (int i = e - 1; i >= s; --i) {
    tail += TAU * c.df((i + 1) * TAU);
    double l = c.forward(i);
    double delta = TAU * l / (1 + TAU * l);
    w[i - s] = (delta * pe + sw * delta * tail) / a / sw;
  }
  return w;
}

inline double rebonato_vol(const Model& m, const Vec& w, int s) {
  Loadings sum{};
  for (size_t j = 0; j < w.size(); ++j)
    for (int f = 0; f < FACTORS; ++f)
      sum[f] += w[j] * m.forward_vol[s + j] * m.loadings[s + j][f];
  return std::sqrt(dot(sum, sum));
}

inline Model build_model(const Market& market) {
  Model m;
  m.horizon = MAX_STEPS;
  for (int i = 0; i < MAX_STEPS; ++i) m.loadings.push_back(tenor_loadings(i));

  Vec ev;
  Mat vec;
  eigen(market.sim_corr, ev, vec);
  int n = int(market.sim_corr.size());
  m.corr_root.assign(n, Vec(n, 0));
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < n; ++j)
      m.corr_root[i][j] = vec[i][j] * std::sqrt(std::max(0.0, ev[j]));

  const Curve& base = market.curves[market.base];
  for (const auto& q : market.smiles) {
    double f = swap_rate(base, q.expiry, q.expiry + q.tenor);
    m.cal.push_back(calibrate(q, f, market.beta));
  }

  double shortest = market.smiles.front().tenor;
  for (const auto& q : market.smiles) shortest = std::min(shortest, q.tenor);
  m.forward_vol.resize(MAX_STEPS);
  for (int i = 0; i < MAX_STEPS; ++i)
    m.forward_vol[i] = sabr_surface(m, std::max(TAU, i * TAU), shortest, 0);
  Vec initial = m.forward_vol;

  struct Target { int s; Vec w; double vol; };
  std::vector<Target> targets;
  std::vector<int> target_index(m.cal.size(), -1);
  for (size_t c = 0; c < m.cal.size(); ++c) {
    const auto& q = m.cal[c].quote;
    int s = int(std::lround(q.expiry / TAU));
    int e = int(std::lround((q.expiry + q.tenor) / TAU));
    if (e > MAX_STEPS) continue;
    target_index[c] = int(targets.size());
    targets.push_back({s, swap_weights(base, s, e), m.cal[c].sabr.vol(m.cal[c].forward, m.cal[c].forward, q.expiry)});
  }

  // Fit smooth forward volatilities to ATM swaptions with the Rebonato approximation.
  // Log-volatility adjustments are linearly interpolated between annual knots.
  Vec knots{0.25};
  for (double t = 1; t <= MAX_STEPS * TAU; t += 1) knots.push_back(t);
  int nk = int(knots.size());
  std::vector<std::array<double, 2>> kw(MAX_STEPS);
  std::vector<std::array<int, 2>> ki(MAX_STEPS);
  for (int i = 0; i < MAX_STEPS; ++i) {
    double t = std::max(TAU, i * TAU);
    int j = 0;
    while (j + 1 < nk - 1 && knots[j + 1] < t) ++j;
    double w = std::clamp((t - knots[j]) / (knots[j + 1] - knots[j]), 0.0, 1.0);
    ki[i] = {j, j + 1};
    kw[i] = {1 - w, w};
  }
  Vec x(nk, 0);
  auto assign = [&](const Vec& y) {
    for (int i = 0; i < MAX_STEPS; ++i) {
      double adj = kw[i][0] * y[ki[i][0]] + kw[i][1] * y[ki[i][1]];
      m.forward_vol[i] = std::clamp(initial[i] * std::exp(adj), 0.0001, 5.0);
    }
  };
  const double ridge = 0.002, smooth = 0.02;
  auto objective = [&]() {
    double cost = 0;
    for (const auto& t : targets)
      cost += std::pow(rebonato_vol(m, t.w, t.s) / t.vol - 1, 2);
    for (int j = 0; j < nk; ++j) {
      cost += ridge * x[j] * x[j];
      if (j) cost += smooth * std::pow(x[j] - x[j - 1], 2);
    }
    return cost;
  };
  double lambda = 1e-3;
  for (int it = 0; it < 30; ++it) {
    Mat h(nk, Vec(nk, 0));
    Vec g(nk, 0);
    for (const auto& t : targets) {
      double v = rebonato_vol(m, t.w, t.s);
      Loadings sum{};
      for (size_t j = 0; j < t.w.size(); ++j)
        for (int f = 0; f < FACTORS; ++f)
          sum[f] += t.w[j] * m.forward_vol[t.s + j] * m.loadings[t.s + j][f];
      Vec jac(nk, 0);
      for (size_t j = 0; j < t.w.size(); ++j) {
        int i = t.s + int(j);
        double d = t.w[j] * m.forward_vol[i] * dot(m.loadings[i], sum) / v / t.vol;
        jac[ki[i][0]] += d * kw[i][0];
        jac[ki[i][1]] += d * kw[i][1];
      }
      double r = v / t.vol - 1;
      for (int p = 0; p < nk; ++p) {
        g[p] += jac[p] * r;
        for (int q = 0; q < nk; ++q) h[p][q] += jac[p] * jac[q];
      }
    }
    for (int p = 0; p < nk; ++p) {
      h[p][p] += ridge + lambda;
      g[p] += ridge * x[p];
      if (p) {
        double d = x[p] - x[p - 1];
        h[p][p] += smooth;
        h[p - 1][p - 1] += smooth;
        h[p][p - 1] -= smooth;
        h[p - 1][p] -= smooth;
        g[p] += smooth * d;
        g[p - 1] -= smooth * d;
      }
    }
    for (double& v : g) v = -v;
    Vec delta = solve(h, g);
    Vec candidate(nk);
    double change = 0;
    for (int p = 0; p < nk; ++p) {
      candidate[p] = std::clamp(x[p] + delta[p], -2.0, 2.0);
      change = std::max(change, std::abs(candidate[p] - x[p]));
    }
    double before = objective();
    Vec previous = x;
    x = candidate;
    assign(x);
    if (objective() <= before) {
      lambda = std::max(1e-8, lambda / 3);
      if (change < 1e-7) break;
    } else {
      x = previous;
      assign(x);
      lambda *= 10;
      if (lambda > 1e6) break;
    }
  }

  m.forward_vol[0] = m.forward_vol[1];

  m.rebonato.assign(m.cal.size(), 0);
  double err = 0;
  int count = 0;
  for (size_t c = 0; c < m.cal.size(); ++c) {
    int ti = target_index[c];
    if (ti < 0) continue;
    const auto& t = targets[ti];
    m.rebonato[c] = rebonato_vol(m, t.w, t.s);
    err += std::pow(m.rebonato[c] - t.vol, 2);
    ++count;
  }
  m.lmm_rmse = count ? std::sqrt(err / count) : 0;
  return m;
}


} // namespace ficc
