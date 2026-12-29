from copy import deepcopy
import math

import pytest
from fastapi.testclient import TestClient

from ficc.hedging.sample import sample_data
from ficc.hedging.service import InputError, calculate, load_engine
from ficc.web import hedging_api
from ficc.web.server import app


@pytest.fixture
def data():
    return sample_data()


@pytest.fixture(scope="module")
def portfolio():
    return calculate(sample_data())


def single(data, trade_id, **settings):
    d = deepcopy(data)
    d["trades"] = [t for t in d["trades"] if t["id"] == trade_id]
    d["settings"].update(settings)
    return d


@pytest.mark.parametrize("discount", ["KTB", "KOFR"])
@pytest.mark.parametrize("trade_id", ["IRS-001", "CRS-001", "CRS-002", "OIS-001"])
def test_par_swaps_reprice_to_zero(data, discount, trade_id):
    d = single(data, trade_id, risk=False)
    d["market"]["discount_curve"] = discount
    t = d["trades"][0]
    t["projection"] = discount
    if t["type"] == "CRS":
        t["fx_initial"] = d["market"]["eur_fx_spot"] if t["currency"] == "EUR" else d["market"]["fx_spot"]
    if t["type"] == "OIS" and discount != "KOFR":
        # KOFR projected OIS discounted on KTB is a multi-curve trade.
        t["engine"] = "analytic"
    initial = calculate(d)["trades"][0]
    if t["type"] == "CRS":
        t["spread"] = initial["par_rate"]
    else:
        t["fixed"] = initial["par_rate"]
    result = calculate(d)["trades"][0]
    assert abs(result["pv"]) < 1.0  # KRW, on notionals of billions
    assert abs(result["benchmark"]) < 1.0


@pytest.mark.parametrize("trade_id", ["IRS-001", "CRS-001", "CRS-002"])
def test_multicurve_par_swaps_analytic(data, trade_id):
    d = single(data, trade_id, risk=False, pricing_mode="hybrid")
    t = d["trades"][0]
    if t["type"] == "CRS":
        t["fx_initial"] = d["market"]["eur_fx_spot"] if t["currency"] == "EUR" else d["market"]["fx_spot"]
    par = calculate(d)["trades"][0]["par_rate"]
    t["spread" if t["type"] == "CRS" else "fixed"] = par
    assert abs(calculate(d)["trades"][0]["pv"]) < 1.0


def test_key_rate_dv01_matches_independent_bond_calculation(data):
    d = single(data, "BND-001")
    t = d["trades"][0]
    m = d["market"]
    zeros = next(c["zeros"] for c in m["curves"] if c["rating"] == t["rating"])
    tenors = m["tenors"]

    def value(z):
        total = 0.0
        n = int(t["maturity"] * 4)
        for k in range(1, n + 1):
            time = k / 4
            if time <= tenors[0]:
                rate = z[0]
            elif time >= tenors[-1]:
                rate = z[-1]
            else:
                j = next(j for j in range(1, len(tenors)) if tenors[j] >= time)
                w = (time - tenors[j - 1]) / (tenors[j] - tenors[j - 1])
                rate = z[j - 1] * (1 - w) + z[j] * w
            cf = t["notional"] * (t["fixed"] / 4 + (1 if k == n else 0))
            total += cf * math.exp(-rate * time)
        return total

    r = calculate(d)
    expected = []
    for i in range(len(tenors)):
        up, down = zeros[:], zeros[:]
        up[i] += 0.001
        down[i] -= 0.001
        expected.append((value(up) - value(down)) / 20)
    actual = [k["before"] for k in r["key_rates"]]
    assert actual == pytest.approx(expected, abs=1.0)
    assert sum(actual) == pytest.approx(r["summary"]["delta"], rel=0.002)
    assert r["summary"]["delta"] < 0


