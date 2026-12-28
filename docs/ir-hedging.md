# 이자율 파생상품 헤징 시스템

## 구성

```text
React + TypeScript (AG Grid, ECharts)
        │ REST: 가격평가·설정
        │ WebSocket: 그릭스·시장데이터 갱신
FastAPI
        │ pybind11
C++17 ir_pricing_engine
        │
SQLite: 마지막으로 적용한 포트폴리오와 시장데이터
```

C++ 엔진은 상품(Product), 모델(Model), 평가 엔진(Engine)을 분리합니다. 새 상품은 `instruments/instrument.hpp`의 `Instrument`를 상속하고 `instruments/registry.hpp`에 등록합니다. 새 상품이 기존 엔진으로 평가되지 않으면 해당 평가 엔진에도 처리를 추가해야 합니다.

| 경로 | 내용 |
|---|---|
| `ir_pricing_engine/core` | 날짜, 선형대수, 난수, JSON, 기본 수치 타입 |
| `ir_pricing_engine/market` | 수익률 곡선, SABR, 변동성 표면, 시장데이터 |
| `ir_pricing_engine/models` | LMM, Hull-White, 외환·금리 혼합 모델 |
| `ir_pricing_engine/instruments` | 선형 상품, 바닐라 옵션, 구조화·조기행사 상품 |
| `ir_pricing_engine/engines` | 해석적 평가, Hull-White 삼항트리, 몬테카를로 |
| `ir_pricing_engine/risk` | 그릭스, 시나리오, 현금흐름 매핑, 헤지 최적화 |
| `ir_pricing_engine/bindings` | pybind11 연결 |
| `ficc/hedging`, `ficc/web/hedging_api.py` | Python 서비스, 저장, REST, WebSocket |
| `frontend` | React/TypeScript 화면 |

## 시장데이터와 모델

- 기본 데이터는 모두 **합성 샘플 데이터**입니다. 실제 시장 호가가 아닙니다.
- 13개 신용 커브는 KTB, AAA, AA+, AA, AA-, A+, A, A-, BBB+, BBB, BBB-, BB+, BB입니다. KOFR와 CD는 보조 커브로 추가됩니다.
- 커브는 연속복리 제로금리이며 제로금리를 선형 보간합니다. 양 끝 밖에서는 가장 가까운 값을 사용합니다.
- 담보 파생상품은 KTB 또는 KOFR로 할인합니다. 채권과 구조화채권은 해당 신용등급 커브로 할인합니다.
- USD CRS는 SOFR로 외화를 할인합니다. EUR CRS는 EUR 할인 커브와 EURIBOR 예측 커브를 사용합니다. 통화별 CRS 베이시스는 외화 이자에 더합니다.
- 스왑션 변동성은 Black 또는 Normal 호가를 받습니다. Normal 호가는 같은 가격의 Black 변동성으로 변환한 뒤, beta를 고정한 Hagan SABR을 Levenberg-Marquardt 방법으로 캘리브레이션합니다.
- 캡·플로어 변동성 표면도 Black 또는 Normal 호가를 받습니다. 이 표면은 해석적 캡·플로어 평가에 사용됩니다.
- 각 국내 커브는 3개 요인 LMM으로 시뮬레이션합니다. 커브 간 상관은 입력된 13×13 행렬을 사용합니다. KOFR와 CD의 KTB 대비 상관은 각각 0.98, 0.95로 설정했습니다.
- LMM 선도금리 변동성은 Rebonato 근사로 SABR ATM 변동성에 맞춥니다. Spot measure와 Terminal measure를 선택할 수 있습니다.
- 외화 금리는 확정적이며, 환율은 원화 할인 가치와 일관되도록 시뮬레이션합니다. 환율 충격은 금리 충격과 독립입니다.
- 기본 모드는 LMM 몬테카를로이며 조기행사 상품에는 Longstaff-Schwartz를 사용합니다. 혼합 모드는 선형 상품과 바닐라 옵션을 해석적으로 평가하고 조기행사 상품을 Hull-White 트리로 평가합니다. 거래별로 엔진을 지정할 수도 있습니다.
- 몬테카를로는 대칭 난수와 통제변수를 사용하며 OpenMP로 병렬 계산합니다. OpenMP가 없으면 `std::thread`를 사용합니다. 의사난수와 무작위 이동 Sobol 수열을 지원합니다.

## 상품

