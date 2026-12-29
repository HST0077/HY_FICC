#pragma once
#include "engines/mc/monte_carlo.hpp"
#include "risk/greeks.hpp"
#include "risk/scenarios.hpp"

namespace ficc {

struct Benchmark {
  bool available = false;
  double value = 0;
  std::string method;
};

inline Benchmark benchmark(const Trade& t, const Market& m, const Model& model) {
  if (!analytic_supported(t)) return {};
  EngineResult e = analytic_price(t, m, model);
  std::string method = "해석적 평가";
  if (t.type == "SWAPTION") method = "SABR Black 가격";
  else if (t.type == "CAP" || t.type == "FLOOR")
    method = m.cap_quote_type == "normal" ? "Bachelier 가격" : "Black 가격";
  return {true, e.pv, method};
}

inline std::vector<HedgeInstrument> make_hedges(const Market& m, const std::vector<Trade>& trades) {
  std::vector<HedgeInstrument> h;
  if (trades.empty()) return h;
  double maxmat = 0;
  bool has_option = false, has_fx = false;
  for (const auto& t : trades) {
    maxmat = std::max(maxmat, t.maturity);
    if (t.type != "IRS" && t.type != "CRS" && t.type != "FX_FORWARD" &&
        t.type != "FRA" && t.type != "BOND" && t.type != "OIS") has_option = true;
    if (registry().get(t.type).fx()) has_fx = true;
  }
  const double unit = 1e9;  // 10억원
  std::set<double> mats;
  for (double x : {1.0, 2.0, 3.0, 5.0, 7.0, 10.0, 15.0, 20.0}) {
    if (x <= maxmat + 1e-9) mats.insert(x);
  }
  mats.insert(maxmat);
  // Keep hedge set reasonably small.
  for (double mat : mats) {
    Trade t;
    t.id = "H-IRS-" + std::to_string(mat);
    t.type = "IRS";
    t.rating = 0;
    t.notional = unit;
    t.direction = 1;
    t.maturity = mat;
    t.fixed = swap_rate(m.curves[m.base], 0, mat);
    t.projection = m.base;
    std::ostringstream os;
    os << mat << "Y IRS";
    h.push_back({t.id, os.str(), "IRS", {t}});
  }
  if (has_option) {
    std::set<std::pair<double, double>> opts;
    for (const auto& t : trades) {
      if (t.type == "SWAPTION") opts.insert({t.expiry, t.maturity});
    }
    if (opts.empty()) {
      double expiry = maxmat >= 2 ? 1.0 : 0.25;
      if (maxmat > expiry) opts.insert({expiry, maxmat});
    }
    // Limit number of option hedges.
    int count = 0;
    for (auto [e, end] : opts) {
      if (++count > 3) break;
      Trade p;
      p.id = "H-OPT";
      p.type = "SWAPTION";
      p.rating = 0;
      p.notional = unit;
      p.direction = 1;
      p.expiry = e;
      p.maturity = end;
      p.fixed = swap_rate(m.curves[m.base], e, end);
      p.projection = m.base;
      p.option = "payer";
      Trade r = p;
      r.option = "receiver";
      std::ostringstream os;
      os << e << "Y×" << (end - e) << "Y 스왑션 스트래들";
      h.push_back({"H-STR-" + std::to_string(count), os.str(), "STRADDLE", {p, r}});
    }
  }
  if (has_fx) {
    std::set<std::pair<bool, double>> fxmats;
    for (const auto& t : trades)
      if (registry().get(t.type).fx()) fxmats.insert({t.eur, t.maturity});
    int count = 0;
    for (auto [eur, mat] : fxmats) {
      if (++count > 6) break;
      Trade f;
      f.id = "H-FX";
      f.type = "FX_FORWARD";
      f.notional = unit;
      f.direction = 1;
      f.maturity = mat;
      f.eur = eur;
      f.fx_initial = m.foreign_spot(eur);
      f.fixed = f.fx_initial * m.foreign_curve(eur).df(mat) / m.curves[m.base].df(mat);
      std::ostringstream os;
      os << mat << (eur ? "Y EUR/KRW 외환선도" : "Y USD/KRW 외환선도");
      h.push_back({"H-FX-" + std::to_string(count), os.str(), "FX_FORWARD", {f}});
    }
  }
  return h;
}

// Shift a swaption smile by a Black volatility amount, converting normal quotes first.
inline void bump_smile(Smile& s, const Calibration& c, double change) {
  if (s.normal) {
    s.vols = c.quote.vols;
    s.normal = false;
  }
  for (double& v : s.vols) v = std::max(0.00001, v + change);
}

inline Json analyze(const Json& input) {
  auto started = std::chrono::steady_clock::now();
  Market market = parse_market(input["market"]);
  Settings settings;
  if (input.has("settings")) {
    const auto& s = input["settings"];
    double paths = s.get("paths", 1000);
    double seed = s.get("seed", 42);
    require(paths >= 100 && paths <= 10000 && std::floor(paths) == paths && int(paths) % 2 == 0,
            "시뮬레이션 경로는 100~10,000 사이의 짝수여야 합니다.");
    require(seed >= 0 && seed <= 2147483647 && std::floor(seed) == seed, "시드는 0 이상의 정수여야 합니다.");
    settings.paths = int(paths);
    settings.seed = uint64_t(seed);
    if (s.has("risk")) {
      require(s["risk"].type == Json::Bool, "risk는 true 또는 false여야 합니다.");
      settings.risk = s["risk"].b;
    }
    settings.measure = s.getstr("measure", "spot");
    settings.random = s.getstr("random", "pseudo");
    settings.pricing_mode = s.getstr("pricing_mode", "lmm");
    require(settings.measure == "spot" || settings.measure == "terminal", "측도는 spot 또는 terminal이어야 합니다.");
    require(settings.random == "pseudo" || settings.random == "sobol", "난수는 pseudo 또는 sobol이어야 합니다.");
    require(settings.pricing_mode == "lmm" || settings.pricing_mode == "hybrid", "평가 모드는 lmm 또는 hybrid여야 합니다.");
  }

  std::vector<Trade> portfolio;
  std::set<std::string> ids;
  require(input["trades"].arr().size() <= 100, "거래는 최대 100개까지 지원합니다.");
  for (const auto& j : input["trades"].arr()) {
    Trade t = parse_trade(j, market);
    require(ids.insert(t.id).second, "중복된 거래 ID: " + t.id);
    if (t.enabled) portfolio.push_back(t);
  }

  Model model = build_model(market);
  std::vector<HedgeInstrument> hedges;
  if (settings.risk) hedges = make_hedges(market, portfolio);

  std::vector<Trade> all = portfolio;
  std::vector<std::vector<int>> hedge_indices;
  for (const auto& h : hedges) {
    std::vector<int> idx;
    for (const auto& leg : h.legs) {
      idx.push_back(int(all.size()));
      all.push_back(leg);
    }
    hedge_indices.push_back(idx);
  }
  int np = int(portfolio.size()), nt = int(all.size());
  int horizon = 0;
  for (const auto& t : all) horizon = std::max(horizon, steps_of(t.maturity));
  Randoms randoms = make_randoms(settings, horizon);
  SimResult base = simulate(market, model, all, randoms, {true, true, settings});

  auto aggregate = [&](const Vec& v) {
    Vec out(np + int(hedges.size()), 0);
    for (int i = 0; i < np; ++i) out[i] = v[i];
    for (size_t h = 0; h < hedges.size(); ++h)
      for (int i : hedge_indices[h]) out[np + h] += v[i];
    return out;
  };
  auto values = [&](const SimResult& r) {
    Vec v(nt, 0);
    for (int i = 0; i < nt; ++i) v[i] = r.trades[i].pv;
    return aggregate(v);
  };
  Vec bv = values(base);
  int na = np + int(hedges.size());

  std::vector<Scenario> scenarios;
  auto add_scenario = [&](std::string name, std::string kind, int index, double amount, Market m, int curve = -1) {
    scenarios.push_back({std::move(name), std::move(kind), index, curve, amount, std::move(m)});
  };

  const double bump = 0.0010;  // 10 bp central bump, normalized to 1 bp
  if (settings.risk && np > 0) {
    for (int sign : {1, -1}) {
      Market m = market;
      for (auto& c : m.curves) shift_curve(c, sign * bump);
      add_scenario("parallel", "parallel", -1, sign, std::move(m));
    }
    for (size_t k = 0; k < market.tenors.size(); ++k) {
      for (int sign : {1, -1}) {
        Market m = market;
        for (auto& c : m.curves) c.zeros[k] += sign * bump;
        add_scenario("key", "key", int(k), sign, std::move(m));
      }
    }
    // One credit or auxiliary curve, one tenor: same 10 bp central bump as DV01.
    for (size_t c = 0; c < market.curves.size(); ++c) {
      for (size_t k = 0; k < market.tenors.size(); ++k) {
        for (int sign : {1, -1}) {
          Market m = market;
          m.curves[c].zeros[k] += sign * bump;
          add_scenario("pv01", "pv01", int(k), sign, std::move(m), int(c));
        }
      }
    }
    std::set<int> used;
    for (const auto& t : portfolio) used.insert(t.rating);
    for (int c : used) {
      if (c == 0 || c >= 13) continue;
      Market m = market;
      shift_curve(m.curves[c], bump);
      add_scenario("credit", "credit", c, 1, std::move(m));
    }
    {
      Market m = market;
      for (size_t c = 1; c < 13; ++c) shift_curve(m.curves[c], bump);
      add_scenario("credit_all", "credit_all", -1, 1, std::move(m));
    }
    for (int sign : {1, -1}) {
      Market m = market;
      for (size_t i = 0; i < m.smiles.size(); ++i)
        bump_smile(m.smiles[i], model.cal[i], sign * 0.01);
      // Shift cap/floor quotes by an equivalent amount.
      for (size_t i = 0; i < m.cap_vols.size(); ++i)
        for (size_t j = 0; j < m.cap_vols[i].size(); ++j) {
          double change = 0.01;
          if (m.cap_quote_type == "normal") {
            int k = std::min(MAX_STEPS - 1, steps_of(m.cap_expiries[i]));
            change *= std::max(0.0001, market.curves[market.base].forward(k));
          }
          m.cap_vols[i][j] = std::max(0.000001, m.cap_vols[i][j] + sign * change);
        }
      add_scenario("vega", "vega", -1, sign, std::move(m));
    }
    for (size_t i = 0; i < market.smiles.size(); ++i) {
      Market m = market;
      bump_smile(m.smiles[i], model.cal[i], 0.01);
      add_scenario("vega_bucket", "vega_bucket", int(i), 1, std::move(m));
    }
    bool fx = false;
    for (const auto& t : all) fx = fx || registry().get(t.type).fx();
    if (fx) {
      for (int sign : {1, -1}) {
        Market m = market;
        m.fx *= 1 + sign * 0.01;
        add_scenario("fx", "fx", -1, sign, std::move(m));
      }
      bool eur = false;
      for (const auto& t : all) eur = eur || (t.eur && registry().get(t.type).fx());
      if (eur) {
        for (int sign : {1, -1}) {
          Market m = market;
          m.eur_fx *= 1 + sign * 0.01;
          add_scenario("eur", "eur", -1, sign, std::move(m));
        }
      }
    }
    for (double shock : parallel_shocks()) {
      Market m = market;
      for (auto& c : m.curves) shift_curve(c, shock * 0.0001);
      add_scenario("stress", "stress", -1, shock, std::move(m));
    }
    add_scenario("steepener", "steepener", -1, 50, slope_market(market, 50));
    add_scenario("flattener", "flattener", -1, -50, slope_market(market, -50));
  }

  std::vector<Vec> scenario_values(scenarios.size());
  std::vector<std::string> scenario_errors(scenarios.size());
  // Parallelize independent scenarios to avoid nested thread pools.
  parallel_for(int(scenarios.size()), [&](int i, int) {
    try {
      const auto& s = scenarios[i];
      Model bumped;
      const Model* mm = &model;
      if (s.kind == "vega" || s.kind == "vega_bucket") {
        // Recalibration is required because the quoted swaption surface changed.
        bumped = build_model(s.market);
        mm = &bumped;
      } else if (s.kind != "fx") {
        // Forward volatilities are held fixed under rate bumps (sticky calibrated forward vol).
        // This avoids recalibration noise in rate sensitivities.
      }
      SimResult r = simulate(s.market, *mm, all, randoms, {false, false, settings});
      scenario_values[i] = values(r);
    } catch (const std::exception& e) {
      scenario_errors[i] = e.what();
    }
  });

  auto find_scenario = [&](const std::string& kind, int index, double amount, int curve = -1) -> int {
    for (size_t i = 0; i < scenarios.size(); ++i)
      if (scenarios[i].kind == kind && scenarios[i].index == index && scenarios[i].amount == amount &&
          scenarios[i].curve == curve)
        return int(i);
    return -1;
  };
  auto central = [&](const std::string& kind, int index, double divisor, int curve = -1) {
    Vec out(na, 0);
    int up = find_scenario(kind, index, 1, curve), down = find_scenario(kind, index, -1, curve);
    if (up < 0 || down < 0) return out;
    if (!scenario_errors[up].empty() || !scenario_errors[down].empty()) {
      throw std::runtime_error("위험 민감도 계산 실패: " +
                               (scenario_errors[up].empty() ? scenario_errors[down] : scenario_errors[up]));
    }
    for (int j = 0; j < na; ++j)
      out[j] = (scenario_values[up][j] - scenario_values[down][j]) / divisor;
    return out;
  };

  double bp = bump / 0.0001;
  Vec delta = central("parallel", -1, 2 * bp);
  Vec gamma(na, 0), vega = central("vega", -1, 2), fxdelta = central("fx", -1, 2);
  int pu = find_scenario("parallel", -1, 1), pd = find_scenario("parallel", -1, -1);
  if (pu >= 0 && pd >= 0)
    for (int j = 0; j < na; ++j)
      gamma[j] = (scenario_values[pu][j] - 2 * bv[j] + scenario_values[pd][j]) / (bp * bp);

  Mat key(market.tenors.size(), Vec(na, 0));
  for (size_t k = 0; k < market.tenors.size(); ++k)
    key[k] = central("key", int(k), 2 * bp);

  // pv01[curve][tenor][trade]: value change for a 1 bp rise of that curve tenor.
  std::vector<Mat> pv01(market.curves.size(), Mat(market.tenors.size(), Vec(na, 0)));
  if (settings.risk && np > 0) {
    for (size_t c = 0; c < market.curves.size(); ++c)
      for (size_t k = 0; k < market.tenors.size(); ++k)
        pv01[c][k] = central("pv01", int(k), 2 * bp, int(c));
  }

  Vec eurdelta = central("eur", -1, 2);
  Mat vega_buckets(market.smiles.size(), Vec(na, 0));
  for (size_t i = 0; i < scenarios.size(); ++i) {
    if (scenarios[i].kind != "vega_bucket") continue;
    if (!scenario_errors[i].empty())
      throw std::runtime_error("구간별 베가 계산 실패: " + scenario_errors[i]);
    for (int j = 0; j < na; ++j)
      vega_buckets[scenarios[i].index][j] = scenario_values[i][j] - bv[j];
  }
  Vec credit(na, 0);
  Mat credit_by_curve(market.curves.size(), Vec(na, 0));
  for (size_t i = 0; i < scenarios.size(); ++i) {
    const auto& s = scenarios[i];
    if (s.kind == "credit" || s.kind == "credit_all") {
      if (!scenario_errors[i].empty()) throw std::runtime_error("신용 민감도 계산 실패: " + scenario_errors[i]);
      for (int j = 0; j < na; ++j) {
        double v = (scenario_values[i][j] - bv[j]) / bp;
        if (s.kind == "credit") credit_by_curve[s.index][j] = v;
        else credit[j] = v;
      }
    }
  }

  auto portfolio_sum = [&](const Vec& v) {
    double s = 0;
    for (int i = 0; i < np; ++i) s += v[i];
    return s;
  };

  // Hedge optimization over key-rate, vega and FX exposures.
  int nh = int(hedges.size());
  Vec hedge_x(nh, 0);
  struct RiskRow { Vec v; double weight; };
  std::vector<RiskRow> rows;
  for (const auto& k : key) rows.push_back({k, 1.0});
  // One volatility point is weighted as 10 bp of parallel rate risk.
  rows.push_back({vega, 0.1});
  // 1% FX move is weighted as 10 bp of parallel rate risk.
  rows.push_back({fxdelta, 0.1});
  rows.push_back({eurdelta, 0.1});
  // Include full-revaluation stress losses to account for nonlinear exposures.
  for (size_t i = 0; i < scenarios.size(); ++i) {
    if (scenarios[i].kind != "stress" || !scenario_errors[i].empty()) continue;
    Vec change(na);
    for (int j = 0; j < na; ++j) change[j] = scenario_values[i][j] - bv[j];
    rows.push_back({change, 0.01});
  }

  if (nh > 0) {
    Mat a(nh, Vec(nh, 0));
    Vec rhs(nh, 0);
    for (const auto& row : rows) {
      double target = portfolio_sum(row.v);
      double w = row.weight * row.weight;
      for (int i = 0; i < nh; ++i) {
        rhs[i] -= w * row.v[np + i] * target;
        for (int j = 0; j < nh; ++j)
          a[i][j] += w * row.v[np + i] * row.v[np + j];
      }
    }
    double scale = 0;
    for (int i = 0; i < nh; ++i) scale = std::max(scale, a[i][i]);
    for (int i = 0; i < nh; ++i) a[i][i] += std::max(scale * 2e-4, 1e-8);
    hedge_x = solve(a, rhs);
    // Round suggested notionals to KRW 10 million.
    for (double& x : hedge_x) {
      x = std::round(x * 100.0) / 100.0;
      if (std::abs(x) < 0.01) x = 0;
    }
  }

  auto after = [&](const Vec& v) {
    double s = portfolio_sum(v);
    for (int h = 0; h < nh; ++h) s += hedge_x[h] * v[np + h];
    return s;
  };

  Json out = Json::object();
  out["engine"] = "C++17";
  Json trades_out = Json::array();
  int nc = int(market.curves.size());
  Mat mapped(nc + 2, Vec(market.tenors.size(), 0));
  Mat mapped_pv(nc + 2, Vec(market.tenors.size(), 0));

  auto map_cashflow = [&](int curve, double time, double amount, double pv) {
    int row = curve == -1 ? nc : curve == -2 ? nc + 1 : curve;
    const Vec& ts = market.tenors;
    if (time <= ts.front()) {
      mapped[row].front() += amount;
      mapped_pv[row].front() += pv;
    } else if (time >= ts.back()) {
      mapped[row].back() += amount;
      mapped_pv[row].back() += pv;
    } else {
      size_t j = size_t(std::upper_bound(ts.begin(), ts.end(), time) - ts.begin());
      double w = (time - ts[j - 1]) / (ts[j] - ts[j - 1]);
      mapped[row][j - 1] += (1 - w) * amount;
      mapped[row][j] += w * amount;
      mapped_pv[row][j - 1] += (1 - w) * pv;
      mapped_pv[row][j] += w * pv;
    }
  };

  Vec total_cf(horizon + 1, 0), total_pv_cf(horizon + 1, 0);
  for (int i = 0; i < np; ++i) {
    const Trade& t = portfolio[i];
    const auto& ins = registry().get(t.type);
    const auto& st = base.trades[i];
    Json j = Json::object();
    j["id"] = t.id;
    j["name"] = t.name;
    j["type"] = t.type;
    j["rating"] = market.ratings[t.rating];
    j["discount_curve"] = market.ratings[ins.discount(t, market)];
    j["projection_curve"] = market.ratings[t.type == "OIS" ? OIS::index(t, market) : t.projection];
    j["book"] = t.book;
    j["pricing_engine"] = st.engine;
    j["eur_fx_delta"] = eurdelta[i];
    j["par_rate"] = par_rate(t, market);
    CarryRisk daily{0, 0, 0}, quarterly_carry{0, 0, 0};
    if (settings.risk) {
      daily = carry_risk(t, market, model, st, vega[i], 1.0 / 365);
      quarterly_carry = carry_risk(t, market, model, st, vega[i], 0.25);
    }
    j["theta"] = daily.theta;
    j["carry"] = daily.carry;
    j["rolldown"] = daily.rolldown;
    j["carry_3m"] = quarterly_carry.carry;
    j["rolldown_3m"] = quarterly_carry.rolldown;
    j["cashflow_note"] = selected_engine(t, settings) == "tree"
        ? (t.type == "CALLABLE_NOTE"
            ? "트리 평가: 현금흐름은 조기상환이 없다고 가정한 계약상 예상 흐름입니다."
            : "트리 평가: 옵션 가치를 최초 행사일의 등가 현금흐름으로 표시합니다.")
        : "";
    j["notional"] = t.notional;
    j["pv"] = st.pv;
    j["standard_error"] = st.se;
    Benchmark b = benchmark(t, market, model);
    j["benchmark"] = b.available ? Json(b.value) : Json();
    j["benchmark_method"] = b.method;
    j["delta"] = delta[i];
    j["gamma"] = gamma[i];
    j["vega"] = vega[i];
    j["credit"] = credit[i];
    j["fx_delta"] = fxdelta[i];

    Json cfs = Json::array();
    for (int k = 0; k <= steps_of(t.maturity); ++k) {
      if (k == 0 && !(t.type == "FRA" && t.expiry == 0)) continue;
      double amount = st.expected[k] + st.expected_usd[k];
      double pv = st.pv_cf[k] + st.pv_usd[k];
      if (t.type == "SWAPTION" && k != steps_of(t.expiry)) continue;
      if (t.type == "FRA" && k != steps_of(t.expiry)) continue;
      if ((t.type == "OIS" || t.type == "BERMUDAN") &&
          std::abs(amount) < 1e-12 && std::abs(pv) < 1e-12) continue;
      Json cf = Json::object();
      cf["time"] = k * TAU;
      cf["date"] = Date::parse(market.valuation_date).add_months(k * 3).str();
      cf["domestic"] = st.expected[k];
      cf["foreign_krw"] = st.expected_usd[k];
      cf["amount"] = amount;
      cf["pv"] = pv;
      cf["discount_factor"] = market.curves[ins.discount(t, market)].df(k * TAU);
      cf["initial_forward"] = market.curves[t.projection].forward(std::max(0, k - 1));
      cfs.push(cf);
      int mapping_curve = (t.type == "BOND" || ins.discount(t, market) != market.base)
                              ? t.rating : t.projection;
      if (t.type == "OIS") mapping_curve = OIS::index(t, market);
      map_cashflow(mapping_curve, k * TAU, st.expected[k], st.pv_cf[k]);
      if (ins.fx()) map_cashflow(t.eur ? -2 : -1, k * TAU, st.expected_usd[k], st.pv_usd[k]);
      total_cf[k] += amount;
      total_pv_cf[k] += pv;
    }
    j["cashflows"] = cfs;

    double center = (t.type == "SWAPTION" || t.type == "BERMUDAN")
                        ? swap_rate(market.curves[t.projection], t.expiry, t.maturity)
                        : market.curves[t.projection].forward(0);
    Json profile = Json::object();
    profile["label"] = ins.profile_label();
    profile["reference"] = center;
    Vec xs, ys;
    for (int q = -10; q <= 10; ++q) {
      double x = center + q * 0.003;
      xs.push_back(x);
      ys.push_back(ins.profile(t, market, x));
    }
    profile["rates"] = Json::from(xs);
    profile["values"] = Json::from(ys);
    j["profile"] = profile;

    Json dist = Json::object();
    dist["p05"] = quantile(st.distribution, .05);
    dist["p50"] = quantile(st.distribution, .5);
    dist["p95"] = quantile(st.distribution, .95);
    double lo = dist["p05"].num(), hi = dist["p95"].num();
    // Histogram over the full range.
    if (!st.distribution.empty()) {
      auto mm = std::minmax_element(st.distribution.begin(), st.distribution.end());
      lo = *mm.first;
      hi = *mm.second;
    }
    int bins = 20;
    Vec counts(bins, 0), centers(bins, 0);
    double width = hi > lo ? (hi - lo) / bins : 1;
    for (int bidx = 0; bidx < bins; ++bidx) centers[bidx] = lo + (bidx + .5) * width;
    for (double v : st.distribution) {
      int idx = int((v - lo) / width);
      idx = std::clamp(idx, 0, bins - 1);
      counts[idx] += 1;
    }
    dist["centers"] = Json::from(centers);
    dist["counts"] = Json::from(counts);
    j["distribution"] = dist;
    trades_out.push(j);
  }
  out["trades"] = trades_out;

  Json summary = Json::object();
  summary["pv"] = portfolio_sum(bv);
  summary["delta"] = portfolio_sum(delta);
  summary["gamma"] = portfolio_sum(gamma);
  summary["vega"] = portfolio_sum(vega);
  summary["credit"] = portfolio_sum(credit);
  summary["fx_delta"] = portfolio_sum(fxdelta);
  summary["count"] = np;
  double notional = 0;
  for (const auto& t : portfolio) notional += t.notional;
  summary["notional"] = notional;
  out["summary"] = summary;
  for (const std::string keyname : {"theta", "carry", "rolldown", "carry_3m", "rolldown_3m"}) {
    double sum = 0;
    for (const auto& t : out["trades"].arr()) sum += t[keyname].num();
    out["summary"][keyname] = sum;
  }
  out["summary"]["eur_fx_delta"] = portfolio_sum(eurdelta);

  Json cash = Json::array();
  for (int k = 1; k <= horizon; ++k) {
    Json c = Json::object();
    c["time"] = k * TAU;
    c["amount"] = total_cf[k];
    c["pv"] = total_pv_cf[k];
    cash.push(c);
  }
  out["cashflows"] = cash;

  Json mapping = Json::array();
  for (int c = 0; c <= nc + 1; ++c) {
    Json row = Json::object();
    row["curve"] = c == nc ? "USD" : c == nc + 1 ? "EUR" : market.ratings[c];
    row["amounts"] = Json::from(mapped[c]);
    row["pv"] = Json::from(mapped_pv[c]);
    mapping.push(row);
  }
  out["cashflow_mapping"] = mapping;

  Json kr = Json::array();
  for (size_t k = 0; k < key.size(); ++k) {
    Json row = Json::object();
    row["tenor"] = market.tenors[k];
    row["before"] = portfolio_sum(key[k]);
    row["after"] = after(key[k]);
    Vec per(np);
    for (int i = 0; i < np; ++i) per[i] = key[k][i];
    row["trades"] = Json::from(per);
    kr.push(row);
  }
  out["key_rates"] = kr;

  Json pv01_rows = Json::array();
  Vec pv01_columns(market.tenors.size(), 0);
  double pv01_total = 0;
  for (size_t c = 0; c < market.curves.size(); ++c) {
    Json row = Json::object();
    row["curve"] = market.ratings[c];
    row["credit"] = c < 13;
    Vec values(market.tenors.size(), 0);
    double row_total = 0;
    for (size_t k = 0; k < market.tenors.size(); ++k) {
      values[k] = settings.risk && np > 0 ? portfolio_sum(pv01[c][k]) : 0;
      row_total += values[k];
      pv01_columns[k] += values[k];
    }
    pv01_total += row_total;
    row["values"] = Json::from(values);
    row["total"] = row_total;
    pv01_rows.push(row);
  }
  Json pv01_out = Json::object();
  pv01_out["unit"] = "KRW";
  pv01_out["bump_bp"] = 1;
  Json ratings = Json::array();
  for (size_t c = 0; c < market.ratings.size() && c < 13; ++c) ratings.push(Json(market.ratings[c]));
  pv01_out["ratings"] = ratings;
  pv01_out["tenors"] = Json::from(market.tenors);
  pv01_out["rows"] = pv01_rows;
  pv01_out["column_totals"] = Json::from(pv01_columns);
  pv01_out["total"] = pv01_total;
  out["pv01"] = pv01_out;

  Json credits = Json::array();
  for (int c = 0; c < nc; ++c) {
    Json row = Json::object();
    row["rating"] = market.ratings[c];
    row["before"] = portfolio_sum(credit_by_curve[c]);
    row["after"] = after(credit_by_curve[c]);
    credits.push(row);
  }
  out["credit_risks"] = credits;

  Json hj = Json::array();
  double hedge_cost = 0;
  for (int h = 0; h < nh; ++h) {
    const auto& ins = hedges[h];
    Json j = Json::object();
    j["id"] = ins.id;
    j["name"] = ins.name;
    j["kind"] = ins.kind;
    j["notional"] = hedge_x[h] * ins.legs[0].notional;
    j["maturity"] = ins.legs[0].maturity;
    j["expiry"] = ins.legs[0].expiry;
    j["fixed"] = ins.legs[0].fixed;
    j["fx_initial"] = ins.legs[0].fx_initial;
    j["value"] = hedge_x[h] * bv[np + h];
    j["unit_notional"] = ins.legs[0].notional;
    j["unit_value"] = bv[np + h];
    j["currency"] = ins.legs[0].eur ? "EUR" : "USD";
    Vec unit_keys;
    for (const auto& k : key) unit_keys.push_back(k[np + h]);
    j["unit_key_rates"] = Json::from(unit_keys);
    j["unit_delta"] = delta[np + h];
    j["unit_gamma"] = gamma[np + h];
    j["unit_vega"] = vega[np + h];
    j["unit_fx_delta"] = fxdelta[np + h];
    j["unit_eur_fx_delta"] = eurdelta[np + h];
    hedge_cost += hedge_x[h] * bv[np + h];
    hj.push(j);
  }
  out["hedges"] = hj;
  Json hs = Json::object();
  hs["delta_before"] = portfolio_sum(delta);
  hs["delta_after"] = after(delta);
  hs["gamma_before"] = portfolio_sum(gamma);
  hs["gamma_after"] = after(gamma);
  hs["vega_before"] = portfolio_sum(vega);
  hs["vega_after"] = after(vega);
  hs["fx_before"] = portfolio_sum(fxdelta);
  hs["fx_after"] = after(fxdelta);
  hs["credit_before"] = portfolio_sum(credit);
  hs["credit_after"] = after(credit);
  hs["hedge_value"] = hedge_cost;
  hs["eur_before"] = portfolio_sum(eurdelta);
  hs["eur_after"] = after(eurdelta);
  out["hedge_summary"] = hs;

  Json stresses = Json::array();
  auto stress_output = [&](const std::string& kind, double shock, const std::string& label) {
    Json j = Json::object();
    j["shock_bp"] = shock;
    j["kind"] = kind;
    j["label"] = label;
    Vec change(na, 0);
    if (kind != "base") {
      int idx = find_scenario(kind, -1, shock);
      if (idx < 0) return;
      if (!scenario_errors[idx].empty()) {
        j["available"] = false;
        j["error"] = scenario_errors[idx];
        stresses.push(j);
        return;
      }
      for (int k = 0; k < na; ++k) change[k] = scenario_values[idx][k] - bv[k];
    }
    j["available"] = true;
    j["before"] = portfolio_sum(change);
    j["after"] = after(change);
    j["trades"] = Json::from(Vec(change.begin(), change.begin() + np));
    j["hedge_units"] = Json::from(Vec(change.begin() + np, change.end()));
    stresses.push(j);
  };
  for (double shock : {-200.0, -150.0, -100.0, -50.0, -25.0, 0.0, 25.0, 50.0, 100.0, 150.0, 200.0}) {
    std::ostringstream label;
    label << (shock > 0 ? "+" : "") << shock << "bp";
    stress_output(shock == 0 ? "base" : "stress", shock, label.str());
  }
  stress_output("steepener", 50, "스티프닝");
  stress_output("flattener", -50, "플래트닝");
  out["stress"] = stresses;

  Json calibration = Json::array();
  for (size_t i = 0; i < model.cal.size(); ++i) {
    const auto& c = model.cal[i];
    Json j = Json::object();
    j["expiry"] = c.quote.expiry;
    j["tenor"] = c.quote.tenor;
    j["forward"] = c.forward;
    j["alpha"] = c.sabr.alpha;
    j["beta"] = c.sabr.beta;
    j["rho"] = c.sabr.rho;
    j["nu"] = c.sabr.nu;
    j["rmse"] = c.rmse;
    j["strikes"] = Json::from(c.strikes);
    j["market_vols"] = Json::from(c.quote.vols);
    j["fitted_vols"] = Json::from(c.fitted);
    j["sabr_atm"] = c.sabr.vol(c.forward, c.forward, c.quote.expiry);
    j["lmm_atm"] = model.rebonato[i] > 0 ? Json(model.rebonato[i]) : Json();
    double atm = j["sabr_atm"].num();
    j["normal_atm"] = implied_normal(black(c.forward, c.forward, atm, c.quote.expiry, true),
                                    c.forward, c.forward, c.quote.expiry, true);
    j["vega"] = portfolio_sum(vega_buckets[i]);
    j["vega_after"] = after(vega_buckets[i]);
    j["vega_trades"] = Json::from(Vec(vega_buckets[i].begin(), vega_buckets[i].begin() + np));
    calibration.push(j);
  }
  out["calibration"] = calibration;
  out["lmm_rmse"] = model.lmm_rmse;

  Json forwards = Json::array();
  int display_steps = std::max(horizon, 4);
  for (int k = 0; k < display_steps; ++k) {
    Json j = Json::object();
    j["start"] = k * TAU;
    j["end"] = (k + 1) * TAU;
    j["volatility"] = model.forward_vol[k];
    Vec rates, dfs;
    for (int c = 0; c < nc; ++c) {
      rates.push_back(market.curves[c].forward(k));
      dfs.push_back(market.curves[c].df((k + 1) * TAU));
    }
    j["forwards"] = Json::from(rates);
    j["discount_factors"] = Json::from(dfs);
    forwards.push(j);
  }
  out["forwards"] = forwards;

  Json simulation = Json::array();
  if (np > 0) {
    for (int c = 0; c < nc; ++c) {
      Json row = Json::object();
      row["rating"] = market.ratings[c];
      Json points = Json::array();
      for (int k = 1; k <= horizon; ++k) {
        if (k % 4 != 0 && k != horizon) continue;
        const auto& s = base.paths_summary[c][k];
        Json p = Json::object();
        p["time"] = k * TAU;
        p["mean"] = s[0];
        p["p05"] = s[1];
        p["p50"] = s[2];
        p["p95"] = s[3];
        points.push(p);
      }
      row["points"] = points;
      simulation.push(row);
    }
  }
  out["simulation"] = simulation;

  Json warnings = Json::array();
  double max_rmse = 0;
  for (const auto& c : model.cal) max_rmse = std::max(max_rmse, c.rmse);
  if (max_rmse > 0.01) warnings.push("일부 SABR 스마일의 캘리브레이션 오차가 1 변동성 포인트를 초과합니다.");
  if (model.lmm_rmse > 0.02) warnings.push("LMM과 SABR ATM 변동성 간 근사 오차가 2 변동성 포인트를 초과합니다.");
  for (size_t i = 0; i < scenarios.size(); ++i)
    if (scenarios[i].kind == "stress" && !scenario_errors[i].empty())
      warnings.push("일부 스트레스 시나리오를 계산하지 못했습니다: " + scenario_errors[i]);
  out["warnings"] = warnings;
  out["measure"] = settings.measure;
  out["random"] = settings.random;
  out["pricing_mode"] = settings.pricing_mode;
  out["discount_curve"] = market.ratings[market.base];
  out["hw_sigma"] = hull_white_sigma(market, model);
  out["hw_reversion"] = market.hw_reversion;
#ifdef _OPENMP
  out["parallel"] = "OpenMP";
#else
  out["parallel"] = "std::thread";
#endif
  Json cap_surface = Json::array();
  for (size_t i = 0; i < market.cap_expiries.size(); ++i) {
    for (size_t j = 0; j < market.cap_strikes.size(); ++j) {
      double expiry = market.cap_expiries[i], strike = market.cap_strikes[j];
      int k = std::min(MAX_STEPS - 1, steps_of(expiry));
      double f = market.curves[market.base].forward(k);
      double q = market.cap_vols[i][j];
      Json c = Json::object();
      c["expiry"] = expiry;
      c["strike"] = strike;
      c["forward"] = f;
      if (market.cap_quote_type == "normal") {
        c["normal"] = q;
        c["black"] = implied_black(bachelier(f, strike, q, expiry, true), f, strike, expiry, true);
      } else {
        c["black"] = q;
        c["normal"] = implied_normal(black(f, strike, q, expiry, true), f, strike, expiry, true);
      }
      cap_surface.push(c);
    }
  }
  out["capfloor"] = cap_surface;
  out["elapsed_ms"] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  out["paths"] = settings.paths;
  out["seed"] = double(settings.seed);
  return out;
}

}  // namespace ficc
