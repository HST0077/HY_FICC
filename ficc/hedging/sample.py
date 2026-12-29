"""Clearly identified synthetic market data and a sample portfolio."""
from copy import deepcopy
import math


def _base_sample_data():
    tenors = [0.25, 0.5, 1, 2, 3, 5, 7, 10, 20]
    base = [0.0280, 0.0282, 0.0290, 0.0300, 0.0310, 0.0325, 0.0332, 0.0340, 0.0345]
    ratings = ["KTB", "AAA", "AA+", "AA", "AA-", "A+", "A", "A-", "BBB+", "BBB", "BBB-", "BB+", "BB"]
    spreads = [0, 20, 30, 40, 50, 70, 90, 115, 160, 210, 270, 380, 480]
    curves = []
    for rating, spread in zip(ratings, spreads):
        zeros = [
            round(z + spread / 10000 * (0.65 + 0.35 * min(t / 5, 1.2)), 6)
            for t, z in zip(tenors, base)
        ]
        curves.append({"rating": rating, "zeros": zeros, "vol_multiplier": 1.0})

    correlation = []
    for i in range(13):
        row = []
        for j in range(13):
            row.append(1.0 if i == j else round(0.65 + 0.32 * math.exp(-abs(i - j) / 5), 4))
        correlation.append(row)

    # Synthetic SABR smiles; the engine independently recalibrates these quotes.
    def curve_df(t):
        if t <= tenors[0]:
            z = base[0]
        elif t >= tenors[-1]:
            z = base[-1]
        else:
            k = next(k for k in range(1, len(tenors)) if tenors[k] >= t)
            w = (t - tenors[k - 1]) / (tenors[k] - tenors[k - 1])
            z = base[k - 1] + w * (base[k] - base[k - 1])
        return math.exp(-z * t)

    smiles = []
    offsets = [-100, -50, 0, 50, 100]
    for expiry in [0.5, 1, 2, 3, 5, 10]:
        for tenor in [1, 3, 5]:
            start, end = int(expiry * 4), int((expiry + tenor) * 4)
            annuity = sum(0.25 * curve_df((k + 1) / 4) for k in range(start, end))
            f = (curve_df(expiry) - curve_df(expiry + tenor)) / annuity
            alpha = (0.30 - 0.035 * math.log(1 + expiry) - 0.008 * math.log(tenor)) * math.sqrt(f)
            beta, rho, nu = 0.5, -0.25, 0.35
            vols = []
            for off in offsets:
                k = f + off / 10000
                p = (f * k) ** ((1 - beta) / 2)
                log = math.log(f / k)
                z = nu / alpha * p * log
                x = math.log((math.sqrt(1 - 2 * rho * z + z * z) + z - rho) / (1 - rho))
                ratio = z / x if abs(z) > 1e-10 else 1
                correction = 1 + expiry * (
                    (1 - beta) ** 2 / 24 * alpha ** 2 / (p ** 2)
                    + 0.25 * rho * beta * nu * alpha / p
                    + (2 - 3 * rho ** 2) / 24 * nu ** 2
                )
                v = alpha / (p * (1 + (1 - beta) ** 2 / 24 * log ** 2 + (1 - beta) ** 4 / 1920 * log ** 4))
                vols.append(round(v * ratio * correction, 6))
            smiles.append({"expiry": expiry, "tenor": tenor, "offsets_bp": offsets[:], "vols": vols})

    def trade(id_, name, type_, rating, notional, maturity, **kw):
        t = {
            "id": id_, "name": name, "type": type_, "rating": rating,
            "notional": notional * 100_000_000, "direction": 1,
            "maturity": maturity, "expiry": 1, "fixed": 0.032,
            "spread": 0.0, "foreign_spread": 0.0, "lower": 0.025,
            "upper": 0.045, "option": "payer", "fx_initial": 1380.0,
            "enabled": True,
        }
        t.update(kw)
        return t

    trades = [
        trade("IRS-001", "5년 고정금리 수취 IRS", "IRS", "KTB", 300, 5, fixed=0.033),
        trade("IRS-002", "3년 고정금리 지급 IRS", "IRS", "KTB", 150, 3, direction=-1, fixed=0.030),
        trade("CRS-001", "3년 KRW/USD 통화스왑", "CRS", "KTB", 100, 3, fx_initial=1350),
        trade("SWP-001", "1년 만기 4년 페이저 스왑션", "SWAPTION", "KTB", 200, 5,
              expiry=1, fixed=0.033, option="payer", direction=-1),
        trade("SWP-002", "2년 만기 3년 리시버 스왑션", "SWAPTION", "KTB", 100, 5,
              expiry=2, fixed=0.034, option="receiver"),
        trade("STR-001", "AA 3년 레인지 채권", "RANGE_ACCRUAL", "AA", 100, 3,
              fixed=0.045, lower=0.025, upper=0.045),
        trade("STR-002", "A 5년 캡·플로어 채권", "CAPPED_FLOATER", "A", 80, 5,
              spread=0.002, lower=0.025, upper=0.050),
        trade("STR-003", "AAA 5년 조기상환 채권", "AUTOCALL", "AAA", 50, 5,
              fixed=0.036, upper=0.032),
    ]
    return deepcopy({
        "market": {
            "source": "sample",
            "description": "샘플 시장데이터 — 실제 시장 호가가 아닌 합성 데이터입니다.",
            "tenors": tenors,
            "curves": curves,
            "correlation": correlation,
            "sabr_beta": 0.5,
            "swaptions": smiles,
            "fx_spot": 1380.0,
            "fx_vol": 0.10,
            "crs_basis": -0.0020,
            "usd_zeros": [0.040, 0.040, 0.039, 0.038, 0.038, 0.039, 0.040, 0.041, 0.042],
        },
        "trades": trades,
        "settings": {"paths": 1000, "seed": 42, "risk": True},
    })



