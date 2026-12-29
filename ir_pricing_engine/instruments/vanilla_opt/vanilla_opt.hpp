#pragma once
#include "instruments/instrument.hpp"

namespace ficc {
class Swaption final : public Instrument {
 public:
  std::string type() const override { return "SWAPTION"; }
  std::string label() const override { return "유럽형 스왑션"; }
  int expiry(const Trade& t) const override { return steps_of(t.expiry); }
  void validate(const Trade& t) const override {
    require(t.expiry >= TAU && t.expiry < t.maturity && quarterly(t.expiry),
            "스왑션 행사일은 0.25년 이상이고 최종 만기보다 빨라야 합니다.");
    require(t.option == "payer" || t.option == "receiver", "스왑션 유형은 payer 또는 receiver여야 합니다.");
  }
  void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const override {
    int s = steps_of(t.expiry), e = steps_of(t.maturity);
    int slot = p.snapshot_slot[s];
    double df = 1, value = 0;
    double sign = t.option == "payer" ? 1 : -1;
    for (int k = s; k < e; ++k) {
      df /= 1 + TAU * p.state(slot, m.base, k);
      value += TAU * df * (p.state(slot, t.projection, k) + t.spread - t.fixed);
    }
    double payoff = t.direction * t.notional * std::max(sign * value, 0.0);
    r.add(s, m.base, payoff, p.defl(m.base, s));
  }
  double profile(const Trade& t, const Market& m, double x) const override {
    double a = annuity(m.curves[m.base], t.expiry, t.maturity);
    double sign = t.option == "payer" ? 1 : -1;
    return t.direction * t.notional * a * std::max(sign * (x + t.spread - t.fixed), 0.0);
  }
  std::string profile_label() const override { return "행사가 기준 스왑 가치 (KRW)"; }
};


class CapFloor : public Instrument {
 public:
  virtual bool cap() const = 0;
  void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const override {
    for (int k = 0; k < steps_of(t.maturity); ++k) {
      double l = p.fixing(t.projection, k);
      double payoff = cap() ? std::max(l - t.fixed, 0.0) : std::max(t.fixed - l, 0.0);
      r.add(k + 1, m.base, t.direction * t.notional * TAU * payoff, p.defl(m.base, k + 1));
    }
  }
  double profile(const Trade& t, const Market&, double x) const override {
    return t.direction * t.notional * std::max(cap() ? x - t.fixed : t.fixed - x, 0.0);
  }
};
class Cap final : public CapFloor {
 public:
  std::string type() const override { return "CAP"; }
  std::string label() const override { return "캡"; }
  bool cap() const override { return true; }
};
class Floor final : public CapFloor {
 public:
  std::string type() const override { return "FLOOR"; }
  std::string label() const override { return "플로어"; }
  bool cap() const override { return false; }
};

} // namespace ficc
