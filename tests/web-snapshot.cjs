'use strict';
const {chromium}=require('playwright'),assert=require('node:assert/strict');
const {createPreview}=require('./helpers/home-server.cjs');

(async()=>{
 const preview=createPreview(),url=await preview.listen(),calls=[],errors=[];
 const plants=preview.state.plants,example=require('../spec/v1/examples/registry-garden.json').nodes[0].garden;
 for(let i=4;i<=10;i++){
  const suffix=i.toString(16).padStart(12,'0');
  plants.push({...plants[0],name:'Растение '+i,device_id:'spo-'+suffix,plant_id:'01020304-0506-4008-800a-'+suffix});
 }
 let browser,mode='online';
 try{
  browser=await chromium.launch();
  const page=await browser.newPage({viewport:{width:390,height:844},hasTouch:true});
  page.on('pageerror',e=>errors.push(e.message));
  await page.route('**/api/v1/**',async route=>{
   const {pathname,search}=new URL(route.request().url());
   calls.push(pathname.slice(7)+search);
   if(pathname!=='/api/v1/nodes'||search!=='?view=garden')return route.continue();
   if(mode==='legacy')return route.fulfill({status:404,json:{error:{code:'not_found'}}});
   if(mode==='lost')return route.abort();
   const online=mode!=='offline';
   const nodes=plants.map(p=>({device_id:p.device_id,plant_id:p.plant_id,room:p.room,display_name:p.name,
    online,last_seen_at:null,garden:mode==='online'?example:{...example,soil:{...example.soil,quality:'stale',
     soil_index_pct:null,last_index_pct:52}}}));
   return route.fulfill({json:{schema_version:1,nodes}});
  });
  const ready=page.waitForResponse(r=>r.url().includes('/api/v1/reminders'));
  await page.goto(url);await ready;
  await page.waitForFunction(()=>document.querySelectorAll('.home-plant').length===10);
  const card=page.locator('.plant-open').first();
  assert.match(await card.innerText(),/52%/);
  assert.deepEqual(calls.map(x=>x.startsWith('/reminders?')?'/reminders':x).sort(),
   ['/nodes?view=garden','/plants','/reminders','/time']);
  const refresh=async()=>{calls.length=0;await page.evaluate(()=>SmartPlantApp.refresh(true));};
  await page.locator('#room-filter').focus();
  for(mode of ['stale','offline','lost','online']){
   await refresh();
   assert.deepEqual(calls,['/nodes?view=garden']);
   assert.equal(await page.evaluate(()=>document.activeElement.id),'room-filter');
   assert.equal((await card.innerText()).includes('последнее значение'),mode!=='online');
   if(mode==='stale')assert.match(await card.innerText(),/Данные устарели/);
   assert.match(await card.getAttribute('aria-label'),mode==='lost'?/Связь не проверена/:mode==='offline'?/Нет связи/:/На связи/);
  }
  const detail=page.waitForResponse(r=>r.url().endsWith('/state'));
  await card.tap();await detail;
  await page.evaluate(()=>SmartPlantApp.refresh(true));
  assert.equal(new Set(calls.filter(s=>s.endsWith('/state'))).size,1);
  await page.locator('#tabbar [data-view=garden]').tap();
  mode='legacy';await refresh();
  assert.deepEqual(calls.slice(0,2),['/nodes?view=garden','/nodes']);
  assert.equal(calls.filter(s=>s.endsWith('/state')).length,10);
  await refresh();
  assert(!calls.includes('/nodes?view=garden'));
  assert.deepEqual(errors,[]);
  console.log('PASS: 10 sensors, 4 initial API calls, 1 background call, offline/reconnect, detail, legacy Hub');
 }finally{if(browser)await browser.close();await preview.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
