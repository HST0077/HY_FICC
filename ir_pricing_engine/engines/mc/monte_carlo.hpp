#pragma once
#include <atomic>
#include <chrono>
#include <thread>
#include "engines/mc/control.hpp"
#include "engines/mc/sobol.hpp"
#include "engines/mc/longstaff_schwartz.hpp"
#include "engines/analytic/analytic.hpp"
#include "models/hybrid/fx_ir.hpp"
#ifdef _OPENMP
#include <omp.h>
#endif

namespace ficc {

inline int worker_count() {
  unsigned n = std::thread::hardware_concurrency();
  return int(std::max(1u, std::min(n ? n : 1u, 8u)));
}

inline void parallel_for(int count, const std::function<void(int, int)>& fn, int workers = 0) {
  if (count <= 0) return;
  int w = workers > 0 ? workers : worker_count();
  w = std::min(w, count);
  if (w == 1) {
    for (int i = 0; i < count; ++i) fn(i, 0);
    return;
  }
#ifdef _OPENMP
  std::vector<std::exception_ptr> errors(w);
  #pragma omp parallel num_threads(w)
  {
    int t = omp_get_thread_num();
    #pragma omp for schedule(dynamic, 1)
    for (int i = 0; i < count; ++i) {
      try {
        fn(i, t);
      } catch (...) {
        errors[t] = std::current_exception();
      }
    }
  }
  for (auto& e : errors)
    if (e) std::rethrow_exception(e);
#else
  std::atomic<int> next{0};
  std::vector<std::thread> threads;
  std::vector<std::exception_ptr> errors(w);
  for (int t = 0; t < w; ++t) {
    threads.emplace_back([&, t] {
      try {
        while (true) {
          int i = next.fetch_add(1);
          if (i >= count) break;
          fn(i, t);
        }
      } catch (...) {
        errors[t] = std::current_exception();
        next.store(count);
      }
    });
  }
  for (auto& t : threads) t.join();
  for (auto& e : errors)
    if (e) std::rethrow_exception(e);
#endif
}

struct Settings {
  int paths = 1000;
  uint64_t seed = 42;
  bool risk = true;
  std::string measure = "spot";
  std::string random = "pseudo";
  std::string pricing_mode = "lmm";
};

inline std::string selected_engine(const Trade& t, const Settings& s) {
  const auto& ins = registry().get(t.type);
  if (ins.early_exercise()) {
    require(t.engine != "analytic", t.id + ": 조기행사 상품은 해석적 평가를 지원하지 않습니다.");
    if (t.engine == "tree") return "tree";
    if (t.engine == "mc") return "lsm";
    return s.pricing_mode == "hybrid" ? "tree" : "lsm";
  }
  require(t.engine != "tree", t.id + ": 트리 엔진은 버뮤다 스왑션과 콜러블 채권에 사용합니다.");
  if (t.engine == "analytic") {
    require(analytic_supported(t), t.id + ": 이 상품은 해석적 평가를 지원하지 않습니다.");
    return "analytic";
  }
  if (t.engine == "mc") return "mc";
  if (s.pricing_mode == "hybrid" && analytic_supported(t)) return "analytic";
  return "mc";
}

struct Randoms {
  int pairs = 0, steps = 0;
  // Independent normal draws, fixed layout for common random numbers.
  std::vector<float> z;  // [pair][step][40]
  static constexpr int DIM = 48;
  const float* at(int pair, int step) const {
    return z.data() + (size_t(pair) * steps + step) * DIM;
  }
};

inline Randoms make_randoms(const Settings& s, int steps) {
  Randoms r;
  r.pairs = s.paths / 2;
  r.steps = steps;
  r.z.resize(size_t(r.pairs) * steps * Randoms::DIM);
  if (s.random == "sobol" && steps > 0) {
    int dimensions = steps * Randoms::DIM;
    // Cache direction numbers because risk scenarios reuse the same sequence.
    static thread_local std::unique_ptr<Sobol> cached;
    static thread_local int cached_dim = 0;
    if (!cached || cached_dim < dimensions) {
      cached = std::make_unique<Sobol>(dimensions);
      cached_dim = dimensions;
    }
    RNG rng(s.seed + 991);
    std::vector<uint32_t> shifts(dimensions);
    for (auto& x : shifts) x = uint32_t(rng.next() >> 32);
    for (int p = 0; p < r.pairs; ++p)
      for (int k = 0; k < steps; ++k)
        for (int d = 0; d < Randoms::DIM; ++d) {
          int dim = k * Randoms::DIM + d;
          double u = cached->uniform(uint32_t(p + 1), dim, shifts[dim]);
          r.z[(size_t(p) * steps + k) * Randoms::DIM + d] = float(inverse_normal(u));
        }
    return r;
  }
  for (int p = 0; p < r.pairs; ++p) {
    RNG seed_stream(s.seed);
    RNG pair_stream(uint64_t(p) + 0x632be59bd9b4e019ULL);
    RNG rng(seed_stream.next() ^ pair_stream.next());
    for (int k = 0; k < steps; ++k) {
      size_t off = (size_t(p) * steps + k) * Randoms::DIM;
      for (int d = 0; d < Randoms::DIM; d += 2) {
        double a, b;
        rng.normals(a, b);
        r.z[off + d] = float(a);
        r.z[off + d + 1] = float(b);
      }
    }
  }
  return r;
}

struct TradeStats {
  std::string engine = "LMM 몬테카를로";
  double pv = 0, se = 0;
  Vec expected, pv_cf;  // indexed by time
  Vec expected_usd, pv_usd;
  Vec distribution;
};

struct SimResult {
  std::vector<TradeStats> trades;
  // Sample simulated zero rates: [curve][time] -> mean, p05, p50, p95
  std::vector<std::vector<std::array<double, 4>>> paths_summary;
};

struct HedgeInstrument {
  std::string id, name, kind;
  std::vector<Trade> legs;  // unit instrument; all legs share notional
};

inline double quantile(Vec v, double q) {
  if (v.empty()) return 0;
  size_t i = size_t(std::clamp(q, 0.0, 1.0) * double(v.size() - 1));
  std::nth_element(v.begin(), v.begin() + i, v.end());
  return v[i];
}

struct ControlStats {
  double sum = 0, cc = 0, yc = 0;
  Vec cash, cash_usd;
};

struct SimOptions {
  bool details = false;
  bool parallel = true;
  Settings settings{};
};

inline SimResult simulate(const Market& market, const Model& model, const std::vector<Trade>& trades,
                          const Randoms& randoms, SimOptions opt = {}) {
  int nc = int(market.curves.size());
  int nt = int(trades.size());
  int steps = 0;
  std::vector<char> active(nc, 0);
  std::vector<int> curve_steps(nc, 0);
  std::set<int> expiries;
  bool need_fx = false;
  std::vector<const Instrument*> instruments;
  std::vector<std::string> routes;
  bool terminal = opt.settings.measure == "terminal";
  for (const auto& t : trades) {
    const auto& ins = registry().get(t.type);
    instruments.push_back(&ins);
    std::string route = selected_engine(t, opt.settings);
    routes.push_back(route);
    int end = steps_of(t.maturity);
    steps = std::max(steps, end);
    if (route == "analytic" || route == "tree") continue;
    for (int c : ins.curves(t, market)) {
      active[c] = 1;
      int needed = end;
      if (t.type == "CMS") needed = std::min(MAX_STEPS, end - 1 + steps_of(t.cms_tenor));
      curve_steps[c] = std::max(curve_steps[c], needed);
    }
    for (int e : ins.snapshots(t)) expiries.insert(e);
    need_fx = need_fx || ins.fx();
  }
  if (opt.details) {
    // Show all domestic curves in the monitoring output.
    for (int c = 0; c < nc; ++c) {
      active[c] = 1;
      curve_steps[c] = std::max(curve_steps[c], steps);
    }
  }
  if (need_fx) {
    active[market.base] = 1;
    curve_steps[market.base] = std::max(curve_steps[market.base], steps);
  }

  if (terminal) {
    int common = steps;
    for (int c = 0; c < nc; ++c) if (active[c]) common = std::max(common, curve_steps[c]);
    for (int c = 0; c < nc; ++c) if (active[c]) curve_steps[c] = common;
  }

  SimResult result;
  result.trades.resize(nt);
  if (nt == 0) return result;

  Path prototype;
  prototype.steps = steps;
  prototype.ncurves = nc;
  prototype.fix.assign(nc * MAX_STEPS, 0);
  prototype.deflator.assign(nc * (MAX_STEPS + 1), 1);
  prototype.fx.assign(MAX_STEPS + 1, market.fx);
  prototype.fx_eur.assign(MAX_STEPS + 1, market.eur_fx);
  prototype.snapshot_slot.assign(MAX_STEPS + 1, -1);
  int slots = 0;
  for (int e : expiries) prototype.snapshot_slot[e] = slots++;
  prototype.snapshots.assign(size_t(slots) * nc * MAX_STEPS, 0);

  Mat initial(nc, Vec(MAX_STEPS, 0)), vols(nc, Vec(MAX_STEPS, 0));
  for (int c = 0; c < nc; ++c) if (active[c]) {
    for (int k = 0; k < curve_steps[c]; ++k) {
      initial[c][k] = market.curves[c].forward(k);
      require(initial[c][k] > 0,
              "로그정규 LMM은 양수 선도금리가 필요합니다. " + market.ratings[c] + " 커브를 확인하세요.");
      vols[c][k] = model.forward_vol[k] * market.vol_multipliers[c];
    }
  }
  Mat initial_df(nc, Vec(steps + 1, 1));
  for (int c = 0; c < nc; ++c) if (active[c])
    for (int k = 1; k <= steps; ++k) initial_df[c][k] = market.curves[c].df(k * TAU);

  Vec usd_defl(steps + 1, 1);
  for (int k = 0; k < steps; ++k) {
    double f = market.usd.forward(k);
    usd_defl[k + 1] = usd_defl[k] / (1 + TAU * f);
  }

  // Reduce correlation factors to those needed by active curves is not generally possible;
  // precompute a compact representation by dropping zero eigenvalues.
  struct Accum {
    std::vector<TradeStats> stats;
    Mat zero_samples;  // [curve * (steps+1)] samples
    std::vector<ControlStats> controls;
    Path path;
    Mat l;
    std::vector<Leg> legs;
  };

  std::vector<Control> controls;
  controls.reserve(nt);
  for (const auto& t : trades) {
    Control c = make_control(t, market);
    // The pathwise floating-leg identity holds under the spot measure.
    if (terminal && (t.type == "IRS" || t.type == "CRS" || t.type == "OIS")) c.exact = false;
    controls.push_back(std::move(c));
  }

  std::vector<std::vector<ExerciseRecord>> exercise(nt);
  size_t exercise_memory = 0;
  for (int j = 0; j < nt; ++j) if (routes[j] == "lsm") {
    int n = steps_of(trades[j].maturity);
    exercise_memory += size_t(2 * randoms.pairs) * (n + 1) * 3 * sizeof(double);
  }
  require(exercise_memory <= size_t(512) * 1024 * 1024,
          "조기행사 시뮬레이션 메모리가 너무 큽니다. 경로 수를 줄이거나 트리 엔진을 사용하세요.");
  for (int j = 0; j < nt; ++j) if (routes[j] == "lsm")
    exercise[j].assign(2 * randoms.pairs, make_exercise_record(steps_of(trades[j].maturity)));

  int workers = opt.parallel ? std::min(worker_count(), randoms.pairs) : 1;
  std::vector<Accum> acc(workers);
  for (auto& a : acc) {
    a.stats.resize(nt);
    a.controls.resize(nt);
    a.path = prototype;
    a.l = initial;
    for (int j = 0; j < nt; ++j) {
      a.stats[j].expected.assign(steps + 1, 0);
      a.stats[j].pv_cf.assign(steps + 1, 0);
      a.stats[j].expected_usd.assign(steps + 1, 0);
      a.stats[j].pv_usd.assign(steps + 1, 0);
      if (opt.details) {
        a.controls[j].cash.assign(steps + 1, 0);
        a.controls[j].cash_usd.assign(steps + 1, 0);
      }
    }
    if (opt.details) {
      a.zero_samples.resize(nc * (steps + 1));
    }
  }

  const double sq = std::sqrt(TAU);
  // Use only eigenvalues that are nonzero.
  std::vector<int> factors;
  for (int j = 0; j < nc; ++j) {
    double norm = 0;
    for (int i = 0; i < nc; ++i) norm += std::abs(model.corr_root[i][j]);
    if (norm > 1e-12) factors.push_back(j);
  }

  parallel_for(randoms.pairs, [&](int pair, int worker) {
    auto& a = acc[worker];
    Vec pair_pv(nt, 0), pair_cv(nt, 0);
    for (int anti = 0; anti < 2; ++anti) {
      double sign = anti == 0 ? 1 : -1;
      Path& p = a.path;
      for (int c = 0; c < nc; ++c) if (active[c]) {
        std::copy(initial[c].begin(), initial[c].begin() + curve_steps[c], a.l[c].begin());
        p.deflator[c * (MAX_STEPS + 1)] = 1;
      }
      p.fx[0] = market.fx;
      p.fx_eur[0] = market.eur_fx;
      HybridFX usd_fx(market.usd, market.fx, market.fx_vol, steps);
      HybridFX eur_fx(market.eur, market.eur_fx, market.eur_vol, steps);

      for (int k = 0; k < steps; ++k) {
        int slot = p.snapshot_slot[k];
        if (slot >= 0) {
          for (int c = 0; c < nc; ++c) if (active[c])
            std::copy(a.l[c].begin(), a.l[c].begin() + curve_steps[c],
                      p.snapshots.begin() + (slot * nc + c) * MAX_STEPS);
        }

        const float* rnd = randoms.at(pair, k);
        for (int c = 0; c < nc; ++c) {
          if (!active[c] || k >= curve_steps[c]) continue;
          Vec& l = a.l[c];
          p.fix[c * MAX_STEPS + k] = l[k];

          if (k + 1 < curve_steps[c]) {
            Loadings z{};
            for (int f = 0; f < FACTORS; ++f) {
              double v = 0;
              for (int j : factors) v += model.corr_root[c][j] * double(rnd[j * FACTORS + f]);
              z[f] = sign * v;
            }
            int end = curve_steps[c];
            if (!terminal) {
              Loadings cum{};
              for (int i = k; i < end; ++i) {
                double vol = vols[c][i];
                const auto& load = model.loadings[i];
                double g = TAU * l[i] / (1 + TAU * l[i]) * vol;
                double drift = 0, diffusion = 0;
                for (int f = 0; f < FACTORS; ++f) {
                  cum[f] += g * load[f];
                  drift += load[f] * cum[f];
                  diffusion += load[f] * z[f];
                }
                if (i > k)
                  l[i] *= std::exp((vol * drift - 0.5 * vol * vol) * TAU + vol * sq * diffusion);
              }
            } else {
              Loadings suffix{};
              for (int i = end - 1; i > k; --i) {
                double vol = vols[c][i];
                const auto& load = model.loadings[i];
                double drift = -dot(load, suffix);
                double diffusion = dot(load, z);
                double g = TAU * l[i] / (1 + TAU * l[i]) * vol;
                for (int f = 0; f < FACTORS; ++f) suffix[f] += g * load[f];
                l[i] *= std::exp((vol * drift - 0.5 * vol * vol) * TAU + vol * sq * diffusion);
              }
            }
          }

          if (!terminal) {
            p.deflator[c * (MAX_STEPS + 1) + k + 1] =
                p.deflator[c * (MAX_STEPS + 1) + k] / (1 + TAU * p.fixing(c, k));
          } else {
            int end = curve_steps[c];
            double bond = 1;
            for (int i = k + 1; i < end; ++i) bond /= 1 + TAU * l[i];
            p.deflator[c * (MAX_STEPS + 1) + k + 1] = market.curves[c].df(end * TAU) / bond;
          }
        }
        if (need_fx) {
          double d = p.defl(market.base, k + 1);
          p.fx[k + 1] = usd_fx.advance(k + 1, d, sign * double(rnd[45]));
          p.fx_eur[k + 1] = eur_fx.advance(k + 1, d, sign * double(rnd[46]));
        }
      }

      for (int j = 0; j < nt; ++j) {
        if (routes[j] == "lsm") {
          record_exercise(trades[j], market, p, exercise[j][2 * pair + anti]);
          continue;
        }
        if (routes[j] != "mc") continue;
        PathResult r;
        if (opt.details) {
          a.legs.clear();
          r.legs = &a.legs;
        }
        instruments[j]->price(trades[j], market, p, r);
        require(std::isfinite(r.pv), "시뮬레이션 결과가 유한하지 않습니다. 입력값을 확인하세요.");
        pair_pv[j] += 0.5 * r.pv;
        pair_cv[j] += 0.5 * (control_value(controls[j], p) - controls[j].expected);
        if (opt.details) {
          auto& cs = a.controls[j];
          for (const auto& term : controls[j].terms) {
            double d = p.defl(term.discount, term.time);
            double expected;
            if (term.curve < 0) {
              if (term.curve == -2) {
                d *= p.fx_eur[term.time];
                expected = market.eur_fx * eur_fx.foreign_deflator[term.time];
              } else {
                d *= p.fx[term.time];
                expected = market.fx * usd_defl[term.time];
              }
              cs.cash_usd[term.payment] += term.coefficient * (d - expected);
            } else {
              expected = initial_df[term.discount][term.time];
              cs.cash[term.payment] += term.coefficient * (d - expected);
            }
          }
          auto& st = a.stats[j];
          st.distribution.push_back(r.pv);
          for (const auto& leg : a.legs) {
            if (leg.curve < 0) {
              st.expected_usd[leg.step] += leg.amount;
              st.pv_usd[leg.step] += leg.amount * p.defl(market.base, leg.step);
            } else {
              st.expected[leg.step] += leg.amount;
              st.pv_cf[leg.step] += leg.pv;
            }
          }
        }
      }

      if (opt.details) {
        for (int c = 0; c < nc; ++c) {
          for (int k = 1; k <= steps; ++k) {
            if (k % 4 != 0 && k != steps) continue;
            double rate = k < steps ? p.fixing(c, k) : p.fixing(c, k - 1);
            a.zero_samples[c * (steps + 1) + k].push_back(rate);
          }
        }
      }
    }
    for (int j = 0; j < nt; ++j) {
      a.stats[j].pv += pair_pv[j];
      a.stats[j].se += pair_pv[j] * pair_pv[j];
      auto& cs = a.controls[j];
      cs.sum += pair_cv[j];
      cs.cc += pair_cv[j] * pair_cv[j];
      cs.yc += pair_pv[j] * pair_cv[j];
    }
  }, workers);

  double paths = 2.0 * randoms.pairs;
  for (int j = 0; j < nt; ++j) {
    auto& out = result.trades[j];
    out.expected.assign(steps + 1, 0);
    out.pv_cf.assign(steps + 1, 0);
    out.expected_usd.assign(steps + 1, 0);
    out.pv_usd.assign(steps + 1, 0);
    double sumsq = 0, cs_sum = 0, cs_cc = 0, cs_yc = 0;
    Vec cv_cash(steps + 1, 0), cv_usd(steps + 1, 0);
    for (auto& a : acc) {
      auto& s = a.stats[j];
      auto& cs = a.controls[j];
      cs_sum += cs.sum;
      cs_cc += cs.cc;
      cs_yc += cs.yc;
      if (opt.details) {
        for (int k = 0; k <= steps; ++k) {
          cv_cash[k] += cs.cash[k];
          cv_usd[k] += cs.cash_usd[k];
        }
      }
      out.pv += s.pv;
      sumsq += s.se;
      for (int k = 0; k <= steps; ++k) {
        out.expected[k] += s.expected[k];
        out.pv_cf[k] += s.pv_cf[k];
        out.expected_usd[k] += s.expected_usd[k];
        out.pv_usd[k] += s.pv_usd[k];
      }
      if (opt.details)
        out.distribution.insert(out.distribution.end(), s.distribution.begin(), s.distribution.end());
    }
    double pairs = double(randoms.pairs);
    double my = out.pv / pairs;
    double mc = cs_sum / pairs;
    double vy = sumsq / pairs - my * my;
    double vc = cs_cc / pairs - mc * mc;
    double cov = cs_yc / pairs - my * mc;
    double beta = 0;
    if (controls[j].exact) beta = 1;
    else if (vc > 1e-20) beta = cov / vc;
    out.pv = my - beta * mc;
    if (randoms.pairs > 1) {
      double var = (vy + beta * beta * vc - 2 * beta * cov) * pairs / (pairs - 1);
      out.se = std::sqrt(std::max(0.0, var) / pairs);
      if (controls[j].exact && out.se < 1e-8 * std::max(1.0, trades[j].notional)) out.se = 0;
    }
    for (int k = 0; k <= steps; ++k) {
      out.expected[k] /= paths;
      out.pv_cf[k] = (out.pv_cf[k] - beta * cv_cash[k]) / paths;
      out.expected_usd[k] /= paths;
      out.pv_usd[k] = (out.pv_usd[k] - beta * cv_usd[k]) / paths;
    }
  }

  for (int j = 0; j < nt; ++j) {
    auto& out = result.trades[j];
    if (routes[j] == "lsm") {
      auto e = longstaff_schwartz(trades[j], exercise[j]);
      out.pv = e.pv;
      out.se = e.se;
      out.engine = "LMM Longstaff-Schwartz";
      std::copy(e.expected.begin(), e.expected.end(), out.expected.begin());
      std::copy(e.pv_cf.begin(), e.pv_cf.end(), out.pv_cf.begin());
      if (opt.details) out.distribution = std::move(e.distribution);
    } else if (routes[j] == "analytic" || routes[j] == "tree") {
      const Trade& t = trades[j];
      EngineResult e;
      if (routes[j] == "analytic") {
        e = analytic_price(t, market, model);
      } else {
        int c = registry().get(t.type).discount(t, market);
        HullWhite hw(market.curves[c], market.hw_reversion, hull_white_sigma(market, model));
        HullWhiteTree tree(hw, steps_of(t.maturity));
        e = tree.price(t, market);
      }
      out.pv = e.pv;
      out.se = 0;
      out.engine = e.engine;
      if (opt.details) {
        for (const auto& cf : e.cashflows) {
          if (cf.curve < 0) {
            out.expected_usd[cf.step] += cf.amount;
            out.pv_usd[cf.step] += cf.pv;
          } else {
            out.expected[cf.step] += cf.amount;
            out.pv_cf[cf.step] += cf.pv;
          }
        }
        out.distribution = {e.pv};
      }
    }
    require(std::isfinite(out.pv), "가격평가 결과가 유한하지 않습니다: " + trades[j].id);
  }

  if (opt.details) {
    result.paths_summary.assign(nc, std::vector<std::array<double, 4>>(steps + 1, {0, 0, 0, 0}));
    for (int c = 0; c < nc; ++c) {
      for (int k = 1; k <= steps; ++k) {
        if (k % 4 != 0 && k != steps) continue;
        Vec all;
        for (auto& a : acc) {
          auto& v = a.zero_samples[c * (steps + 1) + k];
          all.insert(all.end(), v.begin(), v.end());
        }
        double mean = 0;
        for (double x : all) mean += x;
        mean /= std::max<size_t>(1, all.size());
        result.paths_summary[c][k] = {mean, quantile(all, .05), quantile(all, .5), quantile(all, .95)};
      }
    }
  }
  return result;
}

}  // namespace ficc