| 상품 | 구현 내용 |
|---|---|
| IRS | 분기별 고정금리와 변동금리 교환. 양수 방향은 고정금리 수취 |
| CRS | 분기별 변동금리 교환 및 만기 원금 교환. 평가 시점의 초기 원금 교환은 제외 |
| FRA | 시작 시점에 할인하여 정산 |
| BOND | 분기 쿠폰 고정금리 채권 |
| OIS | KOFR를 분기 단위로 복리 계산하고 연 1회 교환 |
| SWAPTION | 유럽형 Payer/Receiver, 현금결제 |
| CAP, FLOOR | 분기별 캡·플로어 |
| BERMUDAN | 최초 행사일부터 매년 행사 가능한 스왑션 |
| CMS | 분기 시작 시점의 CMS 금리와 고정금리 교환 |
| RANGE_ACCRUAL | 분기 시작 금리가 범위 안이면 해당 분기 쿠폰 지급 |
| CAPPED_FLOATER | 상한과 하한이 있는 변동금리 채권 |
| AUTOCALL | 연간 관찰 금리가 기준 이하이면 원금 상환 |
| CALLABLE_NOTE | 발행자가 매년 액면가로 상환할 수 있는 채권 |
| FX_FORWARD | 외환 헤지용 선도 |

## 위험지표와 헤지

- DV01: 모든 국내 커브를 1bp 올렸을 때의 가치 변화. ±10bp 중앙차분으로 계산합니다.
- Key Rate DV01: 각 테너의 제로금리를 개별적으로 움직인 민감도입니다.
- Gamma: 금리 1bp 변화에 대한 DV01 변화입니다.
- Vega: 변동성 1%p 상승에 따른 가치 변화입니다. 구간별 Vega는 스왑션 표면의 한 구간만 올리고 다시 캘리브레이션합니다.
- 신용 민감도: 신용 커브만 1bp 올린 가치 변화입니다.
- Carry, Roll-down, Theta: 예상 현금흐름을 기준으로 한 근사값입니다. Carry는 기존 할인율을 유지한 시간 경과, Roll-down은 현재 커브를 따라 잔존만기가 줄어드는 효과를 나타냅니다. Theta는 여기에 옵션의 시간가치 감소 근사를 더합니다.
- 시나리오: -200bp부터 +200bp까지 평행 이동, 스티프닝, 플래트닝을 전체 재평가합니다. 컨벡서티 효과는 전체 손익에서 선형 DV01 효과를 뺀 값입니다.
- 현금흐름 매핑: 각 현금흐름을 해당 커브의 인접 테너에 시간 비율로 나눕니다.
- 추천 헤지: 구간별 DV01, Vega, 환율 민감도, 스트레스 손익을 줄이는 정규화 최소제곱 계산입니다. IRS, 스왑션 스트래들, 외환선도를 사용합니다. 화면에서 입력한 가상 헤지는 저장된 거래에 반영되지 않습니다.

## API

| 메서드 | 경로 | 설명 |
|---|---|---|
| GET | `/api/hedging/sample` | 샘플 입력과 상품 목록 |
| POST | `/api/hedging/analyze` | 저장하지 않고 포트폴리오 평가 |
| POST | `/api/hedging/price` | 단일 거래 평가 |
| GET | `/api/hedging/configuration` | 현재 모니터링 중인 입력과 결과 |
| PUT | `/api/hedging/configuration` | 입력 검증, 평가, 저장 및 WebSocket 전송 |
| WS | `/api/hedging/stream` | 초기 상태와 갱신 전송. `{"action":"start","interval":5}`로 샘플 스트리밍 시작, `{"action":"stop"}`으로 중지 |

## 한계

