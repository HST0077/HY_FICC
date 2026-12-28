"""Local persistence for the latest applied portfolio and market configuration."""
from __future__ import annotations

import json
import os
import sqlite3
from contextlib import closing
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def database_path() -> Path:
    return Path(os.environ.get("FICC_DB", str(ROOT / "build" / "hedging.sqlite3")))


def _connect() -> sqlite3.Connection:
    path = database_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(path, timeout=10)
    conn.execute(
        "CREATE TABLE IF NOT EXISTS configuration ("
        "id INTEGER PRIMARY KEY CHECK (id = 1), payload TEXT NOT NULL)"
    )
    return conn


def save(payload: dict) -> None:
    with closing(_connect()) as conn, conn:
        conn.execute(
            "INSERT INTO configuration(id, payload) VALUES (1, ?) "
            "ON CONFLICT(id) DO UPDATE SET payload = excluded.payload",
            (json.dumps(payload, ensure_ascii=False, allow_nan=False),),
        )


def load() -> dict | None:
    with closing(_connect()) as conn:
        row = conn.execute("SELECT payload FROM configuration WHERE id = 1").fetchone()
    return json.loads(row[0]) if row else None
