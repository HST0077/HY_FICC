import { useMemo, useState } from 'react';
import { ColDef } from 'ag-grid-community';
import { Chart, Grid, Metric, Panel, lineOption, moneyCol } from './common';
import {
  Data, HedgeMap, Input, Product, hedgeContribution, hedgeUnits,
  mil, num, pct, recommended, scenarioValues, sum, tenor,
} from './types';

export interface ViewProps {
  input: Input;
  result: Data;
  products: Product[];
  selected: string;
  select: (id: string) => void;
  hedges: HedgeMap;
  setHedges: (h: HedgeMap) => void;
  editTrade: (id?: string) => void;
  deleteTrade: (id: string) => void;
  toggleTrade: (id: string) => void;
}

export function Summary({ result }: { result: Data }) {
  const s = result.summary;
  return (
    <div className="metrics">
      <Metric label="현재가치 (PV)" value={mil(s.pv)} unit="백만원" detail={`활성 거래 ${s.count}건`} />
      <Metric label="DV01" value={mil(s.delta)} unit="백만원" detail="금리 +1bp" />
      <Metric label="Gamma" value={num(s.gamma, 0)} unit="원" detail="금리 변화 bp²당" />
      <Metric label="Vega" value={mil(s.vega)} unit="백만원" detail="변동성 +1%p" />
      <Metric label="Theta" value={mil(s.theta, 3)} unit="백만원" detail="1일 경과 근사" />
      <Metric label="Carry / Roll-down" value={mil(s.carry + s.rolldown, 3)} unit="백만원"
        detail={`${mil(s.carry, 3)} / ${mil(s.rolldown, 3)} · 1일`} />
    </div>
  );
}

const riskFields = ['pv', 'delta', 'gamma', 'vega', 'theta', 'carry', 'rolldown', 'notional'];

