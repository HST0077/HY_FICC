"""Persistence for the latest applied portfolio and market configuration."""
from __future__ import annotations

import json
import logging
import os
import sqlite3
import threading
from contextlib import closing
from contextvars import ContextVar
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MIGRATIONS = ROOT / "migrations"
log = logging.getLogger(__name__)

# (stage, verified viewer id), set only by the hosted request middleware.
viewer: ContextVar[tuple[str, str] | None] = ContextVar("hedging_viewer", default=None)
_migration_lock = threading.Lock()
_migrated = False


class StorageUnavailable(RuntimeError):
    pass


def published() -> bool:
    return bool(os.environ.get("CURSOR_APP_ID", "").strip() or os.environ.get("VERCEL", "").strip())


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


def _postgres(query: str, params: tuple = (), *, fetch: bool = False):
    global _migrated
    url = os.environ.get("DATABASE_URL", "").strip()
    if not url:
        raise StorageUnavailable("데이터베이스 연결이 설정되지 않았습니다. Postgres 데이터베이스를 설정하고 다시 게시하세요.")
    try:
        import psycopg

        # Transaction poolers do not support session-level prepared statements.
        with psycopg.connect(url, connect_timeout=10, prepare_threshold=None) as conn:
            conn.execute("SET LOCAL statement_timeout = '15s'")
            with _migration_lock:
                if not _migrated:
                    conn.execute("SET LOCAL lock_timeout = '15s'")
                    conn.execute("SELECT pg_advisory_xact_lock(7272741)")
                    conn.execute(
                        "CREATE TABLE IF NOT EXISTS schema_migrations "
                        "(name TEXT PRIMARY KEY, applied_at TIMESTAMPTZ NOT NULL DEFAULT now())"
                    )
                    done = {r[0] for r in conn.execute("SELECT name FROM schema_migrations").fetchall()}
                    files = sorted(MIGRATIONS.glob("*.sql"))
                    if not files:
                        raise StorageUnavailable("데이터베이스 초기화 파일을 찾을 수 없습니다.")
                    for file in files:
                        if file.name not in done:
                            conn.execute(file.read_text(encoding="utf-8"))
                            conn.execute("INSERT INTO schema_migrations(name) VALUES (%s)", (file.name,))
            result = conn.execute(query, params)
            row = result.fetchone() if fetch else None
        _migrated = True
        return row
    except StorageUnavailable:
        raise
    except Exception as exc:
        # Database exceptions can contain connection details; log only the type.
        log.error("PostgreSQL operation failed (%s)", type(exc).__name__)
        raise StorageUnavailable("데이터베이스에 연결하거나 데이터를 저장·조회할 수 없습니다. 잠시 후 다시 시도하세요.") from None


def _use_postgres() -> bool:
    if published():
        return True
    return bool(os.environ.get("DATABASE_URL", "").strip())


def _owner() -> tuple[str, str]:
    owner = viewer.get()
    if owner is not None:
        return owner
    if published():
        raise StorageUnavailable("로그인이 필요합니다.")
    return ("production", "local")


def load_record() -> tuple[dict | None, int]:
    stage, owner = _owner()
    row = _postgres(
        "SELECT payload, revision FROM hedging_configurations WHERE stage = %s AND owner = %s",
        (stage, owner),
        fetch=True,
    )
    return (row[0], int(row[1])) if row else (None, 0)


def save_record(payload: dict) -> int:
    stage, owner = _owner()
    encoded = json.dumps(payload, ensure_ascii=False, allow_nan=False)
    row = _postgres(
        "INSERT INTO hedging_configurations(stage, owner, payload, revision) "
        "VALUES (%s, %s, %s::jsonb, 1) "
        "ON CONFLICT(stage, owner) DO UPDATE SET payload = excluded.payload, "
        "revision = hedging_configurations.revision + 1, updated_at = now() "
        "RETURNING revision",
        (stage, owner, encoded),
        fetch=True,
    )
    return int(row[0])


def revision() -> int:
    stage, owner = _owner()
    row = _postgres(
        "SELECT revision FROM hedging_configurations WHERE stage = %s AND owner = %s",
        (stage, owner),
        fetch=True,
    )
    return int(row[0]) if row else 0


def migrate() -> None:
    _postgres("SELECT 1", fetch=True)


def save(payload: dict) -> None:
    if _use_postgres():
        save_record(payload)
        return
    with closing(_connect()) as conn, conn:
        conn.execute(
            "INSERT INTO configuration(id, payload) VALUES (1, ?) "
            "ON CONFLICT(id) DO UPDATE SET payload = excluded.payload",
            (json.dumps(payload, ensure_ascii=False, allow_nan=False),),
        )


def load() -> dict | None:
    if _use_postgres():
        return load_record()[0]
    with closing(_connect()) as conn:
        row = conn.execute("SELECT payload FROM configuration WHERE id = 1").fetchone()
    return json.loads(row[0]) if row else None
