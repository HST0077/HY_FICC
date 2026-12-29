#pragma once
#include <memory>
#include "model.hpp"

namespace ficc {

struct Trade {
  std::string id, type, name, option = "payer";
  int rating = 0;
  int projection = 0;
  std::string book = "기본";
  std::string engine = "auto";
  bool eur = false;
  double cms_tenor = 5;
  double notional = 0;
  int direction = 1;
  double maturity = 5, expiry = 1;
  double fixed = 0.03, spread = 0, foreign_spread = 0;
  double lower = 0.02, upper = 0.04;
  double fx_initial = 0;
  bool enabled = true;
};

struct Path {
  int steps = 0;
  // Flattened by curve: [curve * MAX_STEPS + period]
  std::vector<double> fix;
  std::vector<double> deflator;  // [curve * (MAX_STEPS+1) + time]
  std::vector<double> fx;
  std::vector<double> fx_eur;
  std::vector<int> snapshot_slot;
  std::vector<double> snapshots;  // [slot][curve][forward]
  int ncurves = 13;

  double fixing(int c, int k) const { return fix[c * MAX_STEPS + k]; }
  double defl(int c, int k) const { return deflator[c * (MAX_STEPS + 1) + k]; }
  double state(int slot, int c, int k) const {
    return snapshots[(slot * ncurves + c) * MAX_STEPS + k];
  }
};

struct Leg {
  int step;
  int curve;       // discount curve; -1 denotes USD
  double amount;   // KRW-equivalent amount
  double pv;
};

struct PathResult {
  double pv = 0;
  std::vector<Leg>* legs = nullptr;
  void add(int step, int curve, double amount, double deflator) {
    double v = amount * deflator;
    pv += v;
    if (legs) legs->push_back({step, curve, amount, v});
  }
};

inline int steps_of(double years) { return int(std::lround(years / TAU)); }

class Instrument {
 public:
  virtual ~Instrument() = default;
  virtual std::string type() const = 0;
  virtual std::string label() const = 0;
  virtual int discount(const Trade&, const Market& m) const { return m.base; }
  virtual std::vector<int> curves(const Trade& t, const Market& m) const { return {m.base, t.projection}; }
  virtual std::vector<int> snapshots(const Trade& t) const {
    int e = expiry(t);
    return e >= 0 ? std::vector<int>{e} : std::vector<int>{};
  }
  virtual bool early_exercise() const { return false; }
  virtual bool fx() const { return false; }
  virtual int expiry(const Trade&) const { return -1; }
  virtual void validate(const Trade&) const {}
  virtual void price(const Trade& t, const Market& m, const Path& p, PathResult& r) const = 0;

  // Contractual profile: x is a reference interest rate; returns KRW.
  virtual double profile(const Trade& t, const Market& m, double x) const = 0;
  virtual std::string profile_label() const { return "연간 손익 (KRW)"; }
};


inline double path_swap_rate(const Path& p, int slot, int curve, int start, int end) {
  double df = 1, a = 0;
  for (int k = start; k < end; ++k) {
    df /= 1 + TAU * p.state(slot, curve, k);
    a += TAU * df;
  }
  return (1 - df) / a;
}
} // namespace ficc