export function Blotter(p: ViewProps) {
  const { input, result } = p;
  const [search, setSearch] = useState('');
  const [book, setBook] = useState('');
  const [type, setType] = useState('');
  const [group, setGroup] = useState('book');
  const [showDisabled, setShowDisabled] = useState(true);

  const books = [...new Set(input.trades.map(t => t.book || '기본'))];
  const types = [...new Set(input.trades.map(t => t.type))];

  const filtered = useMemo(() => {
    const calculated = new Map<string, Data>(result.trades.map((t: Data) => [t.id, t]));
    return input.trades.map(t => {
      const r = calculated.get(t.id);
      return {
        ...(r ?? {}),
        _key: 'trade:' + t.id,
        id: t.id,
        name: t.name,
        type: t.type,
        book: t.book || '기본',
        rating: t.rating,
        maturity: t.maturity,
        notional: t.notional,
        enabled: t.enabled,
        status: t.enabled ? '활성' : '제외',
      } as Data;
    }).filter(t =>
      (!book || t.book === book) &&
      (!type || t.type === type) &&
      (showDisabled || t.enabled) &&
      (!search || `${t.id} ${t.name} ${t.type} ${t.rating} ${t.book}`.toLowerCase().includes(search.toLowerCase()))
    );
  }, [input, result, book, type, search, showDisabled]);

  const rows = useMemo(() => {
    if (!group) return filtered;
    const groups = new Map<string, Data[]>();
    for (const t of filtered) {
      const key = String(t[group]);
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key)!.push(t);
    }
    const out: Data[] = [];
    for (const [key, items] of groups) {
      const g: Data = { _key: 'group:' + key, _group: true, id: `${key} (${items.length})`, name: '그룹 합계' };
      for (const f of riskFields) g[f] = sum(items.filter(t => t.enabled).map(t => t[f] ?? 0));
      out.push(g, ...items);
    }
    return out;
  }, [filtered, group]);

  const columns = useMemo<ColDef[]>(() => [
    { field: 'id', headerName: '거래 / 그룹', width: 155, pinned: 'left' },
    { field: 'name', headerName: '거래명', width: 205 },
    { field: 'book', headerName: '북', width: 120 },
    { field: 'type', headerName: '상품', width: 130 },
    { field: 'rating', headerName: '신용등급', width: 95 },
    { field: 'maturity', headerName: '만기', width: 80, valueFormatter: x => x.value == null ? '' : tenor(x.value) },
    moneyCol('notional', '명목금액 (억원)', 1e8, 130),
    moneyCol('pv', 'PV'),
    moneyCol('delta', 'DV01'),
    moneyCol('gamma', 'Gamma (원)', 1),
    moneyCol('vega', 'Vega'),
    moneyCol('theta', 'Theta'),
    moneyCol('carry', 'Carry'),
    moneyCol('rolldown', 'Roll-down'),
    { field: 'pricing_engine', headerName: '평가 엔진', width: 175 },
    { field: 'status', headerName: '상태', width: 80 },
  ], []);

  const active = filtered.filter(t => t.enabled);
  const selectedInput = input.trades.find(t => t.id === p.selected);
  const selectedResult = (result.trades as Data[]).find(t => t.id === p.selected);

  return <>
    <Summary result={result} />
    <Panel title="거래 내역 및 그릭스" note="평가액과 그릭스 단위는 백만원입니다. Gamma는 원/bp², Theta·Carry·Roll-down은 1일 기준입니다. 거래를 선택하면 상세 정보를 확인하고 수정할 수 있습니다."
      actions={<button onClick={() => p.editTrade()}>거래 추가</button>}>
      <div className="filters">
        <input aria-label="거래 검색" placeholder="거래 ID, 이름, 신용등급 검색" value={search} onChange={e => setSearch(e.target.value)} />
        <select aria-label="북 필터" value={book} onChange={e => setBook(e.target.value)}>
          <option value="">전체 북</option>
          {books.map(b => <option key={b}>{b}</option>)}
        </select>
        <select aria-label="상품 필터" value={type} onChange={e => setType(e.target.value)}>
          <option value="">전체 상품</option>
          {types.map(t => <option key={t}>{t}</option>)}
        </select>
        <label>그룹 <select aria-label="그룹 기준" value={group} onChange={e => setGroup(e.target.value)}>
          <option value="">그룹 없음</option>
          <option value="book">북</option>
          <option value="type">상품</option>
          <option value="rating">신용등급</option>
        </select></label>
        <label className="check"><input type="checkbox" checked={showDisabled} onChange={e => setShowDisabled(e.target.checked)} />제외 거래 표시</label>
      </div>
      <div className="filter-summary" data-testid="filtered-summary">
        조회 {filtered.length}건 · 활성 {active.length}건 · PV <b>{mil(sum(active.map(t => t.pv ?? 0)))}</b> 백만원 ·
        DV01 <b>{mil(sum(active.map(t => t.delta ?? 0)))}</b> 백만원
      </div>
      <Grid rows={rows} columns={columns} label="거래 내역" onRow={r => { if (!r._group) p.select(r.id); }} />
    </Panel>
    {selectedInput && <Panel title={`선택 거래 · ${selectedInput.id} ${selectedInput.name}`} actions={<>
      <button className="secondary" onClick={() => p.editTrade(selectedInput.id)}>수정</button>
      <button className="secondary" onClick={() => p.toggleTrade(selectedInput.id)}>{selectedInput.enabled ? '계산에서 제외' : '계산에 포함'}</button>
      <button className="secondary danger" onClick={() => p.deleteTrade(selectedInput.id)}>삭제</button>
    </>}>
      {selectedResult ? <div className="details">
        <Detail label="평가 엔진" value={selectedResult.pricing_engine} />
        <Detail label="할인 커브" value={selectedResult.discount_curve} />
        <Detail label="예측 커브" value={selectedResult.projection_curve} />
        <Detail label="현재가치" value={mil(selectedResult.pv) + ' 백만원'} />
        <Detail label="몬테카를로 표준오차" value={mil(selectedResult.standard_error, 3) + ' 백만원'} />
        <Detail label={selectedResult.benchmark_method || '해석적 비교값'}
          value={selectedResult.benchmark == null ? '—' : mil(selectedResult.benchmark) + ' 백만원'} />
        <Detail label="신용 스프레드 +1bp" value={mil(selectedResult.credit, 3) + ' 백만원'} />
        <Detail label="USD/KRW +1%" value={mil(selectedResult.fx_delta) + ' 백만원'} />
        <Detail label="EUR/KRW +1%" value={mil(selectedResult.eur_fx_delta) + ' 백만원'} />
        <Detail label="3개월 Carry" value={mil(selectedResult.carry_3m) + ' 백만원'} />
        <Detail label="3개월 Roll-down" value={mil(selectedResult.rolldown_3m) + ' 백만원'} />
      </div> : <p className="empty">이 거래는 현재 계산에서 제외되어 있습니다.</p>}
    </Panel>}
  </>;
}

