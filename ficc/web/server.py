"""이미지에서 추출한 호가로 zero curve를 반환하는 로컬 서버."""

from __future__ import annotations

import json
import os
import re
from pathlib import Path

from fastapi import FastAPI, HTTPException
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field

from ficc.hedging import storage
from ficc.web.hedging_api import hedging_page, router as hedging_router
from ficc.web.hosted import HostedMiddleware

_DATA_URL = re.compile(r"^data:(image/[\w.+-]+);base64,(.+)$", re.IGNORECASE | re.DOTALL)

STATIC_DIR = Path(__file__).resolve().parent / "static"

app = FastAPI(title="HY_FICC", version="0.2.0")
app.include_router(hedging_router)

# The UI and API are served from the same origin; cross-origin access is disabled.
app.add_middleware(HostedMiddleware)


class TreasuryRow(BaseModel):
    years: int = Field(..., ge=0, le=100)
    months: int = Field(0, ge=0, le=1200)
    annual_yield: float = Field(..., description="연율 소수(0.029 = 2.9%)")


class ZeroCurveRequest(BaseModel):
    reference_date: str = Field(..., description="YYYY-MM-DD")
    cd_91d_yield: float
    treasury_yields: list[TreasuryRow] = Field(..., max_length=100)


class AIExtractRequest(BaseModel):
    """순수 base64 또는 data URL(data:image/png;base64,...)."""

    image_base64: str
    mime_type: str = "image/png"
    openai_api_key: str | None = Field(None, description="웹에서 입력한 키(우선). 없으면 서버 OPENAI_API_KEY")
    openai_base_url: str | None = Field(None, description="Azure 등 호환 엔드포인트")
    openai_vision_model: str | None = Field(None, description="비전 모델명, 기본 gpt-4o-mini")


def _split_data_url(s: str) -> tuple[str, str]:
    m = _DATA_URL.match(s.strip())
    if m:
        return m.group(2).strip(), m.group(1)
    return s.strip(), "image/png"


def _openai_error_detail(exc: BaseException) -> tuple[int, str]:
    """
    OpenAI SDK 예외 → HTTP 코드와 사용자용 한국어 메시지.
    insufficient_quota / 429 는 결제·크레딧 문제가 대부분입니다.
    """
    text = str(exc)
    combined = text.lower()
    resp = getattr(exc, "response", None)
    if resp is not None:
        try:
            j = resp.json()
            combined += " " + json.dumps(j, ensure_ascii=False).lower()
            err = j.get("error") or {}
            if isinstance(err, dict) and err.get("code"):
                combined += " " + str(err.get("code"))
        except Exception:
            pass

    if "insufficient_quota" in combined or "exceeded your current quota" in combined:
        return (
            429,
            "OpenAI 계정의 사용 가능 크레딧이 없거나 월 한도를 초과했습니다(insufficient_quota). "
            "https://platform.openai.com 에서 Billing(결제 수단)·Usage·Limits를 확인하고 크레딧을 충전하세요. "
            "무료 체험 한도가 끝났을 수도 있습니다. 그 전까지는 «OCR» 추출 또는 표를 수동 입력하면 됩니다.",
        )
    if "invalid_api_key" in combined or "incorrect api key" in combined:
        return (
            401,
            "API 키가 유효하지 않습니다. 웹 페이지에 입력한 키 또는 서버 OPENAI_API_KEY를 확인하세요.",
        )
    if "rate_limit" in combined and "insufficient_quota" not in combined:
        return (
            429,
            "요청 빈도 제한에 걸렸습니다. 잠시 후 다시 시도하거나, OpenAI 대시보드에서 한도를 확인하세요.",
        )
    sc = getattr(exc, "status_code", None)
    if sc == 401:
        return (401, "OpenAI 인증 실패: " + text[:400])
    if sc == 429:
        return (
            429,
            "OpenAI API 429: " + text[:500] + " — 할당량/결제(위 insufficient_quota 안내) 또는 호출 제한일 수 있습니다.",
        )
    return (502, "Vision API 오류: " + text[:800])


@app.get("/api/ai-config")
def ai_config() -> dict:
    has_env_key = not storage.published() and bool(os.environ.get("OPENAI_API_KEY", "").strip())
    try:
        import openai  # noqa: F401

        installed = True
    except ImportError:
        installed = False
    model = os.environ.get("OPENAI_VISION_MODEL", "gpt-4o-mini")
    msg = (
        "페이지에 OpenAI API 키를 입력해 AI 추출 가능"
        if installed
        else "pip install openai 필요"
    )
    if installed and has_env_key:
        msg += " (또는 서버에 OPENAI_API_KEY가 이미 설정됨)"
    return {
        "openai_installed": installed,
        "server_has_env_key": has_env_key,
        "vision_model_default": model,
        "message": msg,
    }


@app.post("/api/ai-extract")
def post_ai_extract(body: AIExtractRequest) -> dict:
    from ficc.web.vision_extract import extract_yields_from_image_base64

    if storage.published():
        if (body.openai_base_url or "").strip().rstrip("/") not in ("", "https://api.openai.com/v1"):
            raise HTTPException(status_code=422, detail="게시된 앱에서는 기본 OpenAI 주소만 사용할 수 있습니다.")
        if not (body.openai_api_key or "").strip():
            raise HTTPException(status_code=422, detail="게시된 앱에서 AI 추출을 사용하려면 본인의 API 키를 입력하세요.")
    raw = body.image_base64.strip()
    if raw.startswith("data:"):
        b64, mime = _split_data_url(raw)
    else:
        b64, mime = raw, (body.mime_type or "image/png")
    if not b64:
        raise HTTPException(status_code=400, detail="image_base64가 비어 있습니다.")
    try:
        return extract_yields_from_image_base64(
            b64,
            mime_type=mime,
            api_key=body.openai_api_key,
            base_url="https://api.openai.com/v1" if storage.published() else body.openai_base_url,
            model=(body.openai_vision_model or "gpt-4o-mini") if storage.published() else body.openai_vision_model,
        )
    except ValueError as e:
        raise HTTPException(status_code=422, detail=str(e)) from e
    except RuntimeError as e:
        raise HTTPException(status_code=503, detail=str(e)) from e
    except Exception as e:
        code, detail = _openai_error_detail(e)
        raise HTTPException(status_code=code, detail=detail) from e


@app.post("/api/zero-curve")
def post_zero_curve(body: ZeroCurveRequest) -> dict:
    try:
        from ficc.web.curve_api import build_quotes_from_payload, zero_curve_payload
    except ImportError as exc:
        raise HTTPException(
            status_code=503,
            detail="기존 Zero Curve 기능을 사용하려면 QuantLib을 설치하세요.",
        ) from exc
    rows = [(r.years, r.months, r.annual_yield) for r in body.treasury_yields]
    q = build_quotes_from_payload(body.reference_date, body.cd_91d_yield, rows)
    return zero_curve_payload(q)


@app.get("/api/health")
def health() -> dict:
    return {"ok": True}


@app.get("/")
def index() -> FileResponse:
    if storage.published():
        return hedging_page()
    return FileResponse(STATIC_DIR / "index.html")


@app.get("/zero-curve")
def zero_curve_page() -> FileResponse:
    return FileResponse(STATIC_DIR / "index.html")


app.mount("/static", StaticFiles(directory=str(STATIC_DIR)), name="static")


def main() -> None:
    import uvicorn

    uvicorn.run("ficc.web.server:app", host="127.0.0.1", port=8765, reload=False)


if __name__ == "__main__":
    main()
