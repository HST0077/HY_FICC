"""이미지에서 벤치마크 수익률을 LLM Vision으로 추출 (OpenAI 호환 API)."""

from __future__ import annotations

import json
import os
import re
from typing import Any, Dict

_JSON_FENCE = re.compile(r"```(?:json)?\s*([\s\S]*?)```", re.IGNORECASE)

_EXPECTED_TENORS = (1, 2, 3, 5, 10, 20, 30, 50)


def _parse_json_loose(text: str) -> Dict[str, Any]:
    t = text.strip()
    m = _JSON_FENCE.search(t)
    if m:
        t = m.group(1).strip()
    try:
        return json.loads(t)
    except json.JSONDecodeError:
        a, b = t.find("{"), t.rfind("}")
        if a >= 0 and b > a:
            return json.loads(t[a : b + 1])
        raise


def _normalize_iso_date(s: str) -> str:
    s = re.sub(r"\s+", " ", str(s).strip())
    m = re.match(r"(20\d{2})[.\-/년]\s*(\d{1,2})[.\-/월]\s*(\d{1,2})", s)
    if m:
        y, mo, d = int(m.group(1)), int(m.group(2)), int(m.group(3))
        return f"{y:04d}-{mo:02d}-{d:02d}"
    m2 = re.match(r"(20\d{2})\s*년\s*(\d{1,2})\s*월\s*(\d{1,2})\s*일?", s)
    if m2:
        y, mo, d = int(m2.group(1)), int(m2.group(2)), int(m2.group(3))
        return f"{y:04d}-{mo:02d}-{d:02d}"
    return s


def _normalize_rate(v: Any) -> float:
    if v is None:
        raise ValueError("금리 값이 비어 있습니다.")
    x = float(v)
    if x > 1.25:
        x = x / 100.0
    return x


def normalize_vision_result(data: Dict[str, Any]) -> Dict[str, Any]:
    """모델이 camelCase·별칭·퍼센트(2.93)·날짜 형식을 섞어 쓸 때 표준 스키마로 맞춤."""
    ref = (
        data.get("reference_date")
        or data.get("referenceDate")
        or data.get("inquiry_date")
        or data.get("조회일")
    )
    if ref is not None:
        ref = _normalize_iso_date(str(ref))
    else:
        ref = ""

    cd_raw = data.get("cd_91d_yield")
    if cd_raw is None:
        cd_raw = data.get("cd91d_yield")
    if cd_raw is None:
        cd_raw = data.get("cd_91d")
    if cd_raw is None:
        cd_raw = data.get("cd_yield")

    rows_in = (
        data.get("treasury_yields")
        or data.get("treasuryYields")
        or data.get("government_bonds")
        or data.get("국고채권")
        or []
    )
    if not isinstance(rows_in, list):
        rows_in = []

    fixed_rows: list[Dict[str, Any]] = []
    for i, r in enumerate(rows_in):
        if not isinstance(r, dict):
            continue
        y = r.get("years")
        if y is None:
            y = r.get("year")
        if y is None and i < len(_EXPECTED_TENORS):
            y = _EXPECTED_TENORS[i]
        if y is None:
            continue
        mo = r.get("months", 0) or 0
        ay = r.get("annual_yield")
        if ay is None:
            ay = r.get("yield")
        if ay is None:
            ay = r.get("rate")
        if ay is None:
            ay = r.get("percent")
        if ay is None:
            continue
        try:
            fixed_rows.append(
                {
                    "years": int(y),
                    "months": int(mo),
                    "annual_yield": _normalize_rate(ay),
                }
            )
        except (ValueError, TypeError):
            continue

    out: Dict[str, Any] = {
        "reference_date": ref,
        "cd_91d_yield": _normalize_rate(cd_raw) if cd_raw is not None else None,
        "treasury_yields": fixed_rows,
    }
    return out


