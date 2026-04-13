"""
KOFIA/시장 표준형 벤치마크 호가(국고채·CD)로 부트스트랩한 할인 커브 및 연속복리 zero spot.

- 단기: CD 91일 수익률 → `DepositRateHelper` (ACT/365 Fixed).
- 장기: 국고 벤치마크 만기별 호가 수익률 → 액면 100, 쿠폰=호가수익률(연)인 합성 고정금리채
  `FixedRateBondHelper`로 `PiecewiseLogLinearDiscount` 부트스트랩.

주의: 실제 국고채의 쿠폰 스케줄·일수관행은 발행건별로 다를 수 있으며, 여기서는
반기 쿠폰·ACT/ACT(ISDA)·대한민국 영업일 달력 가정의 **합성 벤치마**입니다.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import List, Sequence, Tuple

import QuantLib as ql


@dataclass(frozen=True)
class KoreaBenchmarkQuotes:
    """조회일 기준 CD(91일)·국고 벤치마크 만기별 오후(또는 당일) 호가 수익률(% 단위 아님, 0.029 = 2.9%)."""

    reference_date: ql.Date
    cd_91d_yield: float
    treasury_yields: Tuple[Tuple[int, int, float], ...]
    """(Years, Months, annual_yield) — Months는 보통 0. 예: (1,0,0.02932) = 1년."""

    @classmethod
    def default_quotes_2026_04_10(cls) -> "KoreaBenchmarkQuotes":
        """이미지(조회일 2026-04-10, 오후 호가) 예시 데이터."""
        ref = ql.Date(10, ql.April, 2026)
        return cls(
            reference_date=ref,
            cd_91d_yield=0.0282,
            treasury_yields=(
                (1, 0, 0.02932),
                (2, 0, 0.03228),
                (3, 0, 0.03360),
                (5, 0, 0.03511),
                (10, 0, 0.03686),
                (20, 0, 0.03648),
                (30, 0, 0.03576),
                (50, 0, 0.03442),
            ),
        )


def _period_from_years_months(years: int, months: int) -> ql.Period:
    if years and months:
        return ql.Period(12 * years + months, ql.Months)
    if years:
        return ql.Period(years, ql.Years)
    return ql.Period(months, ql.Months)


def build_korea_benchmark_discount_curve(
    quotes: KoreaBenchmarkQuotes,
    calendar: ql.Calendar | None = None,
    settlement_days_bond: int = 1,
    bond_frequency: int = ql.Semiannual,
    bond_payment_dc: ql.DayCounter = ql.ActualActual(ql.ActualActual.ISDA),
    curve_dc: ql.DayCounter = ql.Actual365Fixed(),
) -> ql.PiecewiseLogLinearDiscount:
    """
    CD 91일 + 국고 벤치마크 호가로 PiecewiseLogLinearDiscount 부트스트랩.

    Returns
    -------
    PiecewiseLogLinearDiscount
        referenceDate = quotes.reference_date, enableExtrapolation()는 호출하지 않음(필요 시 호출).
    """
    cal = calendar or ql.SouthKorea()
    ref = quotes.reference_date
    ql.Settings.instance().evaluationDate = ref

    helpers: List[ql.RateHelper] = []

    helpers.append(
        ql.DepositRateHelper(
            ql.QuoteHandle(ql.SimpleQuote(quotes.cd_91d_yield)),
            ql.Period(91, ql.Days),
            0,
            cal,
            ql.ModifiedFollowing,
            False,
            curve_dc,
        )
    )

    tenor = ql.Period(6, ql.Months) if bond_frequency == ql.Semiannual else ql.Period(3, ql.Months)

    for y, m, ytm in quotes.treasury_yields:
        maturity = cal.advance(ref, _period_from_years_months(y, m), ql.ModifiedFollowing, False)
        issue = ref
        schedule = ql.Schedule(
            issue,
            maturity,
            tenor,
            cal,
            ql.ModifiedFollowing,
            ql.ModifiedFollowing,
            ql.DateGeneration.Backward,
            False,
        )
        coupons = [ytm]
        helpers.append(
            ql.FixedRateBondHelper(
                ql.QuoteHandle(ql.SimpleQuote(100.0)),
                settlement_days_bond,
                100.0,
                schedule,
                coupons,
                bond_payment_dc,
                ql.ModifiedFollowing,
                100.0,
                issue,
            )
        )

    return ql.PiecewiseLogLinearDiscount(ref, helpers, curve_dc)


def zero_rates_from_curve(
    curve: ql.YieldTermStructure,
    reference_date: ql.Date,
    pillar_dates: Sequence[ql.Date],
    day_counter: ql.DayCounter = ql.Actual365Fixed(),
    compounding: int = ql.Continuous,
    frequency: int = ql.NoFrequency,
) -> List[Tuple[ql.Date, float, float]]:
    """
    각 만기일에 대해 (만기일, 연율 fraction t, zero rate) 반환.

    t = day_counter.yearFraction(reference_date, pillar_date)
    zero rate는 `curve.zeroRate(pillar_date, day_counter, compounding, frequency)`.
    """
    out: List[Tuple[ql.Date, float, float]] = []
    for d in pillar_dates:
        t = day_counter.yearFraction(reference_date, d)
        z = curve.zeroRate(d, day_counter, compounding, frequency).rate()
        out.append((d, t, z))
    return out


def pillar_dates_from_quotes(quotes: KoreaBenchmarkQuotes, calendar: ql.Calendar | None = None) -> List[ql.Date]:
    """부트스트랩에 쓴 만기(국고: 채권 만기일, CD: Deposit pillar) 근사일 목록."""
    cal = calendar or ql.SouthKorea()
    ref = quotes.reference_date
    dates: List[ql.Date] = []
    dep = ql.DepositRateHelper(
        ql.QuoteHandle(ql.SimpleQuote(quotes.cd_91d_yield)),
        ql.Period(91, ql.Days),
        0,
        cal,
        ql.ModifiedFollowing,
        False,
        ql.Actual365Fixed(),
    )
    dates.append(dep.pillarDate())
    for y, m, _ in quotes.treasury_yields:
        dates.append(cal.advance(ref, _period_from_years_months(y, m), ql.ModifiedFollowing, False))
    return dates


def main() -> None:
    q = KoreaBenchmarkQuotes.default_quotes_2026_04_10()
    curve = build_korea_benchmark_discount_curve(q)
    curve.enableExtrapolation()
    ref = q.reference_date
    dc = ql.Actual365Fixed()
    pillars = pillar_dates_from_quotes(q)
    rows = zero_rates_from_curve(curve, ref, pillars, dc)
    print("reference:", ref)
    print("maturity | t(ACT/365) | cont. zero")
    for d, t, z in rows:
        print(f"{d} | {t:.6f} | {z:.6f}")


if __name__ == "__main__":
    main()