def test_pv01_table_matches_independent_bond_and_risk_totals(data, portfolio):
    ratings = ["KTB", "AAA", "AA+", "AA", "AA-", "A+", "A", "A-", "BBB+", "BBB", "BBB-", "BB+", "BB"]
    table = portfolio["pv01"]
    assert table["unit"] == "KRW"
    assert table["bump_bp"] == 1
    assert table["ratings"] == ratings
    assert [row["curve"] for row in table["rows"][:13]] == ratings
    assert all(row["credit"] for row in table["rows"][:13])
    assert {row["curve"] for row in table["rows"][13:]} <= {"KOFR", "CD"}
    assert table["tenors"] == pytest.approx(data["market"]["tenors"])

    for row in table["rows"]:
        assert len(row["values"]) == len(table["tenors"])
        assert row["total"] == pytest.approx(sum(row["values"]), abs=0.01)
    for k, total in enumerate(table["column_totals"]):
        assert total == pytest.approx(sum(row["values"][k] for row in table["rows"]), abs=0.01)
    assert table["total"] == pytest.approx(sum(table["column_totals"]), abs=0.01)
    assert table["total"] == pytest.approx(sum(row["before"] for row in portfolio["key_rates"]), rel=0.002)
    assert table["total"] == pytest.approx(portfolio["summary"]["delta"], rel=0.02)

    d = single(data, "BND-001", pricing_mode="hybrid")
    t = d["trades"][0]
    m = d["market"]
    zeros = next(c["zeros"] for c in m["curves"] if c["rating"] == t["rating"])
    tenors = m["tenors"]

    def value(z):
        total = 0.0
        n = int(t["maturity"] * 4)
        for k in range(1, n + 1):
            time = k / 4
            if time <= tenors[0]:
                rate = z[0]
            elif time >= tenors[-1]:
                rate = z[-1]
            else:
                j = next(j for j in range(1, len(tenors)) if tenors[j] >= time)
                w = (time - tenors[j - 1]) / (tenors[j] - tenors[j - 1])
                rate = z[j - 1] * (1 - w) + z[j] * w
            cf = t["notional"] * (t["fixed"] / 4 + (1 if k == n else 0))
            total += cf * math.exp(-rate * time)
        return total

    bond = calculate(d)["pv01"]
    row = next(r for r in bond["rows"] if r["curve"] == t["rating"])
    expected = []
    for i in range(len(tenors)):
        up, down = zeros[:], zeros[:]
        up[i] += 0.001
        down[i] -= 0.001
        expected.append((value(up) - value(down)) / 20)
    assert row["values"] == pytest.approx(expected, abs=1.0)
    for other in bond["rows"]:
        if other["curve"] != t["rating"]:
            assert other["values"] == pytest.approx([0.0] * len(tenors), abs=1.0)

    changed = single(data, "BND-001", pricing_mode="hybrid")
    changed["trades"][0]["notional"] *= 2
    doubled = calculate(changed)["pv01"]
    doubled_row = next(r for r in doubled["rows"] if r["curve"] == t["rating"])
    assert doubled_row["total"] == pytest.approx(2 * row["total"], rel=1e-6)


def test_sample_portfolio_and_calibration(portfolio):
    r = portfolio
    assert r["binding"] == "pybind11"
    assert len(r["trades"]) == 17
    assert len(r["simulation"]) == 15
    assert max(c["rmse"] for c in r["calibration"]) < 0.0001
    assert r["lmm_rmse"] < 0.02
    assert r["summary"]["pv"] == pytest.approx(sum(t["pv"] for t in r["trades"]))
    mapped = sum(sum(m["pv"]) for m in r["cashflow_mapping"])
    assert mapped == pytest.approx(sum(t["pv"] for t in r["trades"]), rel=1e-8)
    for t in r["trades"]:
        assert math.isfinite(t["pv"])
        assert sum(c["pv"] for c in t["cashflows"]) == pytest.approx(t["pv"], abs=2.0)


def test_hedges_and_scenarios(portfolio):
    r = portfolio
    hs = r["hedge_summary"]
    assert abs(hs["delta_after"]) < abs(hs["delta_before"]) * 0.2
    parallel = [s for s in r["stress"] if s["kind"] in ("stress", "base")]
    assert parallel[0]["shock_bp"] == -200
    assert parallel[-1]["shock_bp"] == 200
    assert all(s["available"] for s in r["stress"])
    assert {s["kind"] for s in r["stress"]} >= {"steepener", "flattener"}
    for k, row in enumerate(r["key_rates"]):
        expected = row["before"] + sum(
            h["notional"] / h["unit_notional"] * h["unit_key_rates"][k] for h in r["hedges"]
        )
        assert row["after"] == pytest.approx(expected, abs=1)


@pytest.mark.parametrize("measure,random", [
    ("spot", "pseudo"), ("terminal", "pseudo"), ("spot", "sobol"), ("terminal", "sobol"),
])
def test_measures_and_random_generators(data, measure, random):
    d = deepcopy(data)
    d["trades"] = [t for t in d["trades"] if t["id"] in ("IRS-001", "CRS-001", "BND-001", "SWP-001")]
    d["settings"].update(measure=measure, random=random, risk=False, paths=4000)
    r = calculate(d)
    for t in r["trades"]:
        tolerance = max(5 * t["standard_error"], 0.0005 * t["notional"])
        assert abs(t["pv"] - t["benchmark"]) < tolerance, t["id"]


def test_reproducibility(data):
    d = single(data, "SWP-001", risk=False, paths=200)
    a, b = calculate(d), calculate(d)
    assert a["trades"][0]["pv"] == pytest.approx(b["trades"][0]["pv"], abs=0.01)


