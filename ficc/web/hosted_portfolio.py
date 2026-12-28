"""Per-viewer portfolio state for serverless hosting, backed by PostgreSQL."""
from __future__ import annotations

import asyncio
import math
import time
from collections import OrderedDict
from copy import deepcopy
from datetime import datetime, timezone

from fastapi import WebSocket, WebSocketDisconnect
from starlette.concurrency import run_in_threadpool

from ficc.hedging import storage
from ficc.hedging.sample import sample_data
from ficc.hedging.service import EngineUnavailable, InputError, calculate

_cache: OrderedDict[tuple, dict] = OrderedDict()
CONNECTION_SECONDS = 240


def _owner() -> tuple[str, str]:
    owner = storage.viewer.get()
    if owner is None:
        raise storage.StorageUnavailable("로그인이 필요합니다.")
    return owner


def _snapshot(payload: dict, result: dict, revision: int, source: str, streaming: bool = False) -> dict:
    return {
        "type": "update",
        "hosted": True,
        "revision": revision,
        "source": source,
        "timestamp": datetime.now(timezone.utc).isoformat(),
        "input": deepcopy(payload),
        "result": result,
        "streaming": streaming,
    }


def _remember(owner: tuple[str, str], state: dict) -> dict:
    _cache.pop(owner, None)
    _cache[owner] = state
    while len(_cache) > 8:
        _cache.popitem(last=False)
    return state


def current() -> dict:
    owner = _owner()
    payload, revision = storage.load_record()
    cached = _cache.get(owner)
    if cached is not None and cached["revision"] == revision:
        _cache.move_to_end(owner)
        return deepcopy(cached)
    data = payload if payload is not None else sample_data()
    return deepcopy(_remember(owner, _snapshot(data, calculate(data), revision, "initial")))


def apply(payload: dict) -> dict:
    owner = _owner()
    result = calculate(payload)
    revision = storage.save_record(payload)
    return deepcopy(_remember(owner, _snapshot(payload, result, revision, "configuration")))


def demo(payload: dict, revision: int, tick: int) -> dict:
    data = deepcopy(payload)
    market = data["market"]
    shift = 2.0 * math.sin(tick * 1.3) / 10000
    for curve in market["curves"]:
        curve["zeros"] = [round(z + shift, 8) for z in curve["zeros"]]
    for key in ("kofr_zeros", "cd_zeros"):
        if key in market:
            market[key] = [round(z + shift, 8) for z in market[key]]
    market["fx_spot"] = round(market["fx_spot"] * (1 + 0.0005 * math.cos(tick)), 4)
    return _snapshot(data, calculate(data), revision, "demo", streaming=True)


async def stream(websocket: WebSocket) -> None:
    await websocket.accept()
    try:
        state = await run_in_threadpool(current)
        await websocket.send_json(state)
        started = time.monotonic()
        streaming = False
        interval = 5.0
        tick = 0
        next_tick = 0.0
        next_poll = started + 3.0

        while True:
            now = time.monotonic()
            remaining = CONNECTION_SECONDS - (now - started)
            if remaining <= 0:
                await websocket.close(code=1000)
                return
            deadline = min(next_poll, started + CONNECTION_SECONDS)
            if streaming:
                deadline = min(deadline, next_tick)
            try:
                message = await asyncio.wait_for(websocket.receive_json(), timeout=max(0.01, deadline - now))
            except asyncio.TimeoutError:
                message = None

            if message is not None:
                if not isinstance(message, dict):
                    await websocket.send_json({"type": "error", "detail": "메시지 형식이 잘못되었습니다."})
                    continue
                action = message.get("action")
                if action == "start":
                    try:
                        requested = float(message.get("interval", 5))
                        if not math.isfinite(requested) or not 2 <= requested <= 300:
                            raise ValueError()
                    except (TypeError, ValueError):
                        await websocket.send_json({"type": "error", "detail": "스트리밍 간격은 2~300초여야 합니다."})
                        continue
                    interval = requested
                    streaming = True
                    next_tick = time.monotonic() + interval
                    await websocket.send_json({"type": "stream_status", "streaming": True})
                elif action == "stop":
                    streaming = False
                    await websocket.send_json({"type": "stream_status", "streaming": False})
                elif action == "ping":
                    await websocket.send_json({"type": "pong"})
                else:
                    await websocket.send_json({"type": "error", "detail": "지원하지 않는 요청입니다."})
                continue

            now = time.monotonic()
            if now >= next_poll:
                next_poll = now + 3.0
                revision = await run_in_threadpool(storage.revision)
                if revision != state["revision"]:
                    streaming = False
                    state = await run_in_threadpool(current)
                    await websocket.send_json(state)

            if streaming and time.monotonic() >= next_tick:
                tick += 1
                try:
                    updated = await run_in_threadpool(demo, state["input"], state["revision"], tick)
                except (InputError, EngineUnavailable) as exc:
                    streaming = False
                    await websocket.send_json({"type": "error", "detail": f"샘플 스트리밍이 중지되었습니다: {exc}"})
                    continue
                revision = await run_in_threadpool(storage.revision)
                if revision != state["revision"]:
                    streaming = False
                    state = await run_in_threadpool(current)
                else:
                    state = updated
                await websocket.send_json(state)
                next_tick = time.monotonic() + interval
    except WebSocketDisconnect:
        pass
    except (InputError, EngineUnavailable, storage.StorageUnavailable) as exc:
        try:
            await websocket.send_json({"type": "error", "detail": str(exc)})
            await websocket.close(code=1011)
        except Exception:
            pass
    except ValueError:
        try:
            await websocket.close(code=1003)
        except Exception:
            pass
