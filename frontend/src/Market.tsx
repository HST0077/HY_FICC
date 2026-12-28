import { useEffect, useState } from 'react';
import { Chart, Panel, lineOption } from './common';
import { Data, Input, clone, num, pct, tenor } from './types';

function NumberInput({ value, onChange, scale = 1, label, step = 'any' }: {
  value: number; onChange: (v: number) => void; scale?: number; label: string; step?: string;
}) {
  const [text, setText] = useState(String(Number((value * scale).toFixed(8))));
  useEffect(() => {
    setText(prev => {
      const parsed = Number(prev);
      if (prev !== '' && Math.abs(parsed / scale - value) < 1e-12) return prev;
      return String(Number((value * scale).toFixed(8)));
    });
  }, [value, scale]);
  return <input type="number" step={step} aria-label={label} value={text}
    onChange={e => {
      setText(e.target.value);
      onChange(e.target.value === '' ? NaN : Number(e.target.value) / scale);
    }} />;
}

export { NumberInput };

const foreignCurves: [string, string][] = [
  ['kofr_zeros', 'KOFR'],
  ['cd_zeros', 'CD'],
  ['sofr_zeros', 'SOFR'],
  ['eur_zeros', 'EUR 할인'],
  ['euribor_zeros', 'EURIBOR'],
];