def test_cap_floor_parity_and_normal_quotes(data):
    d = deepcopy(data)
    cap = next(t for t in d["trades"] if t["id"] == "CAP-001")
    floor = deepcopy(cap)
    floor.update(id="FLOOR-PARITY", type="FLOOR")
    cap["engine"] = floor["engine"] = "analytic"
    d["trades"] = [cap, floor]
    d["settings"]["risk"] = False
    r = calculate(d)

    m = d["market"]
    ts = m["tenors"]

    def df(z, time):
        if time <= ts[0]:
            rate = z[0]
        elif time >= ts[-1]:
            rate = z[-1]
        else:
            j = next(j for j in range(1, len(ts)) if ts[j] >= time)
            w = (time - ts[j - 1]) / (ts[j] - ts[j - 1])
            rate = z[j - 1] * (1 - w) + z[j] * w
        return math.exp(-rate * time)

    expected = 0
    for k in range(12):
        a, b = k / 4, (k + 1) / 4
        forward = (df(m["cd_zeros"], a) / df(m["cd_zeros"], b) - 1) / 0.25
        expected += cap["notional"] * 0.25 * (forward - cap["fixed"]) * df(m["kofr_zeros"], b)
    assert r["trades"][0]["pv"] - r["trades"][1]["pv"] == pytest.approx(expected, abs=2)

    # Equivalent normal swaption quotes should produce the same calibrated prices.
    sw = single(data, "SWP-001", risk=False, pricing_mode="hybrid")
    black = calculate(sw)
    for s, c in zip(sw["market"]["swaptions"], black["calibration"]):
        s["quote_type"] = "normal"
        s["vols"] = [v * c["forward"] for v in s["vols"]]
    normal = calculate(sw)
    assert normal["trades"][0]["pv"] == pytest.approx(black["trades"][0]["pv"], rel=0.15)
    assert all(math.isfinite(c["sabr_atm"]) for c in normal["calibration"])


def test_bermudan_is_at_least_european(data):
    d = single(data, "BER-001", risk=False, paths=2000)
    berm = d["trades"][0]
    berm["engine"] = "tree"
    tree = calculate(d)["trades"][0]
    berm["engine"] = "mc"
    lsm = calculate(d)["trades"][0]
    assert tree["pricing_engine"] == "Hull-White 트리"
    assert lsm["pricing_engine"] == "LMM Longstaff-Schwartz"
    assert tree["pv"] > 0 and lsm["pv"] > 0
    assert lsm["pv"] == pytest.approx(tree["pv"], rel=0.35)

    european = deepcopy(berm)
    european.update(type="SWAPTION", engine="analytic")
    d["trades"] = [european]
    eu = calculate(d)["trades"][0]["pv"]
    assert lsm["pv"] > eu * 0.9


@pytest.mark.parametrize("change", [
    lambda d: d["market"]["curves"].pop(),
    lambda d: d["market"]["correlation"][0].__setitem__(1, -1),
    lambda d: d["trades"][0].update(maturity=0.3),
    lambda d: d["trades"][0].update(type="UNKNOWN"),
    lambda d: d["trades"][1].update(id=d["trades"][0]["id"]),
    lambda d: d["settings"].update(measure="unknown"),
    lambda d: d["trades"][0].update(engine="tree"),
])
def test_invalid_inputs(data, change):
    change(data)
    with pytest.raises(InputError):
        calculate(data)


def test_rest_and_websocket(data, tmp_path, monkeypatch):
    monkeypatch.setenv("FICC_DB", str(tmp_path / "test.sqlite3"))
    monkeypatch.setattr(hedging_api, "monitor", hedging_api.Monitor())
    client = TestClient(app)
    assert client.get("/hedging").status_code == 200
    assert client.get("/").status_code == 200
    assert len(client.get("/api/hedging/sample").json()["products"]) == 15
    assert "BERMUDAN" in load_engine().instruments()

    d = single(data, "IRS-001", paths=200)
    priced = client.post("/api/hedging/price", json={"market": d["market"], "trade": d["trades"][0]})
    assert priced.status_code == 200
    assert priced.json()["trade"]["id"] == "IRS-001"

    with client.websocket_connect("/api/hedging/stream") as ws:
        initial = ws.receive_json()
        assert initial["type"] == "update"
        saved = client.put("/api/hedging/configuration", json=d)
        assert saved.status_code == 200
        update = ws.receive_json()
        assert update["revision"] == initial["revision"] + 1
        assert update["result"]["summary"]["count"] == 1

        bad = deepcopy(d)
        bad["trades"][0]["maturity"] = -1
        assert client.put("/api/hedging/configuration", json=bad).status_code == 422
        assert client.get("/api/hedging/configuration").json()["revision"] == update["revision"]

        ws.send_json({"action": "start", "interval": 2})
        assert ws.receive_json() == {"type": "stream_status", "streaming": True}
        tick = ws.receive_json()
        assert tick["source"] == "demo"
        assert tick["input"]["market"] != d["market"]
        ws.send_json({"action": "stop"})
        assert ws.receive_json()["streaming"] is False

    empty = deepcopy(d)
    empty["trades"] = []
    response = client.post("/api/hedging/analyze", json=empty)
    assert response.status_code == 200
    assert response.json()["trades"] == []
