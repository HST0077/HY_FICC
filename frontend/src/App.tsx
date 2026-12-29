import { useEffect, useRef, useState } from 'react';
import Cashflows from './Cashflows';
import Market from './Market';
import Pv01 from './Pv01';
import TradeDialog from './TradeDialog';
import { Blotter, KeyRates, Scenarios, Volatility } from './Views';
import { HedgeMap, Input, Product, Snapshot, Trade, api, clone, recommended } from './types';

const pages = [
  ['blotter', '거래 · 그릭스', '북과 거래별 평가액 및 위험 민감도'],
  ['rates', '금리 위험 · 헤지', '구간별 DV01과 가상 헤지에 따른 잔여 위험'],
  ['pv01', '신용등급 · PV01', '신용등급과 테너별 포트폴리오 PV01'],
  ['volatility', '변동성 · 베가', '스왑션 Vega와 SABR 변동성 표면'],
  ['scenarios', '시나리오 · 페이오프', '금리 충격에 따른 손익과 상품별 페이오프'],
  ['cashflows', '현금흐름', '거래 및 신용등급별 예상 현금흐름'],
  ['market', '시장데이터 · 모델', '수익률 곡선, 상관계수, 변동성 및 평가 설정'],
] as const;

function currentPage() {
  const hash = window.location.hash.slice(1);
  return pages.some(p => p[0] === hash) ? hash : 'blotter';
}