export function Detail({ label, value }: { label: string; value: React.ReactNode }) {
  return <div className="detail"><span>{label}</span><strong>{value}</strong></div>;
}

export function KeyRates(p: ViewProps) {
  const { result, hedges, setHedges } = p;
  const [scope, setScope] = useState('');
  const [display, setDisplay] = useState('main');
  const units = hedgeUnits(result, hedges);
  const hs = result.hedges as Data[];
  const tradeIndex = (result.trades as Data[]).findIndex(t => t.id === scope);

  const all = (result.key_rates as Data[]).map((k, i) => {
    const before = tradeIndex >= 0 ? k.trades[tradeIndex] : k.before;
    const hedge = tradeIndex >= 0 ? 0 : sum(hs.map((h, j) => units[j] * h.unit_key_rates[i]));
    return { _key: String(k.tenor), tenor: k.tenor, before, hedge, residual: before + hedge };
  });
  const main = [1 / 12, .25, .5, 1, 2, 3, 5, 10];
  const rows = display === 'all' ? all : all.filter(k => main.some(m => Math.abs(m - k.tenor) < 1e-6));

  const residual = (field: string, unit: string) =>
    result.summary[field] + hedgeContribution(result, hedges, unit);

  return <>
    <div className="metrics four">
      <Metric label="포트폴리오 DV01" value={mil(result.summary.delta)} unit="백만원" />
      <Metric label="헤지 후 DV01" value={mil(residual('delta', 'unit_delta'))} unit="백만원" />
      <Metric label="헤지 후 Vega" value={mil(residual('vega', 'unit_vega'))} unit="백만원" />
      <Metric label="헤지 거래 현재가치" value={mil(hedgeContribution(result, hedges, 'unit_value'))} unit="백만원" />
    </div>
    <Panel title="구간별 금리 민감도 (Key Rate DV01)" actions={<>
      <select aria-label="금리 민감도 대상" value={scope} onChange={e => setScope(e.target.value)}>
        <option value="">전체 포트폴리오</option>
        {(result.trades as Data[]).map(t => <option key={t.id} value={t.id}>{t.id} · {t.name}</option>)}
      </select>
      <select aria-label="표시 테너" value={display} onChange={e => setDisplay(e.target.value)}>
        <option value="main">주요 테너</option>
        <option value="all">전체 테너</option>
      </select>
    </>} note="단위: 백만원 / 1bp. 양수는 금리 상승 시 이익입니다. 개별 거래를 선택하면 해당 거래의 민감도만 표시합니다.">
      <Chart label="구간별 금리 민감도 막대 차트" height={350} option={lineOption(
        rows.map(r => tenor(r.tenor)),
        tradeIndex >= 0
          ? [{ name: '선택 거래', data: rows.map(r => r.before / 1e6), type: 'bar' }]
          : [
              { name: '헤지 전', data: rows.map(r => r.before / 1e6), type: 'bar' },
              { name: '헤지', data: rows.map(r => r.hedge / 1e6), type: 'bar' },
              { name: '헤지 후 잔여', data: rows.map(r => r.residual / 1e6), type: 'bar' },
            ],
      )} />
      <div className="table-wrap"><table>
        <thead><tr><th>테너</th>{rows.map(r => <th key={r.tenor}>{tenor(r.tenor)}</th>)}</tr></thead>
        <tbody>
          <tr><th>헤지 전</th>{rows.map(r => <td key={r.tenor}>{mil(r.before)}</td>)}</tr>
          <tr><th>헤지 후</th>{rows.map(r => <td key={r.tenor}>{mil(r.residual)}</td>)}</tr>
        </tbody>
      </table></div>
    </Panel>
    <Panel title="가상 헤지 거래" actions={<>
      <button onClick={() => setHedges(recommended(result))} disabled={!hs.length}>추천 헤지 적용</button>
      <button className="secondary" onClick={() => setHedges(Object.fromEntries(
        hs.map(h => [h.id, h.kind === 'IRS' ? h.notional : 0])))} disabled={!hs.length}>추천 IRS만 적용</button>
      <button className="secondary" onClick={() => setHedges({})}>헤지 초기화</button>
    </>} note="IRS 명목금액이 양수이면 고정금리 수취, 음수이면 고정금리 지급입니다. 추천 IRS는 전체 추천 조합에서 IRS만 가져온 값입니다. 입력한 헤지는 실제 포트폴리오에 저장되지 않습니다.">
      {hs.length ? <div className="table-wrap"><table className="hedge-table">
        <thead><tr><th>헤지 수단</th><th>계약 금리 / 환율</th><th>추천 명목금액 (억원)</th><th>가상 명목금액 (억원)</th><th>DV01 (백만원)</th><th>Vega (백만원)</th></tr></thead>
        <tbody>{hs.map((h, i) => <tr key={h.id}>
          <th>{h.name}</th>
          <td>{h.kind === 'FX_FORWARD' ? num(h.fixed, 2) : pct(h.fixed, 3)}</td>
          <td>{num(h.notional / 1e8, 1)}</td>
          <td><input type="number" step="1" aria-label={`${h.name} 헤지 명목금액`}
            value={Number(((hedges[h.id] ?? 0) / 1e8).toFixed(4))}
            onChange={e => {
              const v = e.target.value === '' ? 0 : Number(e.target.value);
              if (Number.isFinite(v)) setHedges({ ...hedges, [h.id]: v * 1e8 });
            }} /></td>
          <td>{mil(units[i] * h.unit_delta)}</td>
          <td>{mil(units[i] * h.unit_vega)}</td>
        </tr>)}</tbody>
      </table></div> : <p className="empty">활성 거래가 없어 헤지를 계산하지 않았습니다.</p>}
      <div className="details compact">
        <Detail label="USD/KRW +1% · 헤지 전 / 후"
          value={`${mil(result.summary.fx_delta)} / ${mil(residual('fx_delta', 'unit_fx_delta'))} 백만원`} />
        <Detail label="EUR/KRW +1% · 헤지 전 / 후"
          value={`${mil(result.summary.eur_fx_delta)} / ${mil(residual('eur_fx_delta', 'unit_eur_fx_delta'))} 백만원`} />
        <Detail label="신용 스프레드 +1bp" value={`${mil(result.summary.credit)} 백만원`} />
      </div>
    </Panel>
    <Panel title="신용등급별 스프레드 민감도" note="각 신용 커브만 1bp 상승시켰을 때의 가치 변화입니다. 단위: 백만원.">
      <Chart label="신용등급별 스프레드 민감도" height={260} option={lineOption(
        (result.credit_risks as Data[]).filter(c => !['KTB', 'KOFR', 'CD'].includes(c.rating)).map(c => c.rating),
        [{ name: '신용 민감도', type: 'bar', data: (result.credit_risks as Data[])
          .filter(c => !['KTB', 'KOFR', 'CD'].includes(c.rating)).map(c => c.before / 1e6) }],
      )} />
    </Panel>
  </>;
}