- 모든 지급과 관찰은 0.25년 단위이며 최대 만기는 20년입니다. 영업일, 휴일, 실제 일수계산 규약은 반영하지 않았습니다. 표시되는 지급일은 기준일에 개월 수를 더한 날짜입니다.
- 로그정규 LMM이므로 선도금리가 0 이하가 되면 계산할 수 없습니다. 이 경우 해당 스트레스 시나리오는 계산 불가로 표시됩니다.
- LMM은 SABR의 ATM 변동성에 맞춘 근사 모델이므로 스마일을 완전히 재현하지 않습니다. 해석적 SABR 가격과 몬테카를로 가격 사이에 차이가 날 수 있습니다.
- 여러 커브를 사용하는 상품의 해석적 평가는 초기 선도금리를 사용하며 커브 간 컨벡서티 조정을 생략합니다. Terminal measure에서도 각 커브가 자신의 만기 채권을 기준으로 할인되므로 다중 커브 상품은 근사입니다.
- 금리 민감도를 계산할 때 캘리브레이션된 LMM 선도 변동성은 고정합니다.
- 신용 커브는 할인율로만 사용하며 부도 시점이나 회수율을 별도로 모델링하지 않습니다.
- Longstaff-Schwartz는 같은 경로에서 행사 정책을 학습하고 평가합니다. Hull-White 트리는 분기 간격의 단순한 삼항트리입니다.
- Hull-White 트리로 평가한 콜러블 채권의 현금흐름은 조기상환이 없는 계약상 흐름이므로 합계가 평가액과 다를 수 있습니다.
- Carry와 Theta는 근사값이며 전체 재평가로 계산한 시간 경과 손익이 아닙니다.
- 스트리밍은 합성 시장 변동을 생성합니다. 로컬 서버는 인증 없이 단일 공유 포트폴리오를 사용합니다.
- 로컬 저장소는 SQLite이고 게시된 앱은 PostgreSQL을 사용합니다. Redis와 TimescaleDB는 아직 연결하지 않았습니다.

## 향후 확장

1. **데이터 계층**: Redis로 실시간 시장데이터와 계산 결과를 캐시하고, PostgreSQL/TimescaleDB에 거래 이력과 시장데이터 시계열을 저장합니다.
2. **실시간 시장 연결**: 실제 시장데이터 피드, 호가 검증, 커브 부트스트래핑을 연결합니다.
3. **AAD**: 현재 할인계수 등 일부 계산만 템플릿으로 작성되어 있습니다. 전체 가격평가 경로를 템플릿화하고 역방향 자동미분을 도입합니다.
4. **CUDA**: 몬테카를로 경로 생성과 시나리오 계산을 GPU로 확장합니다.
5. **모델 고도화**: 음수 금리를 지원하는 shifted LMM, 확률적 외화 금리, 신용부도 모델, 일별 레인지 관찰을 추가합니다.
6. **운영 기능**: 사용자 인증, 권한 관리, 감사 로그, 헤지 주문 승인 절차를 추가합니다.

## 웹 게시

Grok Build의 앱 게시 기능으로 저장소 루트를 게시합니다. 금융 거래와 시장데이터를 저장하므로 **비공개(private)** 접근을 권장합니다. 게시된 주소의 첫 화면은 헤징 대시보드이며, 기존 국고·CD Zero Curve 도구는 `/zero-curve`에서 열 수 있습니다.

- `app.py`가 FastAPI 진입점입니다. 배포 빌드는 `python scripts/build_hosted.py`를 실행하여 C++ pybind11 모듈을 컴파일하고 계산을 확인합니다. 시스템 컴파일러가 없으면 빌드 중에만 Zig 컴파일러를 설치합니다.
- `cursor-app.json`이 Postgres를 요청합니다. 게시된 서버는 로그인한 사용자별로 거래와 시장데이터를 Postgres에 저장하며, 미리보기 데이터는 별도로 저장합니다. 데이터베이스가 없으면 오류를 반환합니다.
- 로컬 실행은 기존 SQLite를 사용합니다. 로컬 데이터를 게시된 앱으로 옮기려면 로컬 화면에서 **JSON 저장**을 누르고 게시된 화면에서 **JSON 불러오기**를 사용합니다.
- 게시된 서버는 호스팅 플랫폼이 서명한 사용자 토큰을 검증합니다. 다른 사이트의 변경 요청을 차단하고 요청 크기와 빈도를 제한합니다.
- 게시된 WebSocket은 데이터베이스를 확인하여 다른 서버 인스턴스에서 저장한 변경을 전달합니다. 연결은 4분 후 자동으로 다시 연결됩니다. WebSocket을 사용할 수 없으면 HTTP로 갱신합니다.
- 게시된 Zero Curve 도구의 AI 이미지 추출은 사용자가 직접 입력한 OpenAI API 키와 기본 OpenAI 주소를 사용합니다.

PostgreSQL 통합 테스트는 테스트 전용 데이터베이스에서 실행합니다. 테스트가 `hedging_configurations` 테이블의 데이터를 삭제하므로 운영 데이터베이스를 사용하지 마세요.

```bash
FICC_TEST_DATABASE_URL=postgresql://... python3 -m pytest -q tests
```
