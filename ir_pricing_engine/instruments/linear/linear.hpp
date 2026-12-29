#pragma once
#include "instruments/instrument.hpp"

namespace ficc {
class IRS final : public Instrument {
 public:
  std::string type() const override { return "IRS"; }
  std::string label() const override { return "이자율스왑"; }
  void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const override {
    int n = steps_of(t.maturity);
    for (int k = 0; k < n; ++k) {
      double cf = t.direction * t.notional * TAU * (t.fixed - p.fixing(t.projection, k) - t.spread);
      r.add(k + 1, m.base, cf, p.defl(m.base, k + 1));
    }
  }
  double profile(const Trade& t, const Market& m, double x) const override {
    return t.direction * t.notional * (t.fixed - x - t.spread);
  }
};

class CRS final : public Instrument {
 public:
  std::string type() const override { return "CRS"; }
  std::string label() const override { return "통화스왑"; }
  bool fx() const override { return true; }
  void validate(const Trade& t) const override {
    require(t.fx_initial > 0, "CRS 계약 환율은 양수여야 합니다.");
  }
  void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const override {
    int n = steps_of(t.maturity);
    double usd_notional = t.notional / t.fx_initial;
    for (int k = 0; k < n; ++k) {
      double krw = t.notional * TAU * (p.fixing(t.projection, k) + t.spread);
      double usd = usd_notional * TAU * (m.foreign_projection(t.eur).forward(k) + m.basis_at(k, t.eur) + t.foreign_spread);
      if (k == n - 1) {
        krw += t.notional;
        usd += usd_notional;
      }
      double d = p.defl(m.base, k + 1);
      r.add(k + 1, m.base, t.direction * krw, d);
      r.add(k + 1, t.eur ? -2 : -1, -t.direction * usd * (t.eur ? p.fx_eur[k + 1] : p.fx[k + 1]), d);
    }
  }
  double profile(const Trade& t, const Market& m, double x) const override {
    // Annual coupon difference at the reference KRW rate and initial USD rate.
    return t.direction * t.notional *
           ((x + t.spread) - (m.foreign_projection(t.eur).forward(0) + m.basis_at(0, t.eur) + t.foreign_spread));
  }
};


class FRA final : public Instrument {
 public:
  std::string type() const override { return "FRA"; }
  std::string label() const override { return "선도금리계약"; }
  void validate(const Trade& t) const override {
    require(t.expiry >= 0 && quarterly(t.expiry) && std::abs(t.maturity - t.expiry - TAU) < 1e-8,
            "FRA 만기는 시작일보다 0.25년 뒤여야 합니다.");
  }
  void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const override {
    int k = steps_of(t.expiry);
    double l = p.fixing(t.projection, k);
    double d = p.fixing(m.base, k);
    double amount = t.direction * t.notional * TAU * (l - t.fixed) / (1 + TAU * d);
    r.add(k, m.base, amount, p.defl(m.base, k));
  }
  double profile(const Trade& t, const Market&, double x) const override {
    return t.direction * t.notional * TAU * (x - t.fixed);
  }
  std::string profile_label() const override { return "FRA 정산액 (KRW)"; }
};

class Bond final : public Instrument {
 public:
  std::string type() const override { return "BOND"; }
  std::string label() const override { return "고정금리 채권"; }
  int discount(const Trade& t, const Market&) const override { return t.rating; }
  std::vector<int> curves(const Trade& t, const Market&) const override { return {t.rating}; }
  void price(const Trade& t, const Market&, const Path& p, PathResult& r) const override {
    int n = steps_of(t.maturity);
    for (int k = 1; k <= n; ++k) {
      double cf = t.notional * (TAU * t.fixed + (k == n ? 1 : 0));
      r.add(k, t.rating, t.direction * cf, p.defl(t.rating, k));
    }
  }
  double profile(const Trade& t, const Market&, double x) const override {
    double v = 0;
    int n = steps_of(t.maturity);
    for (int k = 1; k <= n; ++k)
      v += t.notional * (TAU * t.fixed + (k == n ? 1 : 0)) * std::exp(-x * k * TAU);
    return t.direction * v;
  }
  std::string profile_label() const override { return "할인율별 채권 가치 (KRW)"; }
};

class OIS final : public Instrument {
 public:
  std::string type() const override { return "OIS"; }
  std::string label() const override { return "OIS"; }
  std::vector<int> curves(const Trade& t, const Market& m) const override {
    return {m.base, index(t, m)};
  }
  static int index(const Trade& t, const Market& m) {
    for (size_t i = 0; i < m.ratings.size(); ++i)
      if (m.ratings[i] == "KOFR") return int(i);
    return m.base;
  }
  void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const override {
    int n = steps_of(t.maturity), c = index(t, m);
    double compound = 1;
    int start = 0;
    for (int k = 0; k < n; ++k) {
      compound *= 1 + TAU * p.fixing(c, k);
      if ((k + 1) % 4 == 0 || k + 1 == n) {
        double fixed = t.fixed * TAU * (k + 1 - start);
        double cf = t.direction * t.notional * (fixed - (compound - 1));
        r.add(k + 1, m.base, cf, p.defl(m.base, k + 1));
        compound = 1;
        start = k + 1;
      }
    }
  }
  double profile(const Trade& t, const Market&, double x) const override {
    return t.direction * t.notional * (t.fixed - x);
  }
};
class FXForward final : public Instrument {
 public:
  std::string type() const override { return "FX_FORWARD"; }
  std::string label() const override { return "외환 선도"; }
  std::vector<int> curves(const Trade&, const Market& m) const override { return {m.base}; }
  bool fx() const override { return true; }
  void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const override {
    int n = steps_of(t.maturity);
    double usd = t.notional / t.fx_initial;
    double d = p.defl(m.base, n);
    r.add(n, t.eur ? -2 : -1, t.direction * usd * (t.eur ? p.fx_eur[n] : p.fx[n]), d);
    r.add(n, m.base, -t.direction * usd * t.fixed, d);
  }
  double profile(const Trade&, const Market& m, double) const override { return 0; }
};


} // namespace ficc