function heatOption(xs: string[], ys: string[], values: number[][], xName: string, yName: string, diverging = false): Data {
  const vals = values.map(v => v[2]);
  let min = Math.min(0, ...vals), max = Math.max(0, ...vals);
  if (diverging) {
    const m = Math.max(Math.abs(min), Math.abs(max), 0.000001);
    min = -m; max = m;
  } else {
    min = vals.length ? Math.min(...vals) : 0;
    max = vals.length ? Math.max(...vals) : 1;
    if (min === max) max = min + 1;
  }
  return {
    tooltip: {
      position: 'top',
      formatter: (p: any) => `${xName}: ${xs[p.value[0]]}<br/>${yName}: ${ys[p.value[1]]}<br/><b>${num(p.value[2], 2)}</b>`,
    },
    grid: { left: 20, right: 20, top: 15, bottom: 75, containLabel: true },
    xAxis: { type: 'category', data: xs, name: '', splitArea: { show: true } },
    yAxis: { type: 'category', data: ys, inverse: true, splitArea: { show: true } },
    visualMap: {
      min, max, calculable: true, orient: 'horizontal', left: 'center', bottom: 0,
      inRange: { color: diverging ? ['#d9534f', '#f7f7f7', '#3478d4'] : ['#eef4ff', '#9bbcf0', '#245fbd'] },
    },
    series: [{
      type: 'heatmap', data: values,
      label: {
        show: true, fontSize: 11,
        formatter: (p: any) => num(p.value[2], 2),
        color: '#172333',
      },
      itemStyle: { borderColor: '#fff', borderWidth: 2 },
    }],
  };
}

