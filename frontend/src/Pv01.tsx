import { Metric, Panel } from './common';
import { Data, Input, mil, sum, tenor } from './types';

export default function Pv01({ input, result }: { input: Input; result: Data }) {
  const table = result.pv01 as Data | undefined;
  const rows: Data[] = table?.rows ?? [];
  const tenors: number[] = table?.tenors ?? input.market.tenors;
  const ratings = rows.filter(r => r.credit);
  const auxiliary = rows.filter(r => !r.credit);
  const creditTotal = sum(ratings.map(r => r.total ?? 0));
  const keyRateTotal = sum((result.key_rates as Data[] | undefined)?.map(k => k.before) ?? []);

  if (!rows.length) {
    return <Panel title="신용등급 · 테너별 PV01">
      <div className="empty">위험 계산이 꺼져 있거나 활성 거래가 없습니다.</div>
    </Panel>;
  }

  return <>
    <div className="metrics four">
      <Metric label="PV01 합계" value={mil(table?.total)} unit="백만원" detail="모든 커브 · 1bp" />
      <Metric label="포트폴리오 DV01" value={mil(result.summary.delta)} unit="백만원" detail="금리 +1bp" />
      <Metric label="구간별 DV01 합계" value={mil(keyRateTotal)} unit="백만원" detail="모든 테너" />
      <Metric label="신용등급 소계" value={mil(creditTotal)} unit="백만원" detail="13개 등급" />
    </div>
    <Panel title="신용등급 및 테너별 PV01" note="단위: 백만원 / 1bp. 양수는 해당 커브의 해당 테너 금리가 1bp 오를 때 포트폴리오 가치가 늘어남을 뜻합니다. 각 칸은 한 커브의 한 테너만 ±10bp 움직인 뒤 1bp로 환산한 값이며, DV01과 같은 정의입니다. 13개 신용등급 아래에 KOFR와 CD를 함께 표시합니다. 이 두 커브도 포트폴리오 DV01과 구간별 DV01 계산에 포함됩니다. 칸을 모두 더한 합계는 비선형 때문에 평행 DV01과 약간 다를 수 있습니다.">
      <div className="table-wrap" data-testid="pv01-table">
        <table>
          <thead>
            <tr>
              <th>커브</th>
              {tenors.map(t => <th key={t}>{tenor(t)}</th>)}
              <th>합계</th>
            </tr>
          </thead>
          <tbody>
            {ratings.map(row => <tr key={row.curve}>
              <th>{row.curve}</th>
              {(row.values as number[]).map((v, i) => <td key={i} className={v < 0 ? 'negative' : ''} data-curve={row.curve} data-tenor={tenor(tenors[i])}>{Math.abs(v) < 1 ? '—' : mil(v)}</td>)}
              <td><b>{mil(row.total)}</b></td>
            </tr>)}
            {auxiliary.map(row => <tr key={row.curve} className="aux-row">
              <th>{row.curve}</th>
              {(row.values as number[]).map((v, i) => <td key={i} className={v < 0 ? 'negative' : ''}>{Math.abs(v) < 1 ? '—' : mil(v)}</td>)}
              <td><b>{mil(row.total)}</b></td>
            </tr>)}
          </tbody>
          <tfoot>
            <tr>
              <th>합계</th>
              {(table?.column_totals as number[] ?? tenors.map(() => 0)).map((v, i) =>
                <td key={i} className={v < 0 ? 'negative' : ''}><b>{Math.abs(v) < 1 ? '—' : mil(v)}</b></td>)}
              <td data-testid="pv01-total"><b>{mil(table?.total)}</b></td>
            </tr>
          </tfoot>
        </table>
      </div>
    </Panel>
  </>;
}
