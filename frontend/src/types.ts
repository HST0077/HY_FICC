// The pricing API returns numeric arrays and nested records defined by the C++ engine.
// eslint-disable-next-line @typescript-eslint/no-explicit-any
export type Data = Record<string, any>;

export interface Trade {
  id: string;
  name: string;
  type: string;
  rating: string;
  projection?: string;
  book?: string;
  engine?: string;
  currency?: string;
  cms_tenor?: number;
  notional: number;
  direction: number;
  maturity: number;
  expiry: number;
  fixed: number;
  spread: number;
  foreign_spread: number;
  lower: number;
  upper: number;
  option: string;
  fx_initial: number;
  enabled: boolean;
  [key: string]: any;
}

export interface Input {
  market: Data;
  trades: Trade[];
  settings: Data;
}

export interface Snapshot {
  hosted?: boolean;
  revision: number;
  source: string;
  timestamp: string;
  input: Input;
  result: Data;
  streaming: boolean;
}

export interface Product {
  type: string;
  label: string;
  directions: string[];
}

export type HedgeMap = Record<string, number>; // signed KRW notional

export const clone = <T,>(v: T): T => structuredClone(v);

export function num(v: number | null | undefined, digits = 1): string {
  if (v === null || v === undefined || !Number.isFinite(v)) return '—';
  const rounded = Math.abs(v) < 0.5 * 10 ** -digits ? 0 : v;
  return rounded.toLocaleString('ko-KR', {
    minimumFractionDigits: digits,
    maximumFractionDigits: digits,
  });
}
export const mil = (v: number | null | undefined, digits = 2) =>
  v === null || v === undefined ? '—' : num(v / 1e6, digits);
export const pct = (v: number | null | undefined, digits = 2) =>
  v === null || v === undefined ? '—' : num(v * 100, digits) + '%';

export function tenor(t: number): string {
  if (Math.abs(t - 1 / 12) < 1e-6) return '1M';
  if (t < 1) return `${Math.round(t * 12)}M`;
  return `${Number(t.toFixed(2))}Y`;
}

export const sum = (values: number[]) => values.reduce((a, b) => a + b, 0);

export async function api<T = any>(path: string, method = 'GET', body?: unknown): Promise<T> {
  const response = await fetch('/api/hedging' + path, {
    method,
    headers: body === undefined ? undefined : { 'Content-Type': 'application/json' },
    body: body === undefined ? undefined : JSON.stringify(body),
  });
  let data: any;
  try {
    data = await response.json();
  } catch {
    throw new Error(`서버 응답을 읽을 수 없습니다 (${response.status}).`);
  }
  if (!response.ok) {
    const detail = data?.detail;
    throw new Error(typeof detail === 'string' ? detail : JSON.stringify(detail ?? data));
  }
  return data as T;
}

export function hedgeUnits(result: Data, hedges: HedgeMap): number[] {
  return (result.hedges as Data[]).map(h => (hedges[h.id] ?? 0) / h.unit_notional);
}

export function hedgeContribution(result: Data, hedges: HedgeMap, field: string): number {
  const units = hedgeUnits(result, hedges);
  return sum((result.hedges as Data[]).map((h, i) => units[i] * h[field]));
}

export function recommended(result: Data): HedgeMap {
  return Object.fromEntries((result.hedges as Data[]).map(h => [h.id, h.notional]));
}

export function scenarioValues(result: Data, hedges: HedgeMap, tradeId = ''): Data[] {
  const units = hedgeUnits(result, hedges);
  const index = tradeId ? (result.trades as Data[]).findIndex(t => t.id === tradeId) : -1;
  return (result.stress as Data[]).map(s => {
    if (!s.available) return { ...s, portfolio: null, residual: null };
    if (tradeId) {
      const v = index >= 0 ? s.trades[index] : 0;
      return { ...s, portfolio: v, residual: v };
    }
    const hedge = sum((s.hedge_units as number[]).map((v, i) => v * units[i]));
    return { ...s, portfolio: s.before as number, residual: (s.before as number) + hedge };
  });
}
