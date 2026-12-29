#pragma once
#include "market/vol/sabr.hpp"
#include "core/date/date.hpp"

namespace ficc {
struct Market {
  Vec tenors;
  std::vector<std::string> ratings;
  std::vector<Curve> curves;
  Mat corr;
  std::vector<Smile> smiles;
  double beta = 0.5;
  double fx = 1380, fx_vol = 0.1, basis = 0;
  Curve usd;
  Vec vol_multipliers;
  Mat sim_corr;
  int base = 0;
  std::string valuation_date = "2026-12-28";
  Curve eur, euribor, crs_basis_curve, eur_basis_curve;
  double eur_fx = 1500, eur_vol = 0.10;
  double hw_reversion = 0.03, hw_sigma = 0;
  Vec cap_expiries, cap_strikes;
  Mat cap_vols;
  std::string cap_quote_type = "black";

  double basis_at(int k, bool is_eur = false) const {
    const Curve& c = is_eur ? eur_basis_curve : crs_basis_curve;
    if (!c.tenors.empty()) return c.zero((k + 1) * TAU);
    return is_eur ? 0.0 : basis;
  }
  const Curve& foreign_curve(bool is_eur) const { return is_eur ? eur : usd; }
  const Curve& foreign_projection(bool is_eur) const {
    return is_eur && !euribor.tenors.empty() ? euribor : foreign_curve(is_eur);
  }
  double foreign_spot(bool is_eur) const { return is_eur ? eur_fx : fx; }