def extract_yields_from_image_base64(
    image_base64: str,
    mime_type: str = "image/png",
    *,
    api_key: str | None = None,
    base_url: str | None = None,
    model: str | None = None,
) -> Dict[str, Any]:
    """
    API 키: 인자 `api_key` 우선, 없으면 환경변수 OPENAI_API_KEY.

    base_url / model 도 인자 우선, 없으면 OPENAI_BASE_URL, OPENAI_VISION_MODEL.

    반환: reference_date, cd_91d_yield, treasury_yields (annual_yield는 소수)
    """
    try:
        from openai import OpenAI
    except ImportError as e:
        raise RuntimeError("openai 패키지가 설치되어 있지 않습니다. pip install openai") from e

    key = (api_key or "").strip() or os.environ.get("OPENAI_API_KEY", "").strip()
    if not key:
        raise RuntimeError(
            "OpenAI API 키가 없습니다. 웹 페이지에 입력하거나 서버 환경변수 OPENAI_API_KEY를 설정하세요."
        )

    bu = (base_url or "").strip() or os.environ.get("OPENAI_BASE_URL", "").strip() or None
    mdl = (model or "").strip() or os.environ.get("OPENAI_VISION_MODEL", "gpt-4o-mini").strip()

    client = OpenAI(api_key=key, base_url=bu)

    system = (
        "You extract structured numbers from Korean fixed-income benchmark tables. "
        "Respond with JSON only, no markdown, no commentary."
    )
    user_text = """이 이미지는 한국 시장 금리표(예: KOFIA 유사)입니다.

다음을 추출하세요.
1) 조회일(reference date): 표 상단의 조회일 → ISO 형식 YYYY-MM-DD
2) CD수익율(91일): 가능하면 '오후' 열의 당일 최종호가 수익률. 오전/오후만 있으면 보이는 호가.
3) 국고채권 벤치마크: 만기 1년, 2년, 3년, 5년, 10년, 20년, 30년, 50년 각각의 동일 열 수익률.

표에 퍼센트로만 적혀 있으면(예: 2.932) 이는 2.932%이다.
출력의 모든 수익률은 **연율 소수**로: 2.932% → 0.02932.

반드시 이 JSON 스키마 하나만 출력:
{
  "reference_date": "YYYY-MM-DD",
  "cd_91d_yield": 0.0282,
  "treasury_yields": [
    {"years":1,"months":0,"annual_yield":0.02932},
    {"years":2,"months":0,"annual_yield":0.03228},
    {"years":3,"months":0,"annual_yield":0.0336},
    {"years":5,"months":0,"annual_yield":0.03511},
    {"years":10,"months":0,"annual_yield":0.03686},
    {"years":20,"months":0,"annual_yield":0.03648},
    {"years":30,"months":0,"annual_yield":0.03576},
    {"years":50,"months":0,"annual_yield":0.03442}
  ]
}
treasury_yields는 위 만기 순서를 지키고 8개여야 한다."""

    url = f"data:{mime_type};base64,{image_base64}"

    resp = client.chat.completions.create(
        model=mdl,
        messages=[
            {"role": "system", "content": system},
            {
                "role": "user",
                "content": [
                    {"type": "text", "text": user_text},
                    {"type": "image_url", "image_url": {"url": url}},
                ],
            },
        ],
        max_tokens=1200,
        temperature=0.1,
    )

    raw = (resp.choices[0].message.content or "").strip()
    try:
        parsed = _parse_json_loose(raw)
    except json.JSONDecodeError as e:
        raise ValueError(f"모델 응답 JSON 파싱 실패: {e}\n---\n{raw[:800]}") from e

    if not isinstance(parsed, dict):
        raise ValueError(f"모델 응답이 객체가 아닙니다: {raw[:500]}")

    data = normalize_vision_result(parsed)

    if not data.get("reference_date"):
        raise ValueError(f"조회일을 찾을 수 없습니다. 원문 일부:\n{raw[:600]}")
    if data.get("cd_91d_yield") is None:
        raise ValueError(f"CD 91일 수익률을 찾을 수 없습니다. 원문 일부:\n{raw[:600]}")

    rows = data["treasury_yields"]
    if len(rows) != 8:
        raise ValueError(
            f"국고 벤치마크는 8개여야 합니다. 현재 {len(rows)}개. 원문 일부:\n{raw[:600]}"
        )

    by_y = {int(r["years"]): r for r in rows}
    if set(by_y.keys()) != set(_EXPECTED_TENORS):
        raise ValueError(
            f"국고 만기 집합이 맞지 않습니다. 기대 {sorted(_EXPECTED_TENORS)}, "
            f"실제 {sorted(by_y.keys())}. 원문 일부:\n{raw[:600]}"
        )
    data["treasury_yields"] = [
        {"years": y, "months": 0, "annual_yield": float(by_y[y]["annual_yield"])}
        for y in _EXPECTED_TENORS
    ]

    return data