export function Volatility(p: ViewProps) {
  const { result } = p;
  const [scope, setScope] = useState('');
  const [surface, setSurface] = useState('black');
  const cal = result.calibration as Data[];
  const expiries = [...new Set(cal.map(c => c.expiry as number))].sort((a, b) => a - b);
  const tenors = [...new Set(cal.map(c => c.tenor as number))].sort((a, b) => a - b);
  const [node, setNode] = useState(0);
  const current = cal[Math.min(node, cal.length - 1)];
  const ti = (result.trades as Data[]).findIndex(t => t.id === scope);

  const vegas = cal.map(c => ti >= 0 ? c.vega_trades[ti] : c.vega);
  const matrix = (fn: (c: Data, i: number) => number) =>
    cal.map((c, i) => [tenors.indexOf(c.tenor), expiries.indexOf(c.expiry), fn(c, i)]);

  const caps = result.capfloor as Data[];
  const capE = [...new Set(caps.map(c => c.expiry as number))];
  const capK = [...new Set(caps.map(c => c.strike as number))];
  const normal = surface === 'normal';

  return <>
    <div className="metrics four">
      <Metric label="전체 Vega" value={mil(result.summary.vega)} unit="백만원" detail="전체 변동성 +1%p" />
      <Metric label="스왑션 구간 Vega 합계" value={mil(sum(cal.map(c => c.vega)))} unit="백만원" />
      <Metric label="최대 SABR 오차" value={num(Math.max(...cal.map(c => c.rmse)) * 100, 4)} unit="%p" />
      <Metric label="LMM 캘리브레이션 오차" value={num(result.lmm_rmse * 100, 3)} unit="%p" />
    </div>
    <div className="two-col">
      <Panel title="스왑션 Vega 행렬" actions={
        <select aria-label="Vega 대상" value={scope} onChange={e => setScope(e.target.value)}>
          <option value="">전체 포트폴리오</option>
          {(result.trades as Data[]).map(t => <option key={t.id} value={t.id}>{t.id} · {t.name}</option>)}
        </select>
      } note="행: 옵션 만기, 열: 기초스왑 테너. 각 구간의 Black 변동성을 1%p 높이고 재캘리브레이션한 가치 변화(백만원)입니다. 셀을 누르면 해당 스마일을 표시합니다.">
        <Chart label="스왑션 Vega 히트맵" height={380}
          onClick={e => {
            const [x, y] = e.value;
            const i = cal.findIndex(c => c.expiry === expiries[y] && c.tenor === tenors[x]);
            if (i >= 0) setNode(i);
          }}
          option={heatOption(tenors.map(tenor), expiries.map(tenor), matrix((_, i) => vegas[i] / 1e6), '기초스왑', '옵션 만기', true)} />
      </Panel>
      <Panel title="스왑션 변동성 표면" actions={
        <select aria-label="변동성 표시 방식" value={surface} onChange={e => setSurface(e.target.value)}>
          <option value="black">Black (%)</option>
          <option value="normal">Normal (bp)</option>
          <option value="lmm">LMM Black (%)</option>
        </select>
      } note="SABR로 캘리브레이션한 ATM 변동성입니다. Normal 변동성은 동일한 옵션 가격을 주는 정규 변동성으로 변환했습니다.">
        <Chart label="스왑션 변동성 표면" height={380} option={heatOption(
          tenors.map(tenor), expiries.map(tenor),
          matrix(c => normal ? c.normal_atm * 10000 : (surface === 'lmm' ? (c.lmm_atm ?? 0) : c.sabr_atm) * 100),
          '기초스왑', '옵션 만기',
        )} />
      </Panel>
    </div>
    <div className="two-col">
      <Panel title="SABR 변동성 스마일" actions={
        <select aria-label="스마일 구간" value={Math.min(node, cal.length - 1)} onChange={e => setNode(Number(e.target.value))}>
          {cal.map((c, i) => <option key={i} value={i}>{tenor(c.expiry)} × {tenor(c.tenor)}</option>)}
        </select>
      }>
        {current && <>
          <Chart label="SABR 스마일" height={300} option={lineOption(
            current.strikes.map((k: number) => pct(k, 2)),
            [
              { name: '시장 Black (%)', data: current.market_vols.map((v: number) => v * 100) },
              { name: 'SABR (%)', data: current.fitted_vols.map((v: number) => v * 100), dashed: true },
            ],
          )} />
          <div className="details compact">
            <Detail label="Alpha" value={num(current.alpha, 4)} />
            <Detail label="Beta" value={num(current.beta, 2)} />
            <Detail label="Rho" value={num(current.rho, 3)} />
            <Detail label="Nu" value={num(current.nu, 3)} />
          </div>
        </>}
      </Panel>
      <Panel title="캡·플로어 변동성 표면" note="행: 만기, 열: 행사가. 캡·플로어 시장 호가는 해석적 평가에 사용되며, LMM 몬테카를로는 스왑션으로 캘리브레이션한 선도금리 변동성을 사용합니다.">
        {caps.length ? <Chart label="캡 플로어 변동성 표면" height={350} option={heatOption(
          capK.map(k => pct(k, 2)), capE.map(tenor),
          caps.map(c => [capK.indexOf(c.strike), capE.indexOf(c.expiry), normal ? c.normal * 10000 : c.black * 100]),
          '행사가', '만기',
        )} /> : <p className="empty">입력된 캡·플로어 변동성 표면이 없습니다.</p>}
      </Panel>
    </div>
  </>;
}