  int index(const std::string& r) const {
    auto it = std::find(ratings.begin(), ratings.end(), r);
    if (it == ratings.end()) throw std::runtime_error("알 수 없는 신용등급: " + r);
    return int(it - ratings.begin());
  }
};

inline double annuity(const Curve& c, double start, double end) {
  double a = 0;
  int s = int(std::lround(start / TAU)), e = int(std::lround(end / TAU));
  for (int k = s; k < e; ++k) a += TAU * c.df((k + 1) * TAU);
  return a;
}
inline double swap_rate(const Curve& c, double start, double end) {
  return (c.df(start) - c.df(end)) / annuity(c, start, end);
}
inline bool quarterly(double x) {
  return std::abs(x / TAU - std::round(x / TAU)) < 1e-8;
}

inline Market parse_market(const Json& j) {
  Market m;
  m.tenors = j["tenors"].nums();
  require(m.tenors.size() >= 2 && m.tenors.size() <= 20, "테너는 2~20개여야 합니다.");
  for (size_t i = 0; i < m.tenors.size(); ++i) {
    require(m.tenors[i] > 0 && m.tenors[i] <= 50, "테너는 0년 초과 50년 이하여야 합니다.");
    if (i) require(m.tenors[i] > m.tenors[i - 1], "테너는 오름차순이어야 합니다.");
  }
  auto read_curve = [&](const Vec& z) {
    require(z.size() == m.tenors.size(), "커브의 금리 개수가 테너 개수와 다릅니다.");
    for (double x : z) require(x > -0.05 && x < 0.5, "금리는 -5% 초과, 50% 미만이어야 합니다.");
    return Curve{m.tenors, z};
  };
  std::set<std::string> seen;
  for (const auto& c : j["curves"].arr()) {
    std::string r = c["rating"].str();
    require(!r.empty() && seen.insert(r).second, "신용등급이 비어 있거나 중복되었습니다.");
    m.ratings.push_back(r);
    m.curves.push_back(read_curve(c["zeros"].nums()));
    double mult = c.get("vol_multiplier", 1);
    require(mult > 0 && mult <= 5, "변동성 배수는 0 초과 5 이하여야 합니다.");
    m.vol_multipliers.push_back(mult);
  }
  require(m.curves.size() == 13, "신용등급별 수익률 곡선은 13개여야 합니다.");
  require(m.ratings[0] == "KTB", "첫 번째 커브는 기준 할인 커브 KTB여야 합니다.");
  for (const auto& row : j["correlation"].arr()) m.corr.push_back(row.nums());
  require(m.corr.size() == 13, "상관계수 행렬은 13×13이어야 합니다.");
  for (int i = 0; i < 13; ++i) {
    require(m.corr[i].size() == 13, "상관계수 행렬은 13×13이어야 합니다.");
    for (int k = 0; k < 13; ++k) {
      double v = m.corr[i][k];
      require(v >= -1 && v <= 1, "상관계수는 -1과 1 사이여야 합니다.");
      require(std::abs(v - m.corr[k][i]) < 1e-9, "상관계수 행렬은 대칭이어야 합니다.");
      if (i == k) require(std::abs(v - 1) < 1e-9, "상관계수 행렬의 대각선은 1이어야 합니다.");
    }
  }
  Vec ev;
  Mat vec;
  eigen(m.corr, ev, vec);
  for (double e : ev) require(e >= -1e-9, "상관계수 행렬이 양의 준정부호가 아닙니다.");

  m.beta = j.get("sabr_beta", 0.5);
  require(m.beta >= 0 && m.beta <= 1, "SABR beta는 0과 1 사이여야 합니다.");
  m.fx = j["fx_spot"].num();
  require(m.fx > 0 && m.fx < 100000, "USD/KRW 환율이 잘못되었습니다.");
  m.fx_vol = j.get("fx_vol", 0.1);
  require(m.fx_vol >= 0 && m.fx_vol <= 2, "환율 변동성은 0~200%여야 합니다.");
  m.basis = j.get("crs_basis", 0);
  require(std::abs(m.basis) < 0.1, "CRS 베이시스가 잘못되었습니다.");
  m.usd = read_curve(j[j.has("sofr_zeros") ? "sofr_zeros" : "usd_zeros"].nums());

  std::set<std::pair<double, double>> nodes;
  for (const auto& s : j["swaptions"].arr()) {
    Smile sm;
    sm.expiry = s["expiry"].num();
    sm.tenor = s["tenor"].num();
    require(sm.expiry >= TAU && sm.tenor >= TAU && sm.expiry + sm.tenor <= 30 &&
                quarterly(sm.expiry) && quarterly(sm.tenor),
            "스왑션 변동성의 만기와 테너는 0.25년 단위여야 합니다.");
    require(nodes.insert({sm.expiry, sm.tenor}).second, "중복된 스왑션 변동성 구간입니다.");
    sm.offsets = s["offsets_bp"].nums();
    sm.vols = s["vols"].nums();
    require(sm.offsets.size() == sm.vols.size() && sm.vols.size() >= 3 && sm.vols.size() <= 21,
            "각 스왑션 스마일에는 3~21개의 변동성이 필요합니다.");
    for (size_t i = 0; i < sm.vols.size(); ++i) {
      sm.offsets[i] *= 0.0001;
      if (i) require(sm.offsets[i] > sm.offsets[i - 1], "행사가 오프셋은 오름차순이어야 합니다.");
      require(sm.vols[i] > 0 && sm.vols[i] <= 5, "스왑션 변동성은 0% 초과 500% 이하여야 합니다.");
    }
    std::string quote_type = s.getstr("quote_type", "black");
    require(quote_type == "black" || quote_type == "normal", "스왑션 변동성은 black 또는 normal이어야 합니다.");
    sm.normal = quote_type == "normal";
    m.smiles.push_back(sm);
  }
  require(!m.smiles.empty() && m.smiles.size() <= 100, "스왑션 변동성 구간은 1~100개여야 합니다.");

  m.valuation_date = Date::parse(j.getstr("valuation_date", "2026-12-28")).str();
  m.sim_corr = m.corr;
  auto add_domestic = [&](const std::string& key, const std::string& name, double rho) {
    if (!j.has(key)) return;
    require(std::find(m.ratings.begin(), m.ratings.end(), name) == m.ratings.end(),
            "중복된 시장 커브: " + name);
    int n = int(m.curves.size());
    m.curves.push_back(read_curve(j[key].nums()));
    m.ratings.push_back(name);
    m.vol_multipliers.push_back(1.0);
    Mat c(n + 1, Vec(n + 1, 0));
    for (int a = 0; a < n; ++a)
      for (int b = 0; b < n; ++b) c[a][b] = m.sim_corr[a][b];
    for (int a = 0; a < n; ++a) {
      // Independent residual factors for each auxiliary curve.
      double v = a < 13 ? rho * m.corr[0][a] : 0;
      if (a >= 13) v = rho * m.sim_corr[0][a];
      c[a][n] = c[n][a] = v;
    }
    c[n][n] = 1;
    m.sim_corr = std::move(c);
  };
  add_domestic("kofr_zeros", "KOFR", 0.98);
  add_domestic("cd_zeros", "CD", 0.95);

  std::string discount = j.getstr("discount_curve", "KTB");
  require(discount == "KTB" || discount == "KOFR", "담보 할인 커브는 KTB 또는 KOFR이어야 합니다.");
  m.base = m.index(discount);

  auto read_basis = [&](const std::string& key, Curve& target) {
    if (!j.has(key)) return;
    Vec v = j[key].nums();
    require(v.size() == m.tenors.size(), "CRS 베이시스 커브의 테너 개수가 다릅니다.");
    for (double x : v) require(std::abs(x) < 0.1, "CRS 베이시스가 잘못되었습니다.");
    target = Curve{m.tenors, v};
  };
  read_basis("crs_basis_curve", m.crs_basis_curve);
  read_basis("eur_basis_curve", m.eur_basis_curve);

  m.eur = m.usd;
  if (j.has("eur_zeros")) m.eur = read_curve(j["eur_zeros"].nums());
  if (j.has("euribor_zeros")) m.euribor = read_curve(j["euribor_zeros"].nums());
  m.eur_fx = j.get("eur_fx_spot", 1500);
  m.eur_vol = j.get("eur_fx_vol", 0.10);
  require(m.eur_fx > 0 && m.eur_fx < 100000, "EUR/KRW 환율이 잘못되었습니다.");
  require(m.eur_vol >= 0 && m.eur_vol <= 2, "EUR 환율 변동성은 0~200%여야 합니다.");

  m.hw_reversion = j.get("hw_reversion", 0.03);
  m.hw_sigma = j.get("hw_sigma", 0);
  require(m.hw_reversion >= 0.0001 && m.hw_reversion <= 2, "Hull-White 평균회귀 계수는 0.0001~2여야 합니다.");
  require(m.hw_sigma >= 0 && m.hw_sigma <= 0.1, "Hull-White 변동성은 0~10%여야 합니다.");

  if (j.has("capfloor")) {
    const Json& c = j["capfloor"];
    m.cap_quote_type = c.getstr("quote_type", "black");
    require(m.cap_quote_type == "black" || m.cap_quote_type == "normal",
            "캡·플로어 변동성은 black 또는 normal이어야 합니다.");
    m.cap_expiries = c["expiries"].nums();
    m.cap_strikes = c["strikes"].nums();
    require(!m.cap_expiries.empty() && !m.cap_strikes.empty() &&
                m.cap_expiries.size() <= 40 && m.cap_strikes.size() <= 40,
            "캡·플로어 변동성 표면 크기가 잘못되었습니다.");
    require(std::is_sorted(m.cap_expiries.begin(), m.cap_expiries.end()) &&
                std::adjacent_find(m.cap_expiries.begin(), m.cap_expiries.end()) == m.cap_expiries.end(),
            "캡·플로어 만기는 오름차순이어야 합니다.");
    require(std::is_sorted(m.cap_strikes.begin(), m.cap_strikes.end()) &&
                std::adjacent_find(m.cap_strikes.begin(), m.cap_strikes.end()) == m.cap_strikes.end(),
            "캡·플로어 행사가는 오름차순이어야 합니다.");
    for (double e : m.cap_expiries) require(e >= 0 && e <= 20, "캡·플로어 만기가 잘못되었습니다.");
    for (double k : m.cap_strikes) require(k > 0 && k < 1, "캡·플로어 행사가는 양수여야 합니다.");
    for (const auto& row : c["vols"].arr()) m.cap_vols.push_back(row.nums());
    require(m.cap_vols.size() == m.cap_expiries.size(), "캡·플로어 변동성 행 개수가 다릅니다.");
    for (const auto& row : m.cap_vols) {
      require(row.size() == m.cap_strikes.size(), "캡·플로어 변동성 열 개수가 다릅니다.");
      for (double v : row) require(v > 0 && v <= 5, "캡·플로어 변동성이 잘못되었습니다.");
    }
  }
  return m;
}


} // namespace ficc
