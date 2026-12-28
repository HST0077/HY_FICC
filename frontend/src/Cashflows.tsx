import { useMemo, useState } from 'react';
import { Chart, Grid, Panel, lineOption, moneyCol } from './common';
import { Data, Input, mil, num, pct, sum, tenor } from './types';

export default function Cashflows({ input, result, selected, select }: {
  input: Input; result: Data; selected: string; select: (id: string) => void;
}) {
  const [pv, setPv] = useState(true);
  const trade = (result.trades as Data[]).find(t => t.id === selected);
  const flows: Data[] = trade ? trade.cashflows : result.cashflows;

  const rows = useMemo(() => flows.map((c, i) => ({ ...c, _key: String(i) })), [flows]);
  const mapping = (result.cashflow_mapping as Data[]);

  return <>
    <Panel title="예상 현금흐름" actions={
      <select aria-label="현금흐름 거래" value={trade ? selected : ''} onChange={e => select(e.target.value)}>
        <option value="">전체 포트폴리오</option>
        {(result.trades as Data[]).map(t => <option key={t.id} value={t.id}>{t.id} · {t.name}</option>)}
      </select>
    } note={trade?.cashflow_note || '단위: 백만원. 외화 현금흐름은 원화로 환산했습니다. CRS는 평가일 이후의 잔여 현금흐름만 포함합니다.'}>
      <Chart label="예상 현금흐름" height={320} option={lineOption(
        flows.map(c => tenor(c.time)),
        [
          { name: '예상 금액', data: flows.map(c => c.amount / 1e6), type: 'bar' },
          { name: '현재가치', data: flows.map(c => c.pv / 1e6) },
        ],
      )} />
      <div className="filter-summary">
        예상 금액 합계 <b>{mil(sum(flows.map(c => c.amount)))}</b> 백만원 ·
        현금흐름 현재가치 합계 <b>{mil(sum(flows.map(c => c.pv)))}</b> 백만원
        {trade && <> · 거래 PV <b>{mil(trade.pv)}</b> 백만원</>}
      </div>
    </Panel>
    <Panel title="신용등급 및 테너별 현금흐름 매핑" actions={
      <select aria-label="매핑 표시" value={pv ? 'pv' : 'amount'} onChange={e => setPv(e.target.value === 'pv')}>
        <option value="pv">현재가치</option>
        <option value="amount">예상 금액</option>
      </select>
    } note="전체 포트폴리오의 현금흐름을 해당 커브의 인접한 두 테너에 시간 비율로 배분합니다. 구조화채권은 발행자 신용 커브, 파생상품은 예측 커브에 매핑합니다. 단위: 백만원.">
      <div className="table-wrap"><table>
        <thead><tr><th>커브</th>{(input.market.tenors as number[]).map(t => <th key={t}>{tenor(t)}</th>)}<th>합계</th></tr></thead>
        <tbody>{mapping.map(m => {
          const v: number[] = pv ? m.pv : m.amounts;
          return <tr key={m.curve}><th>{m.curve}</th>
            {v.map((x, i) => <td key={i} className={x < 0 ? 'negative' : ''}>{Math.abs(x) < 1 ? '—' : mil(x)}</td>)}
            <td><b>{mil(sum(v))}</b></td>
          </tr>;
        })}</tbody>
      </table></div>
    </Panel>
    <Panel title={trade ? `현금흐름 상세 · ${trade.id}` : '현금흐름 상세 · 전체 포트폴리오'}>
      <Grid rows={rows} label="현금흐름 상세" columns={[
        { field: 'time', headerName: '시점', width: 90, valueFormatter: p => num(p.value, 2) + '년' },
        ...(trade ? [{ field: 'date', headerName: '지급일', width: 125 }] : []),
        ...(trade ? [
          moneyCol('domestic', '원화 금액'),
          moneyCol('foreign_krw', '외화 금액 (원화)'),
        ] : []),
        moneyCol('amount', '예상 금액'),
        moneyCol('pv', '현재가치'),
        ...(trade ? [
          { field: 'discount_factor', headerName: '할인계수', valueFormatter: (p: any) => num(p.value, 5) },
          { field: 'initial_forward', headerName: '초기 선도금리', valueFormatter: (p: any) => pct(p.value, 3) },
        ] : []),
      ]} />
    </Panel>
  </>;
}
