"""QuantLib 커브를 API용 JSON으로 직렬화."""

from __future__ import annotations

from typing import Any, Dict, List, Tuple

import numpy as np
import QuantLib as ql

from ficc.curves.korea_government_zero_curve import (
    KoreaBenchmarkQuotes,
    build_korea_benchmark_discount_curve,
    pillar_dates_from_quotes,
    zero_rates_from_curve,
)


def _iso(d: ql.Date) -> str:
    return f"{d.year():04d}-{int(d.month()):02d}-{int(d.dayOfMonth()):02d}"


def _parse_iso(s: str) -> ql.Date:
    parts = s.strip().replace(".", "-").split("-")
    if len(parts) != 3:
        raise ValueError(f"날짜 형식이 올바르지 않습니다: {s}")
    y, m, d = int(parts[0]), int(parts[1]), int(parts[2])
    return ql.Date(d, m, y)


def build_quotes_from_payload(
    reference_date: str,
    cd_91d_yield: float,
    treasury_yields: List[Tuple[int, int, float]],
) -> KoreaBenchmarkQuotes:
    ref = _parse_iso(reference_date)
    return KoreaBenchmarkQuotes(
        reference_date=ref,
        cd_91d_yield=cd_91d_yield,
        treasury_yields=tuple((int(y), int(m), float(r)) for y, m, r in treasury_yields),
    )


def zero_curve_payload(
    quotes: KoreaBenchmarkQuotes,
    dense_points: int = 120,
) -> Dict[str, Any]:
    curve = build_korea_benchmark_discount_curve(quotes)
    curve.enableExtrapolation()
    ref = quotes.reference_date
    cal = ql.SouthKorea()
    dc = ql.Actual365Fixed()

    pillars = pillar_dates_from_quotes(quotes)
    pillar_rows = zero_rates_from_curve(curve, ref, pillars, dc)

    labels: List[str] = ["CD 91D"]
    for y, m, _ in quotes.treasury_yields:
        if m:
            labels.append(f"국고 {y}Y{m}M")
        else:
            labels.append(f"국고 {y}Y")

    pillar_out = []
    for lab, (d, t, z) in zip(labels, pillar_rows):
        pillar_out.append(
            {
                "label": lab,
                "date": _iso(d),
                "t": t,
                "zero": z,
            }
        )

    max_t = max(r["t"] for r in pillar_out)
    t_dense = np.linspace(max(0.01, pillar_out[0]["t"] * 0.5), float(max_t), dense_points)
    z_dense: List[float] = []
    for t in t_dense:
        nd = int(round(t * 365.0))
        nd = max(1, nd)
        d = cal.advance(ref, ql.Period(nd, ql.Days))
        z = curve.zeroRate(d, dc, ql.Continuous, ql.NoFrequency).rate()
        z_dense.append(z)

    return {
        "reference_date": _iso(ref),
        "pillars": pillar_out,
        "dense": {"t": t_dense.tolist(), "zero": z_dense},
    }