def sample_data():
    data = _base_sample_data()
    m = data["market"]
    m["tenors"] = [1 / 12] + m["tenors"]
    for c in m["curves"]:
        c["zeros"] = [round(c["zeros"][0] - 0.0001, 6)] + c["zeros"]
    usd = [0.0405] + m["usd_zeros"]
    ktb = m["curves"][0]["zeros"]
    n = len(ktb)
    m.update({
        "valuation_date": "2026-12-28",
        "discount_curve": "KOFR",
        "kofr_zeros": [round(z - 0.0008, 6) for z in ktb],
        "cd_zeros": [round(z + 0.0015, 6) for z in ktb],
        "usd_zeros": usd,
        "sofr_zeros": [round(z - 0.0010, 6) for z in usd],
        "eur_zeros": [round(0.021 + 0.00025 * min(t, 10), 6) for t in m["tenors"]],
        "eur_fx_spot": 1500.0,
        "eur_fx_vol": 0.10,
        "crs_basis_curve": [round(-0.0015 - 0.0001 * min(t, 10), 6) for t in m["tenors"]],
        "eur_basis_curve": [round(-0.0010 - 0.00005 * min(t, 10), 6) for t in m["tenors"]],
        "hw_reversion": 0.03,
        "hw_sigma": 0.0,
    })
    m["euribor_zeros"] = [round(z + 0.0015, 6) for z in m["eur_zeros"]]
    expiries = [0.25, 1, 2, 3, 5, 10]
    strikes = [0.02, 0.03, 0.04, 0.05]
    m["capfloor"] = {
        "quote_type": "black",
        "expiries": expiries,
        "strikes": strikes,
        "vols": [
            [round(0.29 - 0.025 * math.log(1 + e) + 1.5 * (k - 0.03) ** 2 / 0.01
                   - 0.8 * (k - 0.03), 6) for k in strikes]
            for e in expiries
        ],
    }
    assert all(len(m[k]) == n for k in ("kofr_zeros", "cd_zeros", "sofr_zeros"))

    trades = data["trades"]
    for t in trades:
        t["book"] = {
            "IRS": "금리 트레이딩",
            "CRS": "통화 트레이딩",
            "SWAPTION": "옵션 트레이딩",
        }.get(t["type"], "구조화채권")
        t["projection"] = t["rating"]
        t["engine"] = "auto"
        t["currency"] = "USD"
        t["cms_tenor"] = 5
    trades[0]["projection"] = "CD"
    trades[1]["projection"] = "CD"
    trades[2]["projection"] = "CD"

    def add(id_, name, type_, rating, notional, maturity, book, **kw):
        t = deepcopy(trades[0])
        t.update({
            "id": id_, "name": name, "type": type_, "rating": rating,
            "projection": rating, "notional": notional * 100_000_000,
            "maturity": maturity, "direction": 1, "expiry": 1,
            "fixed": 0.032, "spread": 0.0, "book": book,
        })
        t.update(kw)
        trades.append(t)

    add("CRS-002", "2년 KRW/EUR 통화스왑", "CRS", "KTB", 50, 2, "통화 트레이딩",
        projection="CD", currency="EUR", fx_initial=1500.0)
    add("FRA-001", "1년 후 3개월 FRA", "FRA", "KTB", 100, 1.25, "금리 트레이딩",
        projection="CD", expiry=1, fixed=0.031)
    add("OIS-001", "2년 KOFR OIS", "OIS", "KTB", 100, 2, "금리 트레이딩",
        projection="KOFR", fixed=0.029)
    add("BND-001", "AA+ 5년 고정금리 채권", "BOND", "AA+", 50, 5, "채권", fixed=0.036)
    add("CAP-001", "3년 CD 캡", "CAP", "KTB", 100, 3, "옵션 트레이딩",
        projection="CD", fixed=0.035)
    add("FLR-001", "3년 CD 플로어", "FLOOR", "KTB", 80, 3, "옵션 트레이딩",
        projection="CD", fixed=0.028)
    add("BER-001", "5년 버뮤다 페이저 스왑션", "BERMUDAN", "KTB", 100, 5, "옵션 트레이딩",
        expiry=1, fixed=0.033, option="payer")
    add("CMS-001", "3년 CMS 스왑", "CMS", "KTB", 50, 3, "구조화채권",
        fixed=0.033, cms_tenor=5)
    add("CAL-001", "AA 5년 콜러블 채권", "CALLABLE_NOTE", "AA", 50, 5, "구조화채권",
        expiry=1, fixed=0.041)

    data["settings"].update({"measure": "spot", "random": "pseudo", "pricing_mode": "lmm"})
    return data
