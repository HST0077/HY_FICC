"""Authentication and request protections for the published application."""
from __future__ import annotations

import asyncio
import json
import os
import threading
import time
import urllib.request
from collections import OrderedDict, deque

from starlette.datastructures import Headers
from starlette.responses import JSONResponse

from ficc.hedging import storage

_keys_lock = threading.Lock()
_keys: dict = {}
_fetched_at = 0.0
_failed_at = 0.0

MAX_BODY = 2 * 1024 * 1024


class Unauthorized(Exception):
    pass


def _fetch_keys(issuer: str) -> dict:
    request = urllib.request.Request(issuer + "/keys", headers={"Accept": "application/json"})
    with urllib.request.urlopen(request, timeout=5) as response:
        data = json.loads(response.read(1024 * 1024))
    return {
        k["kid"]: k
        for k in data["keys"]
        if isinstance(k, dict) and k.get("kty") == "RSA" and isinstance(k.get("kid"), str)
        and k.get("alg", "RS256") == "RS256" and k.get("use", "sig") == "sig"
    }


def _key(issuer: str, kid: str | None):
    global _keys, _fetched_at, _failed_at
    with _keys_lock:
        now = time.monotonic()
        missing = not _keys or (kid is not None and kid not in _keys)
        if (missing or now - _fetched_at > 3600) and (
            not _failed_at or now - _failed_at >= 60
        ) and (not _fetched_at or now - _fetched_at >= 60):
            try:
                _keys = _fetch_keys(issuer)
                _fetched_at = now
                _failed_at = 0.0
            except Exception:
                _failed_at = now
        if kid is None:
            if len(_keys) != 1:
                raise Unauthorized()
            return next(iter(_keys.values()))
        if kid not in _keys:
            raise Unauthorized()
        return _keys[kid]


def verify(headers: Headers) -> tuple[str, str]:
    """Verify the RS256 identity issued by the hosting platform."""
    import jwt

    app_id = os.environ.get("CURSOR_APP_ID", "").strip()
    if not app_id:
        raise Unauthorized()
    token = headers.get("x-cursor-identity-v2")
    legacy = not token
    if legacy:
        token = headers.get("x-cursor-identity")
    if not token or len(token) > 16384:
        raise Unauthorized()
    issuer = (os.environ.get("CURSOR_APP_IDENTITY_ISSUER", "").strip()
              or "https://api.cursor.com/apps/identity").rstrip("/")
    try:
        header = jwt.get_unverified_header(token)
        if header.get("alg") != "RS256":
            raise Unauthorized()
        kid = header.get("kid")
        if kid is not None and not isinstance(kid, str):
            raise Unauthorized()
        key = jwt.PyJWK.from_dict(_key(issuer, kid), algorithm="RS256").key
        claims = jwt.decode(
            token, key, algorithms=["RS256"], audience=app_id, issuer=issuer,
            leeway=60, options={"require": ["exp", "iss", "aud", "sub"]},
        )
        sub = claims.get("sub")
        if not isinstance(sub, str) or not sub:
            raise Unauthorized()
        if legacy:
            if claims.get("kind", "person") != "person":
                raise Unauthorized()
        elif claims.get("ver") != 2 or claims.get("kind") not in ("person", "key"):
            raise Unauthorized()
        visibility = claims.get("app_visibility")
        if visibility not in ("private", "team"):
            raise Unauthorized()
        stage = "preview" if claims.get("stage") == "preview" else "production"
        return stage, sub
    except Unauthorized:
        raise
    except Exception:
        raise Unauthorized() from None


def same_origin_write(headers: Headers) -> bool:
    # The hosting proxy changes Host, so use browser fetch metadata instead.
    site = headers.get("sec-fetch-site")
    if site is not None:
        return site in ("same-origin", "none")
    origin = headers.get("origin")
    return bool(origin and origin != "null")