export function Scenarios(p: ViewProps) {
  const { result, hedges } = p;
  const [scope, setScope] = useState('');
  const values = scenarioValues(result, hedges, scope);
  const parallel = values.filter(s => s.kind === 'stress' || s.kind === 'base');
  const slopes = values.filter(s => s.kind === 'steepener' || s.kind === 'flattener');
  const trade = (result.trades as Data[]).find(t => t.id === scope);
  const delta = trade ? trade.delta : result.summary.delta;
  const gamma = trade ? trade.gamma : result.summary.gamma;
  const payoffTrade = trade ?? (result.trades as Data[]).find(t => t.id === p.selected) ?? result.trades[0];

  const scaled = (v: number | null) => v == null ? null : v / 1e6;
  return <>
    <div className="filters standalone">
      <label>분석 대상 <select aria-label="시나리오 분석 대상" value={scope} onChange={e => setScope(e.target.value)}>
        <option value="">전체 포트폴리오 및 가상 헤지</option>
        {(result.trades as Data[]).map(t => <option key={t.id} value={t.id}>{t.id} · {t.name}</option>)}
      </select></label>
    </div>
    <Panel title="평행 금리 이동에 따른 손익" note="모든 국내 커브를 이동시켜 재평가한 손익입니다. 단위: 백만원. 컨벡서티 효과는 전체 재평가 손익에서 선형 DV01 효과를 뺀 값입니다.">
      <Chart label="평행 금리 이동 손익" height={360} option={lineOption(
        parallel.map(s => s.label),
        [
          { name: scope ? '선택 거래' : '포트폴리오', data: parallel.map(s => scaled(s.portfolio)) },
          ...(!scope ? [{ name: '가상 헤지 반영', data: parallel.map(s => scaled(s.residual)) }] : []),
          { name: '선형 근사', data: parallel.map(s => delta * s.shock_bp / 1e6), dashed: true },
        ],
      )} />
    </Panel>
    <div className="two-col">
      <Panel title="시나리오별 손익 및 컨벡서티">
        <div className="table-wrap"><table>
          <thead><tr><th>금리 이동</th><th>손익</th><th>선형 효과</th><th>컨벡서티 효과</th><th>Gamma 근사</th><th>헤지 후</th></tr></thead>
          <tbody>{parallel.map(s => <tr key={s.label}>
            <th>{s.label}</th>
            <td>{mil(s.portfolio)}</td>
            <td>{mil(delta * s.shock_bp)}</td>
            <td>{s.portfolio == null ? '—' : mil(s.portfolio - delta * s.shock_bp)}</td>
            <td>{mil(delta * s.shock_bp + .5 * gamma * s.shock_bp ** 2)}</td>
            <td>{scope ? '—' : mil(s.residual)}</td>
          </tr>)}</tbody>
        </table></div>
        {parallel.filter(s => !s.available).map(s => <p className="error-text" key={s.label}>{s.label}: {s.error}</p>)}
      </Panel>
      <div>
        <Panel title="스티프닝 · 플래트닝" note="스티프닝: 1년 이하 −50bp, 10년 이상 +50bp. 플래트닝은 반대 방향이며, 중간 구간은 선형으로 변합니다. 단위: 백만원.">
          <Chart label="커브 기울기 시나리오" height={250} option={lineOption(
            slopes.map(s => s.label),
            [
              { name: '손익', data: slopes.map(s => scaled(s.portfolio)), type: 'bar' },
              ...(!scope ? [{ name: '가상 헤지 반영', data: slopes.map(s => scaled(s.residual)), type: 'bar' }] : []),
            ],
          )} />
          <div className="table-wrap"><table><thead><tr><th>시나리오</th><th>손익</th><th>헤지 후</th></tr></thead>
            <tbody>{slopes.map(s => <tr key={s.label}><th>{s.label}</th><td>{mil(s.portfolio)}</td><td>{scope ? '—' : mil(s.residual)}</td></tr>)}</tbody>
          </table></div>
        </Panel>
      </div>
    </div>
    {payoffTrade ? <div className="two-col">
      <Panel title={`계약상 페이오프 · ${payoffTrade.id}`} actions={
        <select aria-label="페이오프 거래" value={payoffTrade.id} onChange={e => setScope(e.target.value)}>
          {(result.trades as Data[]).map(t => <option key={t.id} value={t.id}>{t.id} · {t.name}</option>)}
        </select>
      } note={`${payoffTrade.profile.label}. 가로축은 기준 금리입니다. 단위: 백만원.`}>
        <Chart label="거래별 계약상 페이오프" option={lineOption(
          payoffTrade.profile.rates.map((r: number) => pct(r, 2)),
          [{ name: payoffTrade.name, data: payoffTrade.profile.values.map((v: number) => v / 1e6) }],
        )} />
      </Panel>
      <Panel title={`시뮬레이션 가치 분포 · ${payoffTrade.id}`} note="할인된 경로별 가치의 분포입니다. 해석적 평가와 트리 평가는 단일 평가값을 표시합니다.">
        <Chart label="시뮬레이션 가치 분포" option={lineOption(
          payoffTrade.distribution.centers.map((v: number) => mil(v, 1)),
          [{ name: '경로 수', data: payoffTrade.distribution.counts, type: 'bar' }],
        )} />
        <div className="details compact">
          <Detail label="5% 분위" value={mil(payoffTrade.distribution.p05) + ' 백만원'} />
          <Detail label="중앙값" value={mil(payoffTrade.distribution.p50) + ' 백만원'} />
          <Detail label="95% 분위" value={mil(payoffTrade.distribution.p95) + ' 백만원'} />
        </div>
      </Panel>
    </div> : <Panel title="페이오프"><p className="empty">활성 거래가 없습니다.</p></Panel>}
  </>;
}
