# HY_FICC

## 이자율 파생상품 헤징 대시보드

C++ 가격평가 엔진과 React 화면으로 IRS, CRS, 구조화채권, 스왑션 등의 평가액과 위험을 확인하고 헤지를 검토하는 로컬 시스템입니다. 초기 화면은 **실제 시장 호가가 아닌 합성 샘플 데이터**를 사용합니다.

Linux/macOS에서 저장소 루트 기준으로 실행합니다.

```bash
python3 -m pip install -r requirements.txt
python3 -m uvicorn ficc.web.server:app --host 127.0.0.1 --port 8765
```

브라우저에서 <http://127.0.0.1:8765/hedging>을 엽니다. 첫 실행 시 C++17 컴파일러로 pybind11 모듈을 자동 빌드합니다. Python 개발 헤더가 필요합니다(Ubuntu: `python3-dev`). 기본 컴파일러에 문제가 있으면 `CXX=g++`처럼 지정할 수 있습니다. 빌드된 프론트엔드가 포함되어 있으므로 실행만 할 때는 Node.js가 필요하지 않습니다.

CMake로 직접 빌드하려면:

```bash
cmake -S ir_pricing_engine -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake -j
ctest --test-dir build/cmake --output-on-failure
```

프론트엔드를 수정한 경우:

```bash
cd frontend
npm ci
npm run build
```

테스트:

```bash
python3 -m pip install -r requirements-dev.txt
python3 -m pytest -q tests
```

서버를 실행한 상태에서 브라우저 테스트를 실행할 수 있습니다. 이 테스트는 현재 포트폴리오를 샘플 데이터로 초기화합니다. Playwright 브라우저가 필요하며, 설치된 Chrome을 쓰려면 `CHROME_PATH=/usr/bin/google-chrome`을 지정합니다.

```bash
python3 -m playwright install chromium
python3 tests/browser_hedging.py
```

모델, 입력 규칙, 한계와 향후 확장 계획은 [상세 문서](docs/ir-hedging.md)를 참고하세요. 기존 국고·CD Zero Curve 도구는 <http://127.0.0.1:8765/>에서 계속 사용할 수 있습니다.

웹 게시와 게시된 앱의 PostgreSQL 저장 방식은 [상세 문서](docs/ir-hedging.md#웹-게시)를 참고하세요.

## 기존 Zero Curve 도구

국고·CD 벤치마크 호가로 **zero curve**(QuantLib 부트스트랩)를 그리는 로컬 웹 도구입니다. 이미지 붙여넣기, 브라우저 OCR, OpenAI Vision 추출을 지원합니다.

## GitHub에 올리기 (처음 한 번)

저장소 루트에서:

```bash
git init
git add .
git commit -m "Initial commit: HY_FICC zero curve web"
git branch -M main
git remote add origin https://github.com/<본인계정>/<저장소이름>.git
git push -u origin main
```

GitHub 웹에서 빈 저장소를 만든 뒤 위 `<본인계정>/<저장소이름>`에 맞게 바꿉니다.

## 다른 사람이 로컬에서 돌리는 방법

### 1. 저장소 받기

```bash
git clone https://github.com/<본인계정>/HY_FICC.git
cd HY_FICC
```

### 2. Python 환경

Python **3.10 이상**을 권장합니다.

```bash
python -m venv .venv
```

- **Windows (PowerShell):** `.venv\Scripts\Activate.ps1`
- **Linux / macOS:** `source .venv/bin/activate`

### 3. 의존성 설치

```bash
pip install -r requirements.txt
```

**QuantLib-Python**은 OS별로 미리 빌드된 휠이 없을 수 있습니다. 설치가 실패하면 [QuantLib-Python 문서](https://www.quantlib.org/quantlibpython/)와 해당 OS 패키지(예: Ubuntu `libquantlib0-dev` 등)를 참고하세요.

### 4. 웹 서버 실행

```bash
python -m uvicorn ficc.web.server:app --host 127.0.0.1 --port 8765
```

브라우저에서 **http://127.0.0.1:8765** 를 엽니다.

`index.html`을 `file://` 로 직접 열면 API 호출이 되지 않으므로, **반드시 위처럼 uvicorn으로 접속**해야 합니다.

### 5. OpenAI Vision (선택)

- 웹 페이지의 **API 키 입력란**에 키를 넣거나,
- 서버 실행 전 환경 변수로 설정:

```bash
# PowerShell
$env:OPENAI_API_KEY = "sk-..."

# bash
export OPENAI_API_KEY=sk-...
```

선택: `OPENAI_BASE_URL`, `OPENAI_VISION_MODEL` (Azure 등 호환 API용).

**주의:** API 키를 GitHub에 커밋하지 마세요. `.env`는 `.gitignore`에 포함되어 있습니다. 예시만 `.env.example`을 참고하세요.

## 보안

이 앱은 **로컬(127.0.0.1) 전용**으로 설계되었습니다. 인터넷에 공개 배포(`--host 0.0.0.0`)할 경우, API 키·이미지가 네트워크로 노출될 수 있으므로 별도 인증·HTTPS·역프록시 구성이 필요합니다.

## 구성

| 경로 | 설명 |
|------|------|
| `ficc/curves/korea_government_zero_curve.py` | CD·국고 부트스트랩 커브 |
| `ficc/web/server.py` | FastAPI 서버 |
| `ficc/web/static/index.html` | UI (붙여넣기, OCR, 차트) |

## 라이선스

저장소 소유자가 정한 라이선스를 따릅니다. (미설정 시 별도 명시 권장.)
