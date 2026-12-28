import { FormEvent, useEffect, useRef, useState } from 'react';
import { NumberInput } from './Market';
import { Input, Product, Trade, api, clone, mil } from './types';

export default function TradeDialog({ input, products, id, close, save, busy }: {
  input: Input;
  products: Product[];
  id: string | null;
  close: () => void;
  save: (trade: Trade, original: string | null) => Promise<void>;
  busy: boolean;
}) {
  const ref = useRef<HTMLDialogElement>(null);
  const [trade, setTrade] = useState<Trade>(() => {
    const existing = input.trades.find(t => t.id === id);
    if (existing) return clone(existing);
    let n = 1;
    while (input.trades.some(t => t.id === `NEW-${String(n).padStart(3, '0')}`)) n++;
    const newId = `NEW-${String(n).padStart(3, '0')}`;
    return {
      id: newId, name: '신규 이자율스왑', type: 'IRS', rating: 'KTB', projection: 'KTB',
      book: '금리 트레이딩', engine: 'auto', currency: 'USD', cms_tenor: 5,
      notional: 1e10, direction: 1, maturity: 5, expiry: 1, fixed: .032,
      spread: 0, foreign_spread: 0, lower: .025, upper: .045, option: 'payer',
      fx_initial: input.market.fx_spot, enabled: true,
    };
  });
  const [error, setError] = useState('');
  const [preview, setPreview] = useState('');
  const [pricing, setPricing] = useState(false);

  useEffect(() => {
    const d = ref.current;
    if (d && !d.open) d.showModal();
  }, []);

  const set = (key: string, value: any) => {
    setTrade(t => {
      const next = { ...t, [key]: value };
      if (key === 'type' && value === 'FRA') next.maturity = next.expiry + .25;
      if (key === 'expiry' && t.type === 'FRA') next.maturity = value + .25;
      if (key === 'currency') next.fx_initial = value === 'EUR' ? (input.market.eur_fx_spot ?? 1500) : input.market.fx_spot;
      if (key === 'type' && value === 'OIS') next.projection = input.market.kofr_zeros ? 'KOFR' : 'KTB';
      return next;
    });
    setPreview('');
  };

  const product = products.find(p => p.type === trade.type) ?? products[0];
  const curves = [
    ...input.market.curves.map((c: any) => c.rating as string),
    ...(input.market.kofr_zeros ? ['KOFR'] : []),
    ...(input.market.cd_zeros ? ['CD'] : []),
  ];
  const t = trade.type;
  const hasExpiry = ['SWAPTION', 'BERMUDAN', 'CALLABLE_NOTE', 'FRA'].includes(t);
  const hasFx = t === 'CRS' || t === 'FX_FORWARD';

  const validate = () => {
    if (!trade.id.trim()) throw new Error('거래 ID를 입력하세요.');
    if (input.trades.some(x => x.id === trade.id && x.id !== id)) throw new Error('이미 사용 중인 거래 ID입니다.');
    for (const [k, v] of Object.entries(trade)) {
      if (typeof v === 'number' && !Number.isFinite(v)) throw new Error(`입력값을 확인하세요: ${k}`);
    }
  };

  const submit = async (e: FormEvent) => {
    e.preventDefault();
    setError('');
    try {
      validate();
      await save(trade, id);
    } catch (err) {
      setError(err instanceof Error ? err.message : String(err));
    }
  };

  const price = async () => {
    setError('');
    setPricing(true);
    try {
      validate();
      const r = await api('/price', 'POST', {
        market: input.market, trade: { ...trade, enabled: true },
        settings: { ...input.settings, risk: false },
      });
      setPreview(`평가액 ${mil(r.trade.pv)} 백만원 · ${r.trade.pricing_engine}`);
    } catch (err) {
      setError(err instanceof Error ? err.message : String(err));
    } finally {
      setPricing(false);
    }
  };

  const number = (key: string, label: string, scale = 1) =>
    <label key={key}>{label}<NumberInput label={label} value={trade[key] ?? 0} scale={scale} onChange={v => set(key, v)} /></label>;

  return <dialog ref={ref} onCancel={e => { e.preventDefault(); if (!busy) close(); }}>
    <form onSubmit={submit}>
      <div className="dialog-head">
        <h2>{id ? '거래 수정' : '거래 추가'}</h2>
        <button type="button" className="secondary" onClick={close} disabled={busy}>닫기</button>
      </div>
      <div className="form-grid">
        <label>거래 ID<input aria-label="거래 ID" value={trade.id} onChange={e => set('id', e.target.value)} required /></label>
        <label>거래명<input aria-label="거래명" value={trade.name} onChange={e => set('name', e.target.value)} /></label>
        <label>상품<select aria-label="상품" value={t} onChange={e => set('type', e.target.value)}>
          {products.map(p => <option key={p.type} value={p.type}>{p.label}</option>)}
        </select></label>
        <label>북<input aria-label="북" value={trade.book ?? '기본'} onChange={e => set('book', e.target.value)} required /></label>
        <label>신용등급<select aria-label="신용등급" value={trade.rating} onChange={e => set('rating', e.target.value)}>
          {input.market.curves.map((c: any) => <option key={c.rating}>{c.rating}</option>)}
        </select></label>
        <label>예측 커브<select aria-label="예측 커브" value={trade.projection || trade.rating}
          disabled={t === 'OIS' || t === 'BOND' || t === 'CALLABLE_NOTE'}
          onChange={e => set('projection', e.target.value)}>
          {curves.map(c => <option key={c}>{c}</option>)}
        </select></label>
        {number('notional', '명목금액 (억원)', 1e-8)}
        <label>거래 방향<select aria-label="거래 방향" value={trade.direction} onChange={e => set('direction', Number(e.target.value))}>
          <option value={1}>{product.directions[0]}</option>
          <option value={-1}>{product.directions[1]}</option>
        </select></label>
        {hasExpiry && number('expiry', t === 'FRA' ? '시작 시점 (년)' : '최초 행사 시점 (년)')}
        {number('maturity', '최종 만기 (년)')}
        {t !== 'CRS' && t !== 'CAPPED_FLOATER' && number(
          'fixed', t === 'FX_FORWARD' ? '약정 환율' : ['CAP', 'FLOOR', 'SWAPTION', 'BERMUDAN'].includes(t) ? '행사가 (%)' : '고정금리 / 쿠폰 (%)',
          t === 'FX_FORWARD' ? 1 : 100,
        )}
        {['IRS', 'CRS', 'SWAPTION', 'BERMUDAN', 'CMS', 'CAPPED_FLOATER'].includes(t) && number('spread', '스프레드 (bp)', 10000)}
        {['SWAPTION', 'BERMUDAN'].includes(t) && <label>옵션 종류<select aria-label="옵션 종류" value={trade.option} onChange={e => set('option', e.target.value)}>
          <option value="payer">Payer</option><option value="receiver">Receiver</option>
        </select></label>}
        {['RANGE_ACCRUAL', 'CAPPED_FLOATER'].includes(t) && number('lower', '하단 금리 (%)', 100)}
        {['RANGE_ACCRUAL', 'CAPPED_FLOATER', 'AUTOCALL'].includes(t) && number('upper', t === 'AUTOCALL' ? '조기상환 기준 금리 (%)' : '상단 금리 (%)', 100)}
        {t === 'CMS' && number('cms_tenor', 'CMS 테너 (년)')}
        {hasFx && <>
          <label>외화<select aria-label="외화" value={trade.currency ?? 'USD'} onChange={e => set('currency', e.target.value)}>
            <option>USD</option><option>EUR</option>
          </select></label>
          {number('fx_initial', '계약 환율')}
        </>}
        {t === 'CRS' && number('foreign_spread', '외화 스프레드 (bp)', 10000)}
        <label>평가 엔진<select aria-label="평가 엔진" value={trade.engine ?? 'auto'} onChange={e => set('engine', e.target.value)}>
          <option value="auto">자동</option>
          <option value="mc">LMM 몬테카를로</option>
          <option value="analytic">해석적 평가</option>
          <option value="tree">Hull-White 트리</option>
        </select></label>
        <label className="check"><input type="checkbox" checked={trade.enabled} onChange={e => set('enabled', e.target.checked)} />포트폴리오 계산에 포함</label>
      </div>
      {preview && <div className="notice success" data-testid="price-preview">{preview}</div>}
      {error && <div className="notice error" role="alert">{error}</div>}
      <div className="dialog-actions">
        <button type="button" className="secondary" onClick={price} disabled={busy || pricing}>{pricing ? '평가 중…' : '단일 거래 평가'}</button>
        <button type="submit" disabled={busy || pricing}>{busy ? '계산 중…' : '저장 후 계산'}</button>
      </div>
    </form>
  </dialog>;
}
