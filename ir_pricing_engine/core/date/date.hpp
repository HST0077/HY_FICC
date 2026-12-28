#pragma once
#include <cstdio>
#include <ctime>
#include "core/types/types.hpp"

namespace ficc {
// Civil calendar dates. Pricing time remains in contractual year fractions.
struct Date {
  int year = 2026, month = 1, day = 1;

  static Date parse(const std::string& s) {
    Date d;
    char extra = 0;
    require(std::sscanf(s.c_str(), "%d-%d-%d%c", &d.year, &d.month, &d.day, &extra) == 3,
            "기준일은 YYYY-MM-DD 형식이어야 합니다.");
    require(d.year >= 1900 && d.year <= 2200 && d.month >= 1 && d.month <= 12 &&
                d.day >= 1 && d.day <= days_in_month(d.year, d.month),
            "유효하지 않은 기준일입니다.");
    return d;
  }
  static int days_in_month(int y, int m) {
    static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return days[m - 1] + (m == 2 && leap ? 1 : 0);
  }
  Date add_months(int count) const {
    int total = year * 12 + month - 1 + count;
    Date d;
    d.year = total / 12;
    d.month = total % 12 + 1;
    d.day = std::min(day, days_in_month(d.year, d.month));
    return d;
  }
  std::string str() const {
    char b[32];
    std::snprintf(b, sizeof(b), "%04d-%02d-%02d", year, month, day);
    return b;
  }
};
}  // namespace ficc
