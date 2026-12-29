"""End-to-end browser test. Resets the monitored portfolio to sample data."""
import json, os, re, tempfile, urllib.request
from playwright.sync_api import sync_playwright, expect

BASE=os.environ.get('FICC_URL','http://127.0.0.1:8765')
OUT=os.environ.get('FICC_SCREENSHOTS',tempfile.gettempdir())
def state():
 return json.load(urllib.request.urlopen(BASE+'/api/hedging/configuration'))

with sync_playwright() as p:
 b=p.chromium.launch(**({'executable_path':os.environ['CHROME_PATH']} if os.environ.get('CHROME_PATH') else {}))
 page=b.new_page(viewport={'width':1440,'height':1000},accept_downloads=True)
 errors=[]
 page.on('pageerror',lambda e: errors.append(str(e)))
 page.on('dialog',lambda d:d.accept())
 page.goto(BASE+'/hedging#blotter')
 page.wait_for_selector('.metrics')

 def nav(name):
  page.locator(f'nav a[href="#{name}"]').click()
  page.wait_for_timeout(250)

 def action(fn):
  with page.expect_response(lambda r:'/api/hedging/configuration' in r.url and r.request.method=='PUT',timeout=60000) as resp:
   fn()
  r=resp.value
  page.wait_for_timeout(300)
  return r

 action(lambda:page.get_by_role('button',name='샘플 초기화').click())
 summary=page.get_by_test_id('filtered-summary')
 page.get_by_label('북 필터').select_option('통화 트레이딩')
 expect(summary).to_contain_text('조회 2건')
 page.get_by_label('북 필터').select_option('')
 page.get_by_label('상품 필터').select_option('SWAPTION')
 expect(summary).to_contain_text('조회 2건')
 page.get_by_label('상품 필터').select_option('')
 page.get_by_label('그룹 기준').select_option('type')
 expect(page.locator('.grid')).to_contain_text('SWAPTION (2)')
 first=page.locator('.grid [role=row][row-index="0"]').inner_text()
 assert '그룹 합계' in first, first
 page.get_by_label('그룹 기준').select_option('')
 page.get_by_label('거래 검색').fill('no-such-trade')
 expect(summary).to_contain_text('조회 0건')
 page.get_by_label('거래 검색').fill('')
 print('filters ok')

 # Add trade and preview
 page.get_by_role('button',name='거래 추가').click()
 dlg=page.locator('dialog')
 dlg.get_by_label('거래명').fill('브라우저 테스트 채권')
 dlg.get_by_label('상품').select_option('BOND')
 dlg.get_by_label('신용등급').select_option('BBB')
 dlg.get_by_role('button',name='단일 거래 평가').click()
 expect(dlg.get_by_test_id('price-preview')).to_contain_text('평가액')
 assert action(lambda:dlg.get_by_role('button',name='저장 후 계산').click()).status==200
 expect(dlg).to_have_count(0)
 expect(summary).to_contain_text('조회 18건')
 assert any(t['id']=='NEW-001' for t in state()['input']['trades'])

 nav('cashflows')
 page.get_by_label('현금흐름 거래').select_option('NEW-001')
 expect(page.get_by_text('현금흐름 상세 · NEW-001')).to_be_visible()
 nav('blotter')
 page.get_by_role('button',name='수정',exact=True).click()
 dlg.get_by_label('명목금액 (억원)').fill('200')
 assert action(lambda:dlg.get_by_role('button',name='저장 후 계산').click()).status==200
 assert next(t for t in state()['input']['trades'] if t['id']=='NEW-001')['notional']==2e10

 # invalid trade
 page.get_by_role('button',name='수정',exact=True).click()
 dlg.get_by_label('최종 만기 (년)').fill('0.3')
 r=action(lambda:dlg.get_by_role('button',name='저장 후 계산').click())
 assert r.status==422, r.status
 expect(dlg.get_by_role('alert')).to_be_visible()
 dlg.get_by_role('button',name='닫기').click()

 action(lambda:page.get_by_role('button',name='계산에서 제외').click())
 expect(summary).to_contain_text('활성 17건')
 action(lambda:page.get_by_role('button',name='계산에 포함').click())
 expect(summary).to_contain_text('활성 18건')
 action(lambda:page.get_by_role('button',name='삭제',exact=True).click())
 expect(summary).to_contain_text('조회 17건')
 print('trade crud ok')

 # hedges
 nav('rates')
 page.get_by_label('5Y IRS 헤지 명목금액').fill('-100')
 table=page.locator('section').filter(has=page.get_by_role('heading',name='구간별 금리 민감도 (Key Rate DV01)')).locator('table')
 before=table.locator('tbody tr').nth(0).inner_text()
 after=table.locator('tbody tr').nth(1).inner_text()
 assert before!=after
 page.get_by_role('button',name='추천 헤지 적용').click()
 assert float(page.get_by_label('5Y IRS 헤지 명목금액').input_value())!=0
 s=state()['result']
 nav('scenarios')
 scenario=page.locator('section').filter(has=page.get_by_role('heading',name='시나리오별 손익 및 컨벡서티'))
 row=scenario.locator('tbody tr').first.locator('td').all_inner_texts()
 expected=next(x for x in s['stress'] if x['shock_bp']==-200)['after']/1e6
 assert abs(float(row[-1].replace(',',''))-expected)<.02,(row,expected)
 page.get_by_label('시나리오 분석 대상').select_option('SWP-001')
 expect(page.get_by_role('heading',name='계약상 페이오프 · SWP-001')).to_be_visible()
 nav('rates')
 assert float(page.get_by_label('5Y IRS 헤지 명목금액').input_value())!=0
 page.get_by_role('button',name='헤지 초기화').click()
 assert float(page.get_by_label('5Y IRS 헤지 명목금액').input_value())==0
 print('hedges ok')

 nav('rates')
 rates_dv01=page.locator('.metric').filter(has_text='포트폴리오 DV01').locator('strong').inner_text()
 page.get_by_label('표시 테너').select_option('all')
 key_row=page.locator('section').filter(has=page.get_by_role('heading',name='구간별 금리 민감도 (Key Rate DV01)')).locator('tbody tr').filter(has_text='헤지 전')
 key_sum=sum(float(v.replace(',','')) for v in key_row.locator('td').all_inner_texts())
 nav('pv01')
 table=page.get_by_test_id('pv01-table')
 expect(table).to_be_visible()
 expect(page.get_by_text('단위: 백만원 / 1bp')).to_be_visible()
 for rating in ['KTB','AAA','AA+','AA','AA-','A+','A','A-','BBB+','BBB','BBB-','BB+','BB','KOFR','CD']:
  expect(table.locator('tbody th').filter(has_text=re.compile(r'^'+re.escape(rating)+r'$'))).to_have_count(1)
 s=state()['result']
 displayed=float(page.get_by_test_id('pv01-total').inner_text().replace(',',''))
 pv01_dv01=page.locator('.metric').filter(has_text='포트폴리오 DV01').locator('strong').inner_text()
 pv01_key=float(page.locator('.metric').filter(has_text='구간별 DV01 합계').locator('strong').inner_text().replace(',','').replace('백만원',''))
 assert pv01_dv01==rates_dv01
 assert abs(displayed - s['pv01']['total']/1e6)<.02
 assert abs(pv01_key - key_sum)<.05
 assert abs(s['pv01']['total'] - s['summary']['delta'])/max(abs(s['summary']['delta']),1)<.02
 assert abs(s['pv01']['total'] - sum(k['before'] for k in s['key_rates']))/max(abs(s['pv01']['total']),1)<.002
 before=table.locator('tbody tr').filter(has_text=re.compile(r'^AA\+')).first.inner_text()
 page.screenshot(path=os.path.join(OUT,'pv01.png'), full_page=True)
 print('pv01 table ok', displayed, key_sum)

 nav('blotter')
 page.get_by_label('거래 검색').fill('BND-001')
 page.locator('.grid [role=row]').filter(has_text='BND-001').first.click()
 assert action(lambda:page.get_by_role('button',name='계산에서 제외').click()).status==200
 nav('pv01')
 after=page.get_by_test_id('pv01-table').locator('tbody tr').filter(has_text=re.compile(r'^AA\+')).first.inner_text()
 assert before!=after
 excluded=state()['result']
 assert abs(excluded['pv01']['total']-excluded['summary']['delta'])/max(abs(excluded['summary']['delta']),1)<.02
 assert action(lambda:page.get_by_role('button',name='샘플 초기화').click()).status==200
 nav('blotter')
 page.get_by_label('거래 검색').fill('')
 nav('pv01')
 market_before=page.get_by_test_id('pv01-table').locator('tbody tr').filter(has_text=re.compile(r'^KTB')).first.inner_text()
 print('pv01 updates ok')

 nav('volatility')
 page.get_by_label('변동성 표시 방식').select_option('normal')
 page.get_by_label('Vega 대상').select_option('SWP-001')
 page.get_by_label('스마일 구간').select_option('3')
 page.wait_for_timeout(300)

 # market edit
 nav('market')
 old=state()['input']['market']['curves'][0]['zeros'][6]
 field=page.get_by_label('KTB 5Y 금리')
 field.fill(str(round(old*100+.2,4)))
 nav('blotter'); nav('market')
 expect(page.get_by_text('적용하지 않은 시장데이터 변경이 있습니다.')).to_be_visible()
 assert action(lambda:page.get_by_role('button',name='적용 및 재계산').click()).status==200
 assert abs(state()['input']['market']['curves'][0]['zeros'][6]-(old+.002))<1e-8
 nav('pv01')
 market_after=page.get_by_test_id('pv01-table').locator('tbody tr').filter(has_text=re.compile(r'^KTB')).first.inner_text()
 assert market_before!=market_after
 after_market=state()['result']
 assert abs(after_market['pv01']['total']-after_market['summary']['delta'])/max(abs(after_market['summary']['delta']),1)<.02
 print('pv01 market update ok')

 nav('market')
 page.get_by_role('button',name='상관계수',exact=True).click()
 page.get_by_label('KTB AAA 상관계수').fill('-1')
 r=action(lambda:page.get_by_role('button',name='적용 및 재계산').click())
 assert r.status==422
 expect(page.get_by_role('alert').first).to_be_visible()
 page.get_by_role('button',name='변경 취소').click()

 page.get_by_role('button',name='평가 설정').click()
 page.get_by_label('LMM 측도').select_option('terminal')
 page.locator('label').filter(has_text='난수').filter(has=page.locator('select')).locator('select').select_option('sobol')
 page.get_by_label('평가 모드').select_option('hybrid')
 assert action(lambda:page.get_by_role('button',name='적용 및 재계산').click()).status==200
 assert state()['result']['measure']=='terminal'
 print('market ok')

 # export/import
 with page.expect_download() as dl:
  page.get_by_role('button',name='JSON 저장').click()
 dl.value.save_as(os.path.join(OUT,'export.json'))
 exported=json.load(open(os.path.join(OUT,'export.json')))
 exported['trades']=[]
 page.get_by_label('JSON 파일').set_input_files({'name':'empty.json','mimeType':'application/json','buffer':json.dumps(exported).encode()})
 page.wait_for_timeout(1500)
 assert state()['result']['summary']['count']==0
 for name in ['blotter','rates','pv01','volatility','scenarios','cashflows','market']:
  nav(name)
  page.wait_for_timeout(150)
 print('empty ok')

 page.get_by_label('JSON 파일').set_input_files({'name':'bad.json','mimeType':'application/json','buffer':b'bad'})
 expect(page.get_by_role('alert').first).to_be_visible()
 action(lambda:page.get_by_role('button',name='샘플 초기화').click())

 # streaming across two tabs
 other=b.new_page()
 other.goto(BASE+'/hedging')
 other.wait_for_selector('.metrics')
 rev=state()['revision']
 page.get_by_role('button',name='샘플 스트리밍 시작').click()
 expect(other.get_by_role('button',name='샘플 스트리밍 중지')).to_be_visible()
 page.wait_for_timeout(20000)
 assert state()['revision']>rev
 assert state()['source']=='demo'
 page.get_by_role('button',name='샘플 스트리밍 중지').click()
 expect(other.get_by_role('button',name='샘플 스트리밍 시작')).to_be_visible()
 other.close()
 action(lambda:page.get_by_role('button',name='샘플 초기화').click())
 print('stream ok')

 # mobile
 page.set_viewport_size({'width':390,'height':844})
 for name in ['blotter','rates','pv01','volatility','scenarios','cashflows','market']:
  nav(name)
  page.wait_for_timeout(400)
  widths=page.evaluate('() => [document.documentElement.scrollWidth, window.innerWidth]')
  print('mobile',name,widths)
  assert widths[0]<=widths[1]+1,(name,widths)
  if name in ['blotter','rates']:
   page.screenshot(path=os.path.join(OUT,f'mobile-{name}.png'),full_page=False)
 nav('blotter')
 page.get_by_role('button',name='거래 추가').click()
 page.screenshot(path=os.path.join(OUT,'mobile-dialog.png'))
 page.locator('dialog').get_by_role('button',name='닫기').click()

 page.set_viewport_size({'width':1440,'height':1000})
 page.goto(BASE+'/')
 assert page.locator('a[href="/hedging"]').count()>0
 print('errors',errors)
 assert not errors
 b.close()