class HostedMiddleware:
    def __init__(self, app):
        self.app = app
        self.requests: OrderedDict[tuple[str, str], deque] = OrderedDict()
        self.sockets: dict[tuple[str, str], int] = {}

    def _limited(self, owner: tuple[str, str]) -> bool:
        now = time.monotonic()
        history = self.requests.pop(owner, deque())
        while history and now - history[0] > 60:
            history.popleft()
        self.requests[owner] = history
        while len(self.requests) > 1000:
            self.requests.popitem(last=False)
        if len(history) >= 120:
            return True
        history.append(now)
        return False

    async def __call__(self, scope, receive, send):
        if scope["type"] not in ("http", "websocket") or not storage.published():
            await self.app(scope, receive, send)
            return

        websocket = scope["type"] == "websocket"
        path = scope.get("path", "")
        method = scope.get("method", "GET")
        headers = Headers(scope=scope)

        async def reject(status: int, detail: str):
            if websocket:
                await send({"type": "websocket.close", "code": 1008})
            else:
                await JSONResponse(
                    {"detail": detail}, status_code=status,
                    headers={"Cache-Control": "private, no-store"},
                )(scope, receive, send)

        if not websocket and path == "/api/health" and method in ("GET", "HEAD"):
            await self.app(scope, receive, send)
            return

        try:
            owner = await asyncio.to_thread(verify, headers)
        except Unauthorized:
            await reject(401, "로그인이 필요합니다. 비공개 또는 팀 앱으로 게시한 뒤 로그인하세요.")
            return

        if websocket or method not in ("GET", "HEAD", "OPTIONS"):
            if not same_origin_write(headers):
                await reject(403, "허용되지 않은 출처의 요청입니다.")
                return

        if path.startswith("/api/") and self._limited(owner):
            await reject(429, "요청이 너무 많습니다. 잠시 후 다시 시도하세요.")
            return

        if websocket:
            if self.sockets.get(owner, 0) >= 8:
                await reject(429, "연결이 너무 많습니다.")
                return
            self.sockets[owner] = self.sockets.get(owner, 0) + 1
            token = storage.viewer.set(owner)
            try:
                async def limited_ws_receive():
                    message = await receive()
                    if message["type"] == "websocket.receive":
                        data = message.get("text") or message.get("bytes") or ""
                        if len(data) > 4096:
                            return {"type": "websocket.disconnect", "code": 1009}
                    return message
                await self.app(scope, limited_ws_receive, send)
            finally:
                storage.viewer.reset(token)
                remaining = self.sockets.get(owner, 1) - 1
                if remaining:
                    self.sockets[owner] = remaining
                else:
                    self.sockets.pop(owner, None)
            return

        try:
            length = int(headers.get("content-length", "0"))
        except ValueError:
            await reject(400, "잘못된 요청 크기입니다.")
            return
        if length < 0 or length > MAX_BODY:
            await reject(413, "요청 데이터가 너무 큽니다.")
            return

        body = bytearray()
        if method not in ("GET", "HEAD", "OPTIONS"):
            while True:
                message = await receive()
                if message["type"] == "http.disconnect":
                    return
                body.extend(message.get("body", b""))
                if len(body) > MAX_BODY:
                    await reject(413, "요청 데이터가 너무 큽니다.")
                    return
                if not message.get("more_body", False):
                    break
            delivered = False

            async def downstream_receive():
                nonlocal delivered
                if not delivered:
                    delivered = True
                    return {"type": "http.request", "body": bytes(body), "more_body": False}
                return await receive()
        else:
            downstream_receive = receive

        async def private_send(message):
            if message["type"] == "http.response.start":
                response_headers = [
                    (k, v) for k, v in message.get("headers", [])
                    if k.lower() != b"cache-control"
                ]
                response_headers.append((b"cache-control", b"private, no-store"))
                message = {**message, "headers": response_headers}
            await send(message)

        token = storage.viewer.set(owner)
        try:
            await self.app(scope, downstream_receive, private_send)
        finally:
            storage.viewer.reset(token)