export default function App() {
  const [page, setPage] = useState(currentPage);
  const [snapshot, setSnapshot] = useState<Snapshot | null>(null);
  const [products, setProducts] = useState<Product[]>([]);
  const [selected, setSelected] = useState('');
  const [hedges, setHedgesState] = useState<HedgeMap>({});
  const hedgeMode = useRef<'none' | 'recommended' | 'custom'>('none');
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const [connected, setConnected] = useState(false);
  const [dialog, setDialog] = useState<{ id: string | null } | null>(null);
  const socket = useRef<WebSocket | null>(null);
  const revision = useRef(0);
  const file = useRef<HTMLInputElement>(null);
  const latest = useRef<Snapshot | null>(null);
  const [fallback, setFallback] = useState(false);
  const fallbackRef = useRef(false);
  const demoRunning = useRef(false);
  const demoGeneration = useRef(0);

  const accept = (s: Snapshot, force = false) => {
    const previous = latest.current;
    if (!force && s.revision < revision.current) return;
    if (!force && s.hosted && previous?.hosted && s.revision === previous.revision
        && s.timestamp < previous.timestamp) return;
    revision.current = s.revision;
    latest.current = s;
    if (s.hosted && s.source !== 'demo' && demoRunning.current && previous
        && s.revision !== previous.revision) {
      demoRunning.current = false;
      demoGeneration.current += 1;
    }
    setSnapshot(s);
    if (hedgeMode.current === 'recommended') {
      setHedgesState(recommended(s.result));
    } else {
      setHedgesState(prev => Object.fromEntries(
        Object.entries(prev).filter(([id]) => s.result.hedges.some((h: any) => h.id === id)),
      ));
    }
  };

  useEffect(() => {
    const onHash = () => { setPage(currentPage()); window.scrollTo(0, 0); };
    window.addEventListener('hashchange', onHash);
    return () => window.removeEventListener('hashchange', onHash);
  }, []);

  useEffect(() => {
    let disposed = false;
    let timer: number | undefined;
    const message = (e: unknown) => e instanceof Error ? e.message : String(e);

    let hosted = false;
    let failures = 0;
    api('/sample').then(d => {
      if (!disposed) { setProducts(d.products); hosted = !!d.hosted; }
    }).catch(e => { if (!disposed) setError(message(e)); });
    api<Snapshot>('/configuration').then(s => { if (!disposed) accept(s); })
      .catch(e => { if (!disposed) setError(message(e)); });

    let polling = false;
    const poll = window.setInterval(async () => {
      if (disposed || !fallbackRef.current || polling) return;
      polling = true;
      try {
        const r = await api<{ revision: number }>('/revision');
        if (latest.current && r.revision !== latest.current.revision) {
          const s = await api<Snapshot>('/configuration');
          if (!disposed) accept(s);
        }
      } catch {
        // The next poll retries transient connection failures.
      } finally {
        polling = false;
      }
    }, 5000);

    const connect = () => {
      if (disposed) return;
      const protocol = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
      const ws = new WebSocket(`${protocol}//${window.location.host}/api/hedging/stream`);
      socket.current = ws;
      let first = true;
      ws.onopen = () => {
        if (disposed) return;
        failures = 0;
        setConnected(true);
      };
      ws.onmessage = event => {
        if (disposed) return;
        const data = JSON.parse(event.data);
        if (data.type === 'update') {
          if (fallbackRef.current) {
            fallbackRef.current = false;
            setFallback(false);
            demoRunning.current = false;
            demoGeneration.current += 1;
          }
          accept(data, first);
          first = false;
        } else if (data.type === 'stream_status') {
          setSnapshot(s => s ? { ...s, streaming: data.streaming } : s);
        } else if (data.type === 'error') {
          setError(data.detail);
          setSnapshot(s => s ? { ...s, streaming: false } : s);
        }
      };
      ws.onclose = () => {
        if (disposed) return;
        setConnected(false);
        if (!first) {
          setSnapshot(s => s?.hosted ? { ...s, streaming: false } : s);
        }
        failures += 1;
        if ((hosted || latest.current?.hosted) && failures >= 2) {
          fallbackRef.current = true;
          setFallback(true);
        }
        timer = window.setTimeout(connect, fallbackRef.current ? 15000 : 2000);
      };
      ws.onerror = () => ws.close();
    };
    connect();
    return () => {
      disposed = true;
      window.clearTimeout(timer);
      window.clearInterval(poll);
      demoRunning.current = false;
      demoGeneration.current += 1;
      socket.current?.close();
    };
  }, []);

  const apply = async (input: Input): Promise<boolean> => {
    setBusy(true);
    setError('');
    try {
      const s = await api<Snapshot>('/configuration', 'PUT', input);
      accept(s);
      return true;
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
      return false;
    } finally {
      setBusy(false);
    }
  };

  const setHedges = (h: HedgeMap) => {
    hedgeMode.current = 'custom';
    if (snapshot) {
      const rec = recommended(snapshot.result);
      const keys = Object.keys(rec);
      if (keys.length && keys.every(k => (h[k] ?? 0) === rec[k])) hedgeMode.current = 'recommended';
    }
    setHedgesState(h);
  };

  const toggleStream = () => {
    if (fallbackRef.current && latest.current) {
      const generation = ++demoGeneration.current;
      if (demoRunning.current) {
        demoRunning.current = false;
        setSnapshot(s => s ? { ...s, streaming: false } : s);
        return;
      }
      demoRunning.current = true;
      setSnapshot(s => s ? { ...s, streaming: true } : s);
      let tick = 0;
      const run = async () => {
        if (!demoRunning.current || generation !== demoGeneration.current) return;
        const current = latest.current;
        if (!current) return;
        try {
          const next = await api<Snapshot>('/demo', 'POST', {
            input: current.input, revision: current.revision, tick: ++tick,
          });
          if (!demoRunning.current || generation !== demoGeneration.current) return;
          accept(next);
          if (demoRunning.current) window.setTimeout(run, 5000);
        } catch (e) {
          if (generation !== demoGeneration.current) return;
          demoRunning.current = false;
          setError(e instanceof Error ? e.message : String(e));
          setSnapshot(s => s ? { ...s, streaming: false } : s);
        }
      };
      window.setTimeout(run, 5000);
      return;
    }
    const ws = socket.current;
    if (!ws || ws.readyState !== WebSocket.OPEN || !snapshot) return;
    ws.send(JSON.stringify({ action: snapshot.streaming ? 'stop' : 'start', interval: 5 }));
  };

  const download = () => {
    if (!snapshot) return;
    const blob = new Blob([JSON.stringify(snapshot.input, null, 2)], { type: 'application/json' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = 'hy-ficc-portfolio.json';
    a.click();
    URL.revokeObjectURL(url);
  };

  const upload = async (f: File) => {
    try {
      const data = JSON.parse(await f.text());
      if (!data || typeof data !== 'object' || !data.market || !Array.isArray(data.trades))
        throw new Error('market과 trades가 포함된 JSON 파일이 필요합니다.');
      await apply(data);
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    }
  };

  const reset = async () => {
    try {
      if (snapshot?.streaming) toggleStream();
      const d = await api('/sample');
      if (await apply(d.input)) {
        hedgeMode.current = 'none';
        setHedgesState({});
        setSelected('');
      }
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    }
  };

  const info = pages.find(p => p[0] === page) ?? pages[0];
  const input = snapshot?.input;
  const result = snapshot?.result;

  const changeTrades = (fn: (trades: Trade[]) => Trade[]) => {
    if (!input) return;
    const next = clone(input);
    next.trades = fn(next.trades);
    void apply(next);
  };

  const props = input && result ? {
    input, result, products, selected, select: setSelected, hedges, setHedges,
    editTrade: (id?: string) => setDialog({ id: id ?? null }),
    deleteTrade: (id: string) => {
      if (window.confirm(`${id} 거래를 삭제하시겠습니까?`)) {
        changeTrades(ts => ts.filter(t => t.id !== id));
        setSelected('');
      }
    },
    toggleTrade: (id: string) => changeTrades(ts => ts.map(t => t.id === id ? { ...t, enabled: !t.enabled } : t)),
  } : null;

  return <div className="layout">
    <aside className="sidebar">
      <div className="brand"><span className="logo">HY</span><div><strong>HY FICC</strong><small>Interest Rate Risk</small></div></div>
      <nav aria-label="주 메뉴">
        {pages.map(([id, label]) => <a key={id} href={'#' + id} className={page === id ? 'active' : ''} aria-current={page === id ? 'page' : undefined}>{label}</a>)}
      </nav>
      <div className="sidebar-bottom">
        <a href="/zero-curve">국고·CD Zero Curve 도구 ↗</a>
        <small>C++ 가격평가 코어 · v0.2</small>
      </div>
    </aside>
    <main>
      <header className="topbar">
        <div><h1>{info[1]}</h1><div className="subtitle">{info[2]}</div></div>
        <div className="actions">
          <button className="secondary" onClick={download} disabled={!snapshot}>JSON 저장</button>
          <button className="secondary" onClick={() => file.current?.click()} disabled={busy}>JSON 불러오기</button>
          <input ref={file} type="file" accept="application/json,.json" hidden aria-label="JSON 파일"
            onChange={e => { const f = e.target.files?.[0]; if (f) void upload(f); e.target.value = ''; }} />
          <button className="secondary" onClick={reset} disabled={busy}>샘플 초기화</button>
          <button onClick={() => input && void apply(input)} disabled={!input || busy}>{busy ? '계산 중…' : '다시 계산'}</button>
        </div>
      </header>

      <div className="status-bar">
        <span className="badge sample">{input?.market.source === 'sample' ? '샘플 데이터' : input ? '사용자 데이터' : '불러오는 중'}</span>
        <span>{input?.market.source === 'sample' ? '실제 시장 호가가 아닌 합성 데이터입니다.' : ''}</span>
        <span className={'connection ' + (connected || fallback ? 'online' : '')}>{connected ? 'WebSocket 연결됨' : fallback ? 'HTTP 자동 갱신' : 'WebSocket 연결 중'}</span>
        <button className="secondary small" onClick={toggleStream} disabled={(!connected && !fallback) || !snapshot}>
          {snapshot?.streaming ? '샘플 스트리밍 중지' : '샘플 스트리밍 시작'}
        </button>
        {result && <span className="run-info">
          {result.discount_curve} 할인 · {result.paths.toLocaleString()} 경로 · {result.measure} · {Math.round(result.elapsed_ms)} ms
        </span>}
      </div>
      {error && <div className="notice error" role="alert"><span>{error}</span><button className="secondary small" onClick={() => setError('')}>닫기</button></div>}
      {result?.warnings?.map((w: string, i: number) => <div className="notice warning" key={i}>{w}</div>)}

      {!props ? <div className="panel empty">C++ 코어에서 포트폴리오를 계산하고 있습니다…</div> : <>
        {page === 'blotter' && <Blotter {...props} />}
        {page === 'rates' && <KeyRates {...props} />}
        {page === 'pv01' && <Pv01 input={props.input} result={props.result} />}
        {page === 'volatility' && <Volatility {...props} />}
        {page === 'scenarios' && <Scenarios {...props} />}
        {page === 'cashflows' && <Cashflows input={props.input} result={props.result} selected={selected} select={setSelected} />}
        <div hidden={page !== 'market'}>
          <Market input={props.input} result={props.result} apply={apply} busy={busy} />
        </div>
      </>}
      <footer>초기 검증용 시스템입니다. 실제 거래 또는 공식 평가에 사용하기 전에 모델 검증과 시장 규약 확인이 필요합니다.</footer>
    </main>
    {dialog && input && <TradeDialog input={input} products={products} id={dialog.id} busy={busy}
      close={() => setDialog(null)}
      save={async (trade, original) => {
        const next = clone(input);
        if (original === null) next.trades.push(trade);
        else next.trades = next.trades.map(t => t.id === original ? trade : t);
        setBusy(true);
        try {
          const s = await api<Snapshot>('/configuration', 'PUT', next);
          accept(s);
          setSelected(trade.id);
          setDialog(null);
          setError('');
        } finally {
          setBusy(false);
        }
      }} />}
  </div>;
}
