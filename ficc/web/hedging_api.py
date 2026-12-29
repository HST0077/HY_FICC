from __future__ import annotations

import asyncio
import math
from copy import deepcopy
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

from fastapi import APIRouter, Body, HTTPException, WebSocket, WebSocketDisconnect
from fastapi.responses import FileResponse
from starlette.concurrency import run_in_threadpool

from ficc.hedging import storage
from ficc.hedging.sample import sample_data
from ficc.hedging.service import EngineUnavailable, InputError, calculate

router = APIRouter()
STATIC = Path(__file__).resolve().parent / "static" / "hedging"

BUY_SELL = ["매수", "매도"]
PRODUCTS = [
    {"type": "IRS", "label": "이자율스왑 (IRS)", "directions": ["고정금리 수취", "고정금리 지급"]},
    {"type": "CRS", "label": "통화스왑 (CRS)", "directions": ["KRW 수취 / 외화 지급", "KRW 지급 / 외화 수취"]},
    {"type": "FRA", "label": "선도금리계약 (FRA)", "directions": ["변동금리 수취", "변동금리 지급"]},
    {"type": "BOND", "label": "고정금리 채권", "directions": BUY_SELL},
    {"type": "OIS", "label": "KOFR 오버나이트 스왑 (OIS)", "directions": ["고정금리 수취", "고정금리 지급"]},
    {"type": "SWAPTION", "label": "유럽형 스왑션", "directions": BUY_SELL},
    {"type": "CAP", "label": "캡", "directions": BUY_SELL},
    {"type": "FLOOR", "label": "플로어", "directions": BUY_SELL},
    {"type": "BERMUDAN", "label": "버뮤다 스왑션", "directions": BUY_SELL},
    {"type": "CMS", "label": "CMS 스왑", "directions": ["CMS 수취", "CMS 지급"]},
    {"type": "RANGE_ACCRUAL", "label": "레인지 구조화채권", "directions": BUY_SELL},
    {"type": "CAPPED_FLOATER", "label": "캡·플로어 구조화채권", "directions": BUY_SELL},
    {"type": "AUTOCALL", "label": "조기상환 구조화채권", "directions": BUY_SELL},
    {"type": "CALLABLE_NOTE", "label": "콜러블 채권", "directions": BUY_SELL},
    {"type": "FX_FORWARD", "label": "외환선도", "directions": ["외화 매수", "외화 매도"]},
]


class Monitor:
    def __init__(self):
        self.clients: set[WebSocket] = set()
        self.lock = asyncio.Lock()
        self.state: dict | None = None
        self.revision = 0
        self.demo: asyncio.Task | None = None
        self.tick = 0

    async def broadcast(self, message: dict):
        dead = []
        for client in list(self.clients):
            try:
                await asyncio.wait_for(client.send_json(message), timeout=5)
            except Exception:
                dead.append(client)
        for client in dead:
            self.clients.discard(client)

    async def apply(self, payload: dict, source: str = "configuration") -> dict:
        # Caller holds self.lock.
        result = await run_in_threadpool(calculate, payload)
        if source != "demo":
            await run_in_threadpool(storage.save, payload)
        self.revision += 1
        self.state = {
            "type": "update",
            "revision": self.revision,
            "source": source,
            "timestamp": datetime.now(timezone.utc).isoformat(),
            "input": deepcopy(payload),
            "result": result,
            "streaming": self.demo is not None and not self.demo.done(),
        }
        await self.broadcast(self.state)
        return self.state

    async def ensure(self) -> dict:
        if self.state is None:
            async with self.lock:
                if self.state is None:
                    saved = await run_in_threadpool(storage.load)
                    try:
                        await self.apply(saved if saved is not None else sample_data(), "initial")
                    except InputError:
                        if saved is None:
                            raise
                        await self.apply(sample_data(), "initial")
        return self.state

    async def stop_demo(self):
        task = self.demo
        self.demo = None
        if task is not None and task is not asyncio.current_task() and not task.done():
            task.cancel()
            try:
                await task
            except asyncio.CancelledError:
                pass
        if self.state is not None:
            self.state["streaming"] = False

    async def run_demo(self, interval: float):
        try:
            while self.clients:
                await asyncio.sleep(interval)
                async with self.lock:
                    self.tick += 1
                    payload = deepcopy(self.state["input"])
                    market = payload["market"]
                    shift = 2.0 * math.sin(self.tick * 1.3) / 10000
                    for curve in market["curves"]:
                        curve["zeros"] = [round(z + shift, 8) for z in curve["zeros"]]
                    for key in ("kofr_zeros", "cd_zeros"):
                        if key in market:
                            market[key] = [round(z + shift, 8) for z in market[key]]
                    market["fx_spot"] = round(market["fx_spot"] * (1 + 0.0005 * math.cos(self.tick)), 4)
                    await self.apply(payload, "demo")
        except asyncio.CancelledError:
            raise
        except Exception as exc:
            if self.state is not None:
                self.state["streaming"] = False
            await self.broadcast({"type": "error", "detail": f"샘플 스트리밍이 중지되었습니다: {exc}"})
        finally:
            if self.demo is asyncio.current_task():
                self.demo = None
                if self.state is not None:
                    self.state["streaming"] = False
                await self.broadcast({"type": "stream_status", "streaming": False})


monitor = Monitor()


def http_error(exc: Exception) -> HTTPException:
    if isinstance(exc, InputError):
        return HTTPException(status_code=422, detail=str(exc))
    return HTTPException(status_code=503, detail=str(exc))


@router.get("/hedging")
@router.get("/hedging/")
def hedging_page():
    path = STATIC / "index.html"
    if not path.is_file():
        raise HTTPException(status_code=503, detail="프론트엔드를 빌드하세요: cd frontend && npm install && npm run build")
    return FileResponse(path)


