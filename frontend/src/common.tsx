import { ReactNode, useEffect, useMemo, useRef } from 'react';
import * as echarts from 'echarts';
import { AgGridReact } from 'ag-grid-react';
import {
  AllCommunityModule, ColDef, ModuleRegistry, themeQuartz,
} from 'ag-grid-community';
import { Data, num } from './types';

ModuleRegistry.registerModules([AllCommunityModule]);

const theme = themeQuartz.withParams({
  fontFamily: 'Inter, "Noto Sans KR", "WenQuanYi Micro Hei", sans-serif',
  fontSize: 12,
  headerHeight: 38,
  rowHeight: 38,
  accentColor: '#1764d8',
  borderColor: '#e5eaf0',
  headerBackgroundColor: '#f6f8fb',
  wrapperBorderRadius: 6,
});

export const colors = [
  '#1764d8', '#e07a24', '#0f9d8a', '#8b5cf6', '#d64550',
  '#0891b2', '#a16207', '#db2777', '#4d7c0f', '#475569',
  '#6366f1', '#c2410c', '#0e7490', '#9333ea', '#65a30d',
];

export function Chart({
  option, height = 320, onClick, label,
}: {
  option: Data;
  height?: number;
  onClick?: (params: any) => void;
  label: string;
}) {
  const ref = useRef<HTMLDivElement>(null);
  const chart = useRef<echarts.ECharts | null>(null);
  const click = useRef(onClick);
  click.current = onClick;

  useEffect(() => {
    if (!ref.current) return;
    const instance = echarts.init(ref.current);
    chart.current = instance;
    instance.on('click', p => click.current?.(p));
    const observer = new ResizeObserver(() => instance.resize());
    observer.observe(ref.current);
    return () => {
      observer.disconnect();
      instance.dispose();
      chart.current = null;
    };
  }, []);

  useEffect(() => {
    chart.current?.setOption({
      color: colors,
      animation: false,
      textStyle: { fontFamily: 'Inter, "Noto Sans KR", "WenQuanYi Micro Hei", sans-serif' },
      ...option,
    }, { notMerge: true });
  }, [option]);

  return <div ref={ref} className="chart" style={{ height }} role="img" aria-label={label} />;
}

export function Grid({
  rows, columns, onRow, height, label,
}: {
  rows: Data[];
  columns: ColDef[];
  onRow?: (row: Data) => void;
  height?: number;
  label: string;
}) {
  const defaults = useMemo<ColDef>(() => ({
    sortable: true,
    resizable: true,
    filter: true,
    minWidth: 85,
    suppressHeaderMenuButton: false,
  }), []);
  return (
    <div className="grid" aria-label={label} style={height ? { height } : undefined}>
      <AgGridReact
        theme={theme}
        rowData={rows}
        columnDefs={columns}
        defaultColDef={defaults}
        domLayout={height ? 'normal' : 'autoHeight'}
        getRowId={p => String(p.data._key)}
        resetRowDataOnUpdate
        onRowClicked={e => { if (e.data) onRow?.(e.data); }}
        getRowStyle={p => p.data?._group ? { background: '#edf3fc', fontWeight: 700 } : undefined}
        overlayNoRowsTemplate="표시할 데이터가 없습니다."
        pagination={rows.length > 40}
        paginationPageSize={40}
      />
    </div>
  );
}

export function moneyCol(field: string, headerName: string, scale = 1e6, width = 112): ColDef {
  return {
    field,
    headerName,
    width,
    type: 'numericColumn',
    filter: 'agNumberColumnFilter',
    valueFormatter: p => typeof p.value === 'number' ? num(p.value / scale, 2) : '',
    cellClassRules: {
      negative: p => typeof p.value === 'number' && p.value < -0.005,
    },
  };
}

export function Panel({
  title, children, actions, note, className = '',
}: {
  title: string;
  children: ReactNode;
  actions?: ReactNode;
  note?: ReactNode;
  className?: string;
}) {
  return (
    <section className={'panel ' + className}>
      <div className="panel-head">
        <h2>{title}</h2>
        {actions && <div className="panel-actions">{actions}</div>}
      </div>
      {children}
      {note && <p className="note">{note}</p>}
    </section>
  );
}

export function Metric({ label, value, unit, detail }: {
  label: string; value: string; unit?: string; detail?: string;
}) {
  return (
    <div className="metric">
      <span>{label}</span>
      <strong>{value}<small>{unit}</small></strong>
      {detail && <em>{detail}</em>}
    </div>
  );
}

export function lineOption(
  x: (string | number)[],
  series: { name: string; data: (number | null)[]; type?: string; dashed?: boolean }[],
  unit = '',
): Data {
  return {
    tooltip: {
      trigger: 'axis',
      valueFormatter: (v: any) => typeof v === 'number' ? num(v, 2) + unit : '—',
    },
    legend: { type: 'scroll', bottom: 0 },
    grid: { left: 12, right: 20, top: 24, bottom: 44, containLabel: true },
    xAxis: { type: 'category', data: x, axisLabel: { hideOverlap: true } },
    yAxis: {
      type: 'value',
      scale: series.every(s => s.type !== 'bar'),
      axisLabel: { formatter: (v: number) => num(v, Math.abs(v) < 10 && v !== 0 ? 1 : 0) },
      splitLine: { lineStyle: { color: '#edf0f4' } },
    },
    series: series.map(s => ({
      name: s.name,
      type: s.type ?? 'line',
      data: s.data,
      showSymbol: x.length <= 15,
      symbolSize: 5,
      lineStyle: s.dashed ? { type: 'dashed' } : undefined,
    })),
  };
}
