from copy import deepcopy
import json
import os
import time

import jwt
import pytest
from cryptography.hazmat.primitives.asymmetric import rsa
from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

from ficc.hedging import storage
from ficc.hedging.sample import sample_data
from ficc.web import hosted, hosted_portfolio
from ficc.web.server import app


@pytest.fixture(scope="module")
def key():
    return rsa.generate_private_key(public_exponent=65537, key_size=2048)


@pytest.fixture
def hosted_app(monkeypatch, key):
    url = os.environ.get("FICC_TEST_DATABASE_URL")
    if not url:
        pytest.skip("FICC_TEST_DATABASE_URL is required for PostgreSQL integration tests")
    monkeypatch.setenv("CURSOR_APP_ID", "test-app")
    monkeypatch.setenv("CURSOR_APP_IDENTITY_ISSUER", "https://issuer.example")
    monkeypatch.setenv("DATABASE_URL", url)
    monkeypatch.setattr(storage, "_migrated", False)
    hosted_portfolio._cache.clear()
    jwk = json.loads(jwt.algorithms.RSAAlgorithm.to_jwk(key.public_key()))
    jwk.update(kid="test", alg="RS256", use="sig")
    monkeypatch.setattr(hosted, "_keys", {"test": jwk})
    monkeypatch.setattr(hosted, "_fetched_at", time.monotonic())
    monkeypatch.setattr(hosted, "_failed_at", 0.0)
    storage.migrate()
    import psycopg
    with psycopg.connect(url) as conn:
        conn.execute("DELETE FROM hedging_configurations")
    yield TestClient(app)
    hosted_portfolio._cache.clear()


@pytest.fixture
def headers(key):
    def make(user="user:1", stage="production", **overrides):
        claims = {
            "iss": "https://issuer.example",
            "aud": "test-app",
            "sub": user,
            "exp": int(time.time()) + 300,
            "ver": 2,
            "kind": "person",
            "app_visibility": "private",
            "stage": stage,
        }
        claims.update(overrides)
        token = jwt.encode(claims, key, algorithm="RS256", headers={"kid": "test"})
        return {"x-cursor-identity-v2": token, "sec-fetch-site": "same-origin"}
    return make


def small():
    data = sample_data()
    data["trades"] = [deepcopy(data["trades"][0])]
    data["settings"].update(risk=False, paths=200)
    return data


def test_hosted_persistence_and_isolation(hosted_app, headers):
    client = hosted_app
    alice = headers()
    assert client.get("/", headers=alice).status_code == 200
    assert "hedging" in client.get("/", headers=alice).text
    assert client.get("/zero-curve", headers=alice).status_code == 200

    initial = client.get("/api/hedging/configuration", headers=alice)
    assert initial.status_code == 200
    assert initial.json()["result"]["binding"] == "pybind11"
    assert initial.headers["cache-control"] == "private, no-store"

    data = small()
    data["market"]["fx_spot"] += 10
    saved = client.put("/api/hedging/configuration", headers=alice, json=data)
    assert saved.status_code == 200, saved.text
    assert saved.json()["revision"] == 1

    # A fresh server instance must read the saved portfolio from PostgreSQL.
    hosted_portfolio._cache.clear()
    loaded = client.get("/api/hedging/configuration", headers=alice).json()
    assert loaded["input"] == data

    for other in (headers("user:2"), headers(stage="preview")):
        result = client.get("/api/hedging/configuration", headers=other).json()
        assert result["revision"] == 0
        assert len(result["input"]["trades"]) == 17

    bad = deepcopy(data)
    bad["trades"][0]["maturity"] = -1
    assert client.put("/api/hedging/configuration", headers=alice, json=bad).status_code == 422
    assert client.get("/api/hedging/configuration", headers=alice).json()["input"] == data

    with client.websocket_connect("/api/hedging/stream", headers=alice) as ws:
        assert ws.receive_json()["input"] == data
        ws.send_json({"action": "start", "interval": 2})
        assert ws.receive_json() == {"type": "stream_status", "streaming": True}
        tick = ws.receive_json()
        assert tick["source"] == "demo"
        assert tick["input"] != data
        ws.send_json({"action": "stop"})
        assert ws.receive_json() == {"type": "stream_status", "streaming": False}
    assert client.get("/api/hedging/configuration", headers=alice).json()["input"] == data

    demo = client.post("/api/hedging/demo", headers=alice,
                       json={"input": data, "tick": 1, "revision": 1})
    assert demo.status_code == 200, demo.text
    assert demo.json()["source"] == "demo"
    assert client.get("/api/hedging/configuration", headers=alice).json()["input"] == data


def test_hosted_rejects_unauthorized_and_cross_site_requests(hosted_app, headers, monkeypatch):
    client = hosted_app
    data = small()
    assert client.get("/api/hedging/configuration").status_code == 401
    for invalid in (
        headers(aud="another-app"),
        headers(exp=int(time.time()) - 300),
        headers(iss="https://other.example"),
        headers(app_visibility="public"),
        {"x-cursor-identity-v2": "invalid"},
    ):
        assert client.get("/api/hedging/configuration", headers=invalid).status_code == 401

    cross = {**headers(), "sec-fetch-site": "cross-site"}
    assert client.put("/api/hedging/configuration", headers=cross, json=data).status_code == 403
    missing = headers()
    missing.pop("sec-fetch-site")
    assert client.put("/api/hedging/configuration", headers=missing, json=data).status_code == 403

    with pytest.raises(WebSocketDisconnect):
        with client.websocket_connect("/api/hedging/stream", headers=cross):
            pass

    ai = client.post("/api/ai-extract", headers=headers(), json={
        "image_base64": "abc", "openai_base_url": "http://127.0.0.1/",
    })
    assert ai.status_code == 422

    monkeypatch.delenv("DATABASE_URL")
    assert client.get("/api/hedging/configuration", headers=headers()).status_code == 503
