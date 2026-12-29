#pragma once
#include "instruments/linear/linear.hpp"
#include "instruments/vanilla_opt/vanilla_opt.hpp"
#include "instruments/exotic/exotic.hpp"

namespace ficc {
class Registry {
 public:
  Registry() {
    add(std::make_unique<IRS>());
    add(std::make_unique<CRS>());
    add(std::make_unique<FRA>());
    add(std::make_unique<Bond>());
    add(std::make_unique<OIS>());
    add(std::make_unique<Swaption>());
    add(std::make_unique<Cap>());
    add(std::make_unique<Floor>());
    add(std::make_unique<RangeAccrual>());
    add(std::make_unique<CappedFloater>());
    add(std::make_unique<Autocall>());
    add(std::make_unique<CMS>());
    add(std::make_unique<Bermudan>());
    add(std::make_unique<CallableNote>());
    add(std::make_unique<FXForward>());
  }
  void add(std::unique_ptr<Instrument> p) {
    std::string key = p->type();
    items[key] = std::move(p);
  }
  const Instrument& get(const std::string& type) const {
    auto it = items.find(type);
    if (it == items.end()) throw std::runtime_error("지원하지 않는 상품 유형: " + type);
    return *it->second;
  }
  std::map<std::string, std::unique_ptr<Instrument>> items;
};
inline const Registry& registry() {
  static const Registry r;
  return r;
}
inline Trade parse_trade(const Json& j, const Market& m) {
  Trade t;
  t.id = j["id"].str();
  t.type = j["type"].str();
  t.name = j.getstr("name", t.id);
  require(!t.id.empty(), "거래 ID가 필요합니다.");
  t.rating = m.index(j.getstr("rating", "KTB"));
  std::string projection = j.getstr("projection", "");
  t.projection = projection.empty() ? t.rating : m.index(projection);
  t.book = j.getstr("book", "기본");
  t.engine = j.getstr("engine", "auto");
  require(t.engine == "auto" || t.engine == "analytic" || t.engine == "mc" || t.engine == "tree",
          "지원하지 않는 가격평가 엔진: " + t.engine);
  std::string currency = j.getstr("currency", "USD");
  require(currency == "USD" || currency == "EUR", "외화는 USD 또는 EUR이어야 합니다.");
  t.eur = currency == "EUR";
  t.cms_tenor = j.get("cms_tenor", 5);
  t.notional = j["notional"].num();
  require(t.notional > 0 && t.notional <= 1e15, "명목금액은 0보다 크고 1,000조 이하여야 합니다.");
  double dir = j.get("direction", 1);
  require(dir == 1 || dir == -1, "거래 방향은 1 또는 -1이어야 합니다.");
  t.direction = int(dir);
  t.maturity = j["maturity"].num();
  require(t.maturity >= TAU && t.maturity <= MAX_STEPS * TAU && quarterly(t.maturity),
          "만기는 0.25~20년 사이의 0.25년 단위여야 합니다.");
  t.expiry = j.get("expiry", 1);
  t.fixed = j.get("fixed", 0.03);
  t.spread = j.get("spread", 0);
  t.foreign_spread = j.get("foreign_spread", 0);
  t.lower = j.get("lower", 0.02);
  t.upper = j.get("upper", 0.04);
  t.option = j.getstr("option", "payer");
  t.fx_initial = j.get("fx_initial", m.foreign_spot(t.eur));
  if (j.has("enabled")) {
    require(j["enabled"].type == Json::Bool, "enabled는 true 또는 false여야 합니다.");
    t.enabled = j["enabled"].b;
  }
  if (t.type != "FX_FORWARD") {
    for (double v : {t.fixed, t.spread, t.foreign_spread, t.lower, t.upper})
      require(std::abs(v) <= 1, "거래 금리는 -100%~100% 범위여야 합니다.");
  }
  registry().get(t.type).validate(t);
  if (t.type == "CMS")
    require(t.maturity - TAU + t.cms_tenor <= MAX_STEPS * TAU + 1e-8,
            "CMS의 마지막 관찰일과 CMS 테너의 합은 20년 이하여야 합니다.");
  return t;
}


} // namespace ficc