export default function Market({ input, result, apply, busy }: {
  input: Input; result: Data; apply: (input: Input) => Promise<boolean>; busy: boolean;
}) {
  const [draft, setDraft] = useState<Input>(() => clone(input));
  const [dirty, setDirty] = useState(false);
  const [tab, setTab] = useState('curves');
  const [simCurve, setSimCurve] = useState('KTB');
  const [error, setError] = useState('');

  useEffect(() => {
    if (!dirty) setDraft(clone(input));
  }, [input, dirty]);

  const edit = (fn: (d: Input) => void) => {
    setDraft(prev => {
      const d = clone(prev);
      fn(d);
      return d;
    });
    setDirty(true);
  };
  const m = draft.market;
  const ts: number[] = m.tenors;

  const curveRows: { name: string; values: number[]; set: (d: Input, i: number, v: number) => void }[] = [
    ...(m.curves as Data[]).map((c, ci) => ({
      name: c.rating as string,
      values: c.zeros as number[],
      set: (d: Input, i: number, v: number) => { d.market.curves[ci].zeros[i] = v; },
    })),
    ...foreignCurves.filter(([key]) => Array.isArray(m[key])).map(([key, name]) => ({
      name, values: m[key] as number[],
      set: (d: Input, i: number, v: number) => { d.market[key][i] = v; },
    })),
  ];

  const submit = async () => {
    setError('');
    const invalid = JSON.stringify(draft, (_, v) => typeof v === 'number' && !Number.isFinite(v) ? '__invalid__' : v);
    if (invalid.includes('__invalid__')) {
      setError('비어 있거나 유효하지 않은 숫자가 있습니다.');
      return;
    }
    // Preserve trades and settings only as edited here; use latest trades if they changed elsewhere.
    const next = clone(draft);
    next.trades = clone(input.trades);
    if (await apply(next)) setDirty(false);
  };

  const simulation = (result.simulation as Data[]).find(s => s.rating === simCurve);
  const visible = (m.curves as Data[]).filter(c => ['KTB', 'AAA', 'AA', 'A', 'BBB', 'BB'].includes(c.rating));

  return <>
    <div className={'apply-bar ' + (dirty ? 'dirty' : '')}>
      <span>{dirty ? '적용하지 않은 시장데이터 변경이 있습니다.' : '현재 적용된 시장데이터입니다.'}</span>
      <div className="actions">
        <button className="secondary" disabled={!dirty || busy} onClick={() => { setDraft(clone(input)); setDirty(false); setError(''); }}>변경 취소</button>
        <button disabled={!dirty || busy} onClick={submit}>{busy ? '계산 중…' : '적용 및 재계산'}</button>
      </div>
    </div>
    {error && <div className="notice error" role="alert">{error}</div>}
    <div className="subtabs">
      {[['curves', '수익률 곡선'], ['correlation', '상관계수'], ['volatility', '변동성'], ['settings', '평가 설정']].map(([id, label]) =>
        <button key={id} className={tab === id ? '' : 'secondary'} onClick={() => setTab(id)}>{label}</button>)}
    </div>

    {tab === 'curves' && <>
      <Panel title="신용등급별 수익률 곡선" note="연속복리 제로금리입니다. 13개 신용 커브와 보조 시장 커브를 각각 LMM으로 시뮬레이션합니다.">
        <Chart label="신용등급별 수익률 곡선" option={lineOption(
          ts.map(tenor),
          visible.map(c => ({ name: c.rating, data: (c.zeros as number[]).map(z => z * 100) })),
          '%',
        )} />
      </Panel>
      <Panel title="커브 입력 (%)">
        <div className="table-wrap"><table className="edit-table">
          <thead><tr><th>커브</th>{ts.map(t => <th key={t}>{tenor(t)}</th>)}</tr></thead>
          <tbody>{curveRows.map(c => <tr key={c.name}>
            <th>{c.name}</th>
            {c.values.map((v, i) => <td key={i}><NumberInput label={`${c.name} ${tenor(ts[i])} 금리`}
              value={v} scale={100} onChange={x => edit(d => c.set(d, i, x))} /></td>)}
          </tr>)}</tbody>
        </table></div>
      </Panel>
      <Panel title="CRS 베이시스 (bp)">
        <div className="table-wrap"><table className="edit-table">
          <thead><tr><th>커브</th>{ts.map(t => <th key={t}>{tenor(t)}</th>)}</tr></thead>
          <tbody>{([['crs_basis_curve', 'USD 베이시스'], ['eur_basis_curve', 'EUR 베이시스']] as const)
            .filter(([key]) => Array.isArray(m[key])).map(([key, name]) => <tr key={key}>
              <th>{name}</th>
              {(m[key] as number[]).map((v, i) => <td key={i}>
                <NumberInput label={`${name} ${tenor(ts[i])}`} value={v} scale={10000}
                  onChange={x => edit(d => { d.market[key][i] = x; })} />
              </td>)}
            </tr>)}</tbody>
        </table></div>
      </Panel>
      <Panel title="LMM 시뮬레이션 분포" actions={
        <select aria-label="시뮬레이션 커브" value={simCurve} onChange={e => setSimCurve(e.target.value)}>
          {(result.simulation as Data[]).map(s => <option key={s.rating}>{s.rating}</option>)}
        </select>
      } note="각 시점에 고정되는 3개월 선도금리의 분포입니다.">
        {simulation ? <Chart label="LMM 시뮬레이션 분포" option={lineOption(
          simulation.points.map((p: Data) => tenor(p.time)),
          [
            { name: '5% 분위', data: simulation.points.map((p: Data) => p.p05 * 100), dashed: true },
            { name: '평균', data: simulation.points.map((p: Data) => p.mean * 100) },
            { name: '95% 분위', data: simulation.points.map((p: Data) => p.p95 * 100), dashed: true },
          ], '%',
        )} /> : <p className="empty">활성 거래가 없어 시뮬레이션 결과가 없습니다.</p>}
      </Panel>
    </>}

    {tab === 'correlation' && <Panel title="13개 신용 커브의 상관계수" note="대칭이며 양의 준정부호인 행렬이어야 합니다. 한 값을 수정하면 대칭 위치의 값도 함께 변경됩니다.">
      <div className="table-wrap"><table className="edit-table correlation">
        <thead><tr><th></th>{(m.curves as Data[]).map(c => <th key={c.rating}>{c.rating}</th>)}</tr></thead>
        <tbody>{(m.correlation as number[][]).map((row, i) => <tr key={i}>
          <th>{m.curves[i].rating}</th>
          {row.map((v, j) => <td key={j} style={{ background: `rgba(23,100,216,${Math.max(0, v || 0) * .22})` }}>
            {i === j ? num(v, 2) : <NumberInput label={`${m.curves[i].rating} ${m.curves[j].rating} 상관계수`}
              value={v} onChange={x => edit(d => { d.market.correlation[i][j] = x; d.market.correlation[j][i] = x; })} />}
          </td>)}
        </tr>)}</tbody>
      </table></div>
    </Panel>}

    {tab === 'volatility' && <>
      <Panel title="스왑션 변동성 입력" note="Black 변동성은 %, Normal 변동성은 bp로 표시합니다. 행사가 열은 ATM 대비 차이(bp)입니다.">
        <div className="table-wrap"><table className="edit-table">
          <thead><tr><th>만기 × 테너</th><th>호가 방식</th>
            {(m.swaptions[0]?.offsets_bp as number[] ?? []).map((o, i) => <th key={i}>{o > 0 ? '+' : ''}{o}bp</th>)}
          </tr></thead>
          <tbody>{(m.swaptions as Data[]).map((s, i) => {
            const normal = s.quote_type === 'normal';
            return <tr key={i}>
              <th>{tenor(s.expiry)} × {tenor(s.tenor)}</th>
              <td>{normal ? 'Normal (bp)' : 'Black (%)'}</td>
              {(s.vols as number[]).map((v, j) => <td key={j}>
                <NumberInput label={`스왑션 ${tenor(s.expiry)} ${tenor(s.tenor)} ${s.offsets_bp[j]}bp 변동성`}
                  value={v} scale={normal ? 10000 : 100}
                  onChange={x => edit(d => { d.market.swaptions[i].vols[j] = x; })} />
              </td>)}
            </tr>;
          })}</tbody>
        </table></div>
      </Panel>
      {m.capfloor && <Panel title="캡·플로어 변동성 입력" note={`호가 방식: ${m.capfloor.quote_type === 'normal' ? 'Normal (bp)' : 'Black (%)'}`}>
        <div className="table-wrap"><table className="edit-table">
          <thead><tr><th>만기</th>{(m.capfloor.strikes as number[]).map(k => <th key={k}>{pct(k, 2)}</th>)}</tr></thead>
          <tbody>{(m.capfloor.vols as number[][]).map((row, i) => <tr key={i}>
            <th>{tenor(m.capfloor.expiries[i])}</th>
            {row.map((v, j) => <td key={j}><NumberInput
              label={`캡 ${tenor(m.capfloor.expiries[i])} ${pct(m.capfloor.strikes[j])} 변동성`}
              value={v} scale={m.capfloor.quote_type === 'normal' ? 10000 : 100}
              onChange={x => edit(d => { d.market.capfloor.vols[i][j] = x; })} /></td>)}
          </tr>)}</tbody>
        </table></div>
      </Panel>}
    </>}

    {tab === 'settings' && <Panel title="시장 및 평가 설정">
      <div className="form-grid">
        <label>담보 할인 커브<select value={m.discount_curve ?? 'KTB'} onChange={e => edit(d => { d.market.discount_curve = e.target.value; })}>
          <option value="KTB">KTB</option>
          {m.kofr_zeros && <option value="KOFR">KOFR</option>}
        </select></label>
        <label>평가 모드<select value={draft.settings.pricing_mode ?? 'lmm'} onChange={e => edit(d => { d.settings.pricing_mode = e.target.value; })}>
          <option value="lmm">LMM 몬테카를로</option>
          <option value="hybrid">혼합: 해석적 평가 + Hull-White 트리</option>
        </select></label>
        <label>LMM 측도<select value={draft.settings.measure ?? 'spot'} onChange={e => edit(d => { d.settings.measure = e.target.value; })}>
          <option value="spot">Spot measure</option>
          <option value="terminal">Terminal measure</option>
        </select></label>
        <label>난수<select value={draft.settings.random ?? 'pseudo'} onChange={e => edit(d => { d.settings.random = e.target.value; })}>
          <option value="pseudo">의사난수</option>
          <option value="sobol">Sobol 수열</option>
        </select></label>
        <label>시뮬레이션 경로 수<NumberInput label="시뮬레이션 경로 수" value={draft.settings.paths} onChange={v => edit(d => { d.settings.paths = v; })} /></label>
        <label>난수 시드<NumberInput label="난수 시드" value={draft.settings.seed} onChange={v => edit(d => { d.settings.seed = v; })} /></label>
        <label>SABR Beta<NumberInput label="SABR Beta" value={m.sabr_beta} onChange={v => edit(d => { d.market.sabr_beta = v; })} /></label>
        <label>USD/KRW<NumberInput label="USD/KRW" value={m.fx_spot} onChange={v => edit(d => { d.market.fx_spot = v; })} /></label>
        <label>EUR/KRW<NumberInput label="EUR/KRW" value={m.eur_fx_spot ?? 1500} onChange={v => edit(d => { d.market.eur_fx_spot = v; })} /></label>
        <label>USD/KRW 변동성 (%)<NumberInput label="USD/KRW 변동성" value={m.fx_vol} scale={100} onChange={v => edit(d => { d.market.fx_vol = v; })} /></label>
        <label>EUR/KRW 변동성 (%)<NumberInput label="EUR/KRW 변동성" value={m.eur_fx_vol ?? .1} scale={100} onChange={v => edit(d => { d.market.eur_fx_vol = v; })} /></label>
        <label>Hull-White 평균회귀<NumberInput label="Hull-White 평균회귀" value={m.hw_reversion ?? .03} onChange={v => edit(d => { d.market.hw_reversion = v; })} /></label>
        <label>Hull-White 변동성 (bp, 0=자동)<NumberInput label="Hull-White 변동성" value={m.hw_sigma ?? 0} scale={10000} onChange={v => edit(d => { d.market.hw_sigma = v; })} /></label>
      </div>
    </Panel>}
  </>;
}
