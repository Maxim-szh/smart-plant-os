'use strict';
/* Serial script loading fits the Hub's TLS connection budget. Retry only failed GETs. */
(()=>{
 // Programmatic focus after a tap (including #view) can inherit :focus-visible.
 // Keep focus for assistive technology and restore the ring on keyboard use.
 const modality=value=>{document.documentElement.dataset.input=value;};
 document.addEventListener('pointerdown',()=>modality('pointer'),true);
 document.addEventListener('keydown',e=>{if(!e.metaKey&&!e.ctrlKey&&!e.altKey)modality('keyboard');},true);
 const standalone=matchMedia('(display-mode: standalone)');
 const syncDisplayMode=()=>document.documentElement.classList.toggle('pwa-standalone',standalone.matches||navigator.standalone===true);
 syncDisplayMode();standalone.addEventListener('change',syncDisplayMode);
 const setup=document.currentScript?.dataset.app==='setup';
 const modules=setup?[['api.js','SPApi'],['care.js','SPDrafts'],['updates.js','SmartPlantUpdates'],['network.js','SPWifi'],['setup.js',null]]:[
  ['api.js','SPApi'],['care.js','SPDrafts'],['plant-data.js','SPPlantData'],['plants.js','SPPlants'],['views.js','SPViews'],['network.js','SPWifi'],['system.js','SmartPlantSystem'],['updates.js','SmartPlantUpdates'],['garden.js','SPGarden'],['home.js','SPHome'],['pairing.js','SmartPlantConnect'],['app.js','SmartPlantApp']
 ];
 // These dialogs are opened by the user. Keep their scripts off the garden startup path.
 if(!setup){
  for(const name of ['SmartPlantUpdates','SmartPlantConnect']){
   const index=modules.findIndex(([,exported])=>exported===name);
   const [file]=modules.splice(index,1)[0];
   let pending;
   const proxy={open:async(...args)=>{
    if(pending)return pending;
    pending=(async()=>{
     await load(file,name);
     if(window[name]===proxy)throw Error('Раздел не загрузился');
     return window[name].open(...args);
    })().catch(()=>{window.alert('Не удалось открыть раздел. Попробуйте ещё раз.');}).finally(()=>{pending=null;});
    return pending;
   }};
   window[name]=proxy;
  }
 }
 function load(file,exported){return new Promise((resolve,reject)=>{
  const script=document.createElement('script');script.src='/'+file;script.async=false;
  const timer=setTimeout(()=>finish(new Error('Загрузка приложения заняла слишком много времени.')),10000);
  const runtimeError=e=>{if(e.filename===script.src)finish(new Error('Не удалось запустить приложение.'));};
  function finish(error,retry=false){clearTimeout(timer);window.removeEventListener('error',runtimeError);script.onload=script.onerror=null;script.remove();if(error){error.retry=retry;reject(error);}else resolve();}
  script.onload=()=>finish(exported&&!window[exported]?new Error('Не удалось подготовить приложение.'):null);
  script.onerror=()=>finish(new Error('Соединение с контроллером прервалось.'),true);
  window.addEventListener('error',runtimeError);document.head.append(script);
 });}
 function failed(){
  const host=document.querySelector('#view')||document.querySelector('main');if(!host)return;
  const section=document.createElement('section');section.className='empty';section.setAttribute('role','alert');
  const title=document.createElement('h1');title.className='disp';title.textContent='Не удалось открыть приложение';
  const help=document.createElement('p');help.className='note';help.textContent='Часть приложения не загрузилась. Проверьте связь с главным контроллером и повторите загрузку.';
  const button=document.createElement('button');button.className='btn pri';button.textContent='Повторить загрузку';button.onclick=()=>location.reload();section.append(title,help,button);host.replaceChildren(section);
 }
 (async()=>{for(const [file,exported]of modules){
  const note=document.querySelector('.app-loading .note');if(note)note.textContent='Подготавливаем приложение…';
  try{await load(file,exported);}catch(e){if(!e.retry)throw e;await new Promise(resolve=>setTimeout(resolve,200));await load(file,exported);}
 }})().catch(failed);
})();