@router.get("/api/hedging/sample")
def get_sample():
    return {"input": sample_data(), "products": PRODUCTS, "hosted": storage.published()}


@router.post("/api/hedging/analyze")
def post_analyze(payload: dict[str, Any] = Body(...)):
    try:
        return calculate(payload)
    except (InputError, EngineUnavailable) as exc:
        raise http_error(exc) from exc


@router.post("/api/hedging/price")
def post_price(payload: dict[str, Any] = Body(...)):
    """Price a single trade without changing the monitored portfolio."""
    if "market" not in payload or "trade" not in payload:
        raise HTTPException(status_code=422, detail="market과 trade가 필요합니다.")
    settings = deepcopy(payload.get("settings", {}))
    if not isinstance(settings, dict):
        raise HTTPException(status_code=422, detail="settings는 객체여야 합니다.")
    settings.setdefault("risk", False)
    try:
        result = calculate({"market": payload["market"], "trades": [payload["trade"]], "settings": settings})
    except (InputError, EngineUnavailable) as exc:
        raise http_error(exc) from exc
    return {
        "trade": result["trades"][0] if result["trades"] else None,
        "elapsed_ms": result["elapsed_ms"],
        "binding": result["binding"],
    }


@router.get("/api/hedging/configuration")
async def get_configuration():
    try:
        if storage.published():
            from ficc.web import hosted_portfolio
            return await run_in_threadpool(hosted_portfolio.current)
        return await monitor.ensure()
    except (InputError, EngineUnavailable, storage.StorageUnavailable) as exc:
        raise http_error(exc) from exc


@router.put("/api/hedging/configuration")
async def put_configuration(payload: dict[str, Any] = Body(...)):
    try:
        if storage.published():
            from ficc.web import hosted_portfolio
            return await run_in_threadpool(hosted_portfolio.apply, payload)
        async with monitor.lock:
            return await monitor.apply(payload)
    except (InputError, EngineUnavailable, storage.StorageUnavailable) as exc:
        raise http_error(exc) from exc


@router.get("/api/hedging/revision")
def get_revision():
    try:
        if storage.published():
            return {"revision": storage.revision()}
        return {"revision": monitor.revision}
    except storage.StorageUnavailable as exc:
        raise http_error(exc) from exc


@router.post("/api/hedging/demo")
def post_demo(payload: dict[str, Any] = Body(...)):
    """Calculate one transient demo update when WebSocket transport is unavailable."""
    from ficc.web import hosted_portfolio

    data = payload.get("input")
    tick = payload.get("tick")
    revision = payload.get("revision")
    if (not isinstance(data, dict) or not isinstance(data.get("market"), dict)
            or type(tick) is not int or not 1 <= tick <= 1_000_000
            or type(revision) is not int or revision < 0):
        raise HTTPException(status_code=422, detail="샘플 스트리밍 입력이 잘못되었습니다.")
    try:
        market = data["market"]
        curves = market.get("curves")
        if not isinstance(curves, list) or len(curves) > 20:
            raise InputError("수익률 곡선 입력이 잘못되었습니다.")
        for curve in curves:
            if not isinstance(curve, dict) or not isinstance(curve.get("zeros"), list) or len(curve["zeros"]) > 20:
                raise InputError("수익률 곡선 입력이 잘못되었습니다.")
        for key in ("kofr_zeros", "cd_zeros"):
            if key in market and (not isinstance(market[key], list) or len(market[key]) > 20):
                raise InputError("수익률 곡선 입력이 잘못되었습니다.")
        if storage.published():
            saved_revision = storage.revision()
            if saved_revision != revision:
                return hosted_portfolio.current()
        return hosted_portfolio.demo(data, revision, tick)
    except (InputError, EngineUnavailable, storage.StorageUnavailable) as exc:
        raise http_error(exc) from exc
    except (TypeError, KeyError, ValueError):
        raise HTTPException(status_code=422, detail="샘플 스트리밍 입력이 잘못되었습니다.") from None


@router.websocket("/api/hedging/stream")
async def stream(websocket: WebSocket):
    if storage.published():
        from ficc.web import hosted_portfolio
        await hosted_portfolio.stream(websocket)
        return
    await websocket.accept()
    try:
        await monitor.ensure()
        # Serialize registration with updates so the initial snapshot cannot
        # arrive after a newer broadcast.
        async with monitor.lock:
            await websocket.send_json(monitor.state)
            monitor.clients.add(websocket)
        while True:
            message = await websocket.receive_json()
            if not isinstance(message, dict):
                await websocket.send_json({"type": "error", "detail": "메시지 형식이 잘못되었습니다."})
                continue
            action = message.get("action")
            if action == "start":
                try:
                    interval = float(message.get("interval", 5))
                    if not math.isfinite(interval) or not 2 <= interval <= 300:
                        raise ValueError()
                except (TypeError, ValueError):
                    await websocket.send_json({"type": "error", "detail": "스트리밍 간격은 2~300초여야 합니다."})
                    continue
                await monitor.stop_demo()
                monitor.demo = asyncio.create_task(monitor.run_demo(interval))
                monitor.state["streaming"] = True
                await monitor.broadcast({"type": "stream_status", "streaming": True})
            elif action == "stop":
                await monitor.stop_demo()
                await monitor.broadcast({"type": "stream_status", "streaming": False})
            elif action == "ping":
                await websocket.send_json({"type": "pong"})
            else:
                await websocket.send_json({"type": "error", "detail": "지원하지 않는 요청입니다."})
    except WebSocketDisconnect:
        pass
    except (InputError, EngineUnavailable) as exc:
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
    finally:
        monitor.clients.discard(websocket)
        if not monitor.clients:
            await monitor.stop_demo()
