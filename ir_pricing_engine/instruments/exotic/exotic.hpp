#pragma once
#include "instruments/instrument.hpp"

namespace ficc {
class StructuredBond : public Instrument {
 public:
  int discount(const Trade& t, const Market&) const override { return t.rating; }
  std::vector<int> curves(const Trade& t, const Market&) const override { return {t.rating, t.projection}; }
  virtual double coupon(const Trade& t, double l) const = 0;
  virtual bool called(const Trade&, int, double) const { return false; }

  void price(const Trade& t, const Market&, const Path& p, PathResult& r) const override {
    int n = steps_of(t.maturity);
    for (int k = 0; k < n; ++k) {
      double l = p.fixing(t.projection, k);
      double cf = t.notional * TAU * coupon(t, l);
      bool end = k == n - 1 || called(t, k, l);
      if (end) cf += t.notional;
      r.add(k + 1, t.rating, t.direction * cf, p.defl(t.rating, k + 1));
      if (end) break;
    }
  }
  double profile(const Trade& t, const Market&, double x) const override {
    return t.direction * t.notional * coupon(t, x);
  }
  std::string profile_label() const override { return "연환산 쿠폰 (KRW)"; }
};

class RangeAccrual final : public StructuredBond {
 public:
  std::string type() const override { return "RANGE_ACCRUAL"; }
  std::string label() const override { return "레인지 구조화채권"; }
  void validate(const Trade& t) const override {
    require(t.lower < t.upper, "레인지 하단은 상단보다 작아야 합니다.");
  }
  double coupon(const Trade& t, double l) const override {
    return l >= t.lower && l <= t.upper ? t.fixed : 0.0;
  }
};

class CappedFloater final : public StructuredBond {
 public:
  std::string type() const override { return "CAPPED_FLOATER"; }
  std::string label() const override { return "캡·플로어 구조화채권"; }
  void validate(const Trade& t) const override {
    require(t.lower <= t.upper, "플로어는 캡보다 클 수 없습니다.");
  }
  double coupon(const Trade& t, double l) const override {
    return std::min(t.upper, std::max(t.lower, l + t.spread));
  }
};

class Autocall final : public StructuredBond {
 public:
  std::string type() const override { return "AUTOCALL"; }
  std::string label() const override { return "조기상환 구조화채권"; }
  bool called(const Trade& t, int k, double l) const override {
    return (k + 1) % 4 == 0 && l <= t.upper;
  }
  double coupon(const Trade& t, double) const override { return t.fixed; }
  double profile(const Trade& t, const Market&, double x) const override {
    // Annual coupon plus principal if the annual autocall condition is met.
    return t.direction * t.notional * (t.fixed + (x <= t.upper ? 1.0 : 0.0));
  }
  std::string profile_label() const override { return "연간 관찰 시 쿠폰 및 조기상환액 (KRW)"; }
};


class CMS final : public Instrument {
 public:
  std::string type() const override { return "CMS"; }
  std::string label() const override { return "CMS 스왑"; }
  void validate(const Trade& t) const override {
    require(t.cms_tenor >= TAU && quarterly(t.cms_tenor) && t.cms_tenor <= 20,
            "CMS 테너는 0.25~20년 사이의 0.25년 단위여야 합니다.");
  }
  std::vector<int> snapshots(const Trade& t) const override {
    std::vector<int> out;
    for (int k = 0; k < steps_of(t.maturity); ++k) out.push_back(k);
    return out;
  }
  void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const override {
    int n = steps_of(t.maturity);
    for (int k = 0; k < n; ++k) {
      int end = std::min(MAX_STEPS, k + steps_of(t.cms_tenor));
      double cms = path_swap_rate(p, p.snapshot_slot[k], t.projection, k, end);
      double cf = t.direction * t.notional * TAU * (cms + t.spread - t.fixed);
      r.add(k + 1, m.base, cf, p.defl(m.base, k + 1));
    }
  }
  double profile(const Trade& t, const Market&, double x) const override {
    return t.direction * t.notional * (x + t.spread - t.fixed);
  }
};

inline bool exercise_date(const Trade& t, int k) {
  int start = steps_of(t.expiry);
  return k >= start && k < steps_of(t.maturity) && (k - start) % 4 == 0;
}

class Bermudan final : public Instrument {
 public:
  std::string type() const override { return "BERMUDAN"; }
  std::string label() const override { return "버뮤다 스왑션"; }
  bool early_exercise() const override { return true; }
  void validate(const Trade& t) const override {
    require(t.expiry >= TAU && t.expiry < t.maturity && quarterly(t.expiry),
            "버뮤다 스왑션 최초 행사일은 0.25년 이상이고 최종 만기보다 빨라야 합니다.");
    require(t.option == "payer" || t.option == "receiver", "스왑션 유형은 payer 또는 receiver여야 합니다.");
  }
  std::vector<int> snapshots(const Trade& t) const override {
    std::vector<int> out;
    for (int k = 0; k < steps_of(t.maturity); ++k)
      if (exercise_date(t, k)) out.push_back(k);
    return out;
  }
  // The early-exercise engine fills these predetermined exercise indicators per path.
  void price(const Trade&, const Market&, const Path&, PathResult&) const override {
    throw std::runtime_error("버뮤다 스왑션은 조기행사 엔진이 필요합니다.");
  }
  double profile(const Trade& t, const Market& m, double x) const override {
    double a = annuity(m.curves[m.base], t.expiry, t.maturity);
    double sign = t.option == "payer" ? 1 : -1;
    return t.direction * t.notional * a * std::max(sign * (x + t.spread - t.fixed), 0.0);
  }
  std::string profile_label() const override { return "최초 행사일 내재가치 (KRW)"; }
};

class CallableNote final : public Instrument {
 public:
  std::string type() const override { return "CALLABLE_NOTE"; }
  std::string label() const override { return "콜러블 채권"; }
  bool early_exercise() const override { return true; }
  int discount(const Trade& t, const Market&) const override { return t.rating; }
  std::vector<int> curves(const Trade& t, const Market&) const override { return {t.rating}; }
  void validate(const Trade& t) const override {
    require(t.expiry >= TAU && t.expiry < t.maturity && quarterly(t.expiry),
            "콜러블 채권 최초 상환일은 0.25년 이상이고 최종 만기보다 빨라야 합니다.");
  }
  std::vector<int> snapshots(const Trade& t) const override {
    std::vector<int> out;
    for (int k = 0; k < steps_of(t.maturity); ++k)
      if (exercise_date(t, k)) out.push_back(k);
    return out;
  }
  void price(const Trade&, const Market&, const Path&, PathResult&) const override {
    throw std::runtime_error("콜러블 채권은 조기행사 엔진이 필요합니다.");
  }
  double profile(const Trade& t, const Market&, double x) const override {
    double v = 0;
    int n = steps_of(t.maturity);
    for (int k = 1; k <= n; ++k)
      v += t.notional * (TAU * t.fixed + (k == n ? 1 : 0)) * std::exp(-x * k * TAU);
    return t.direction * std::min(v, t.notional);
  }
  std::string profile_label() const override { return "단순 콜 반영 채권 가치 (KRW)"; }
};

} // namespace ficc
