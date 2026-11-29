'use strict';
// Executes the shipped browser script against a minimal DOM and mocked HTTP transport.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const vm=require('node:vm');
const path=require('node:path');
const root=path.resolve(__dirname,'..');
const html=fs.readFileSync(path.join(root,'web/dashboard.html'),'utf8');
const script=html.match(/<script>([\s\S]*?)<\/script>/)[1];
let checks=0;
const plottedText=[];
const dashedLines=[];
const chartTraces=[];
function check(condition,message){assert.ok(condition,message);checks++;}
class Element {
  constructor(tag='div'){this.tag=tag;this.children=[];this.listeners={};this.textContent='';this.value='';this.disabled=false;this.elements={};this.dataset={};}
  append(...items){this.children.push(...items);for(const item of items){if(item.name)form.elements[item.name]=item;}}
  replaceChildren(...items){this.children=[...items];}
  addEventListener(name,fn){this.listeners[name]=fn;}
  click(){if(this.listeners.click)this.listeners.click({target:this});}
  getContext(){const id=this.tag;let points=[];return {clearRect(){},fillText(text){plottedText.push(text);},setLineDash(pattern){dashedLines.push(pattern);},beginPath(){points=[];},moveTo(x,y){points.push(['move',x,y]);},lineTo(x,y){points.push(['line',x,y]);},stroke(){chartTraces.push({id,color:this.strokeStyle,points:[...points]});}};}
}
const form=new Element('form');
const ids={settings:form};
for(const [,id] of html.matchAll(/\bid="([^"]+)"/g))if(!ids[id])ids[id]=new Element(id);
const document={forms:{settings:form},createElement:tag=>new Element(tag),getElementById:id=>ids[id]};
const config={version:1,name:'Desk plant',enabled:1,calibrated:0,dryRaw:0,wetRaw:0,low:0,target:0,noise:8,pulseMs:0,minPulseMs:0,maxPulseMs:0,observationMs:900000,soakMs:900000,extraWaitMs:900000,maxAgeMs:10000,maxPulses:3,maxEpisodeMs:0,coolTemp:15,highRh:80,conservativePulseMs:0,conservativeSoakMs:1800000};
let status={token:'0123456789abcdef',online:true,applied:true,armed:false,canArm:true,reason:'Ready',nodeResult:'Stopped',rawSoil:1854,moisture:1848,rawMoisture:1854,temperature:22,humidity:50,water:true,pump:false,pulses:1,usedMs:300,config,history:[[1000,1854,1848,22,50,0,300,1,null,null,1,1854,22.1,50.2],[6000,1850,1849,22,50,1,600,2,null,null,1,1850,22.2,50.1]]};
let failed=false,rejectPost=false,holdPost=false,heldSignal=null,csvBlob=null;
const requests=[];
async function fetch(url,options={}){
  requests.push({url,options});
  if(url==='/api/status'){
    if(failed)throw Error('network unavailable');
    return {ok:true,json:async()=>structuredClone(status)};
  }
  if(holdPost&&url!=='/api/stop'){
    heldSignal=options.signal;
    return new Promise((resolve,reject)=>options.signal.addEventListener('abort',()=>reject(Error('aborted')),{once:true}));
  }
  return {ok:!rejectPost,text:async()=>rejectPost?'Settings rejected.':url==='/api/stop'?'Stop requested.':'Settings saved.'};
}
class FormData {
  constructor(element){this.element=element;}
  *[Symbol.iterator](){for(const [key,input]of Object.entries(this.element.elements))yield[key,String(input.value)];}
}
const context=vm.createContext({document,fetch,FormData,URLSearchParams,AbortController,Blob,console,
  URL:{createObjectURL(blob){csvBlob=blob;return 'blob:test';},revokeObjectURL(){}},
  setInterval(){},setTimeout,clearTimeout});
function run(code){return vm.runInContext(code,context);}
const tick=()=>new Promise(resolve=>setImmediate(resolve));
(async()=>{
  vm.runInContext(script,context,{filename:'dashboard.js'});
  await tick();
  check(Object.keys(form.elements).length===19,'All configurable fields exist');
  check(form.elements.name.value==='Desk plant','Initial configuration populates the form');
  check(requests.every(r=>r.url==='/api/status'),'Loading the page never applies the demo or arms watering');
  check(ids.demo.disabled===false,'Explicit demo preset is available after live configuration loads');
  check(ids.status.children.length===24,'Status renders all twelve label and value pairs');
  check(html.indexOf('id="reservoir-summary"')<html.indexOf('class="topology"'),'Reservoir status appears above the hub and pot diagram');
  check(ids['reservoir-state'].textContent==='Water detected','Top indicator reports the water-level sensor');
  check(ids['reservoir-summary'].dataset.state==='present','Detected water uses the present state');
  status.water=false;await run('poll()');
  check(ids['reservoir-state'].textContent==='Water not detected','Missing water has a visible warning');
  check(ids['reservoir-state'].dataset.state==='absent','Missing water uses the warning state');
  check(ids['reservoir-note'].textContent.includes('Pump operation is blocked'),'Missing water explains the pump interlock');
  status.water=true;await run('poll()');
  check(ids.arm.disabled===false,'Arming is enabled only when server permits it');
  check(ids.stop.disabled===false,'Stop starts available');
  check(ids.status.children.some(x=>x.textContent==='1848'),'Measured moisture renders');
  check(plottedText.includes('Hub uptime (min)'),'Plot labels the actual time scale');
  check(ids['raw-reading'].textContent==='1854'&&ids['fir-reading'].textContent==='1848','Prominent readouts render measured values');
  check(ids['plot-note'].textContent.includes('ADC readings are shown directly'),'Unset thresholds do not block direct ADC curves');
  check(ids.connection.textContent==='Hub connected','Hub connection is separate from node status');
  check((html.match(/class="pot-icon"/g)||[]).length===4,'Overview draws four plant positions');
  check((html.match(/class="future-pot"/g)||[]).length===3,'Three future stations are placeholders');
  check((html.match(/class="empty-plot"/g)||[]).length===12,'Each future station has four empty graph placeholders');
  check(ids['active-count'].textContent==='1 active / 4 planned stations','Overview uses actual node online status');
  check(ids['temperature-reading'].textContent==='22'&&ids['humidity-reading'].textContent==='50','Shared air current values render');
  check(ids['dose-reading'].textContent==='300','Dosing chart reports reserved runtime');
  check(ids['temperature-reference'].textContent.includes('Optimal range: not set'),'Temperature optimum is not invented');
  check(ids['humidity-reference'].textContent.includes('Optimal range: not set'),'Humidity optimum is not invented');
  check(html.indexOf('id="administration"')>html.indexOf('id="humidity-plot"'),'Administrator controls follow user graphs');
  check(dashedLines.some(pattern=>pattern.length===2),'Threshold lines use a dashed style');
  const trace=(id,color)=>chartTraces.find(t=>t.id===id&&t.color===color&&t.points.length);
  const hasY=(t,y)=>t&&t.points.some(p=>Math.abs(p[2]-y)<0.00001);
  check(hasY(trace('plot','#367bb5'),236-218*(1854-1828)/46),'Raw soil curve plots actual ADC counts on an automatically padded axis');
  check(hasY(trace('plot','#17634d'),236-218*(1848-1828)/46),'FIR soil curve plots filtered ADC counts separately');
  check(ids['fir-reading'].textContent!=='0','1854 ADC is not clipped by discarded calibration endpoints');
  check(!html.includes('Raw index')&&!html.includes('<small>/ 100</small>'),'Soil chart has no relative-index labels');
  check(!form.elements.dryRaw&&!form.elements.wetRaw,'Dry/wet endpoint fields are removed');
  check(form.elements.calibrated.tag==='select'&&form.elements.calibrated.children.map(o=>o.value).join(',')==='0,2','Threshold setup uses a readable unset/set selector with the required values');
  status.soilFiltered=1848;status.moisture=null;status.temperature=null;status.humidity=null;await run('poll()');
  check(ids['fir-reading'].textContent==='1848','Soil FIR readout remains independent of air validity and legacy combined freshness');
  status.moisture=1848;status.temperature=22;status.humidity=50;delete status.soilFiltered;
  status.config.calibrated=2;status.config.low=1900;status.config.target=1800;
  for(const row of status.history){row[8]=1900;row[9]=1800;}await run('poll()');
  check(ids['moisture-reference'].textContent.includes('above 1900 ADC')&&ids['moisture-reference'].textContent.includes('at or below 1800 ADC'),'ADC threshold direction is explicit');
  check(chartTraces.some(t=>t.id==='plot'&&t.color==='#b48525'&&t.points.length),'Configured ADC start threshold is plotted');
  status.config.calibrated=0;status.config.low=status.config.target=0;for(const row of status.history){row[8]=row[9]=null;}await run('poll()');
  check(hasY(trace('dose-plot','#287c94'),236-218*.3),'Dose graph uses300ms reserved budget');
  check(hasY(trace('temperature-plot','#a36c3d'),236-218*(22.1-10)/25),'Temperature curve uses raw air temperature');
  check(hasY(trace('humidity-plot','#7aaab8'),236-218*.502),'Humidity curve uses raw RH');
  run("chart('plot',[[0,null,null,null,null,null,null,null,null,null,1,20],[1000,null,null,null,null,null,null,null,null,null,1,null],[2000,null,null,null,null,null,null,null,null,null,2,30]],[[11,'#gap-check',false]],0,100)");
  check(trace('plot','#gap-check').points.filter(p=>p[0]==='move').length===2,'Missing samples and settings changes break graph connections');

  status.reason='<img src=x onerror=alert(1)>';
  await run('poll()');
  check(ids.notice.textContent===status.reason,'Untrusted status renders as text');
  check(!('innerHTML'in ids.notice),'Status renderer does not use innerHTML');
  form.elements.name.value='Edited plant';
  form.elements.name.listeners.input();
  await run('poll()');
  check(form.elements.name.value==='Edited plant','Polling preserves unsaved edits');
  ids.reload.click();
  check(form.elements.name.value==='Desk plant','Reload restores applied form values');

  form.elements.name.value='Test pot';
  ids.settings.listeners.submit({preventDefault(){},target:form});
  await tick();await tick();
  const save=requests.find(r=>r.url==='/api/config');
  check(Boolean(save),'Saving posts to the configuration endpoint');
  check(save.options.method==='POST','State changes use POST');
  check(save.options.headers['X-Plant-Token']===status.token,'POST includes the per-boot token');
  check(save.options.body.get('name')==='Test pot','Pot name serializes correctly');
  check(save.options.body.get('observationMs')==='900000','Observation interval serializes in milliseconds');
  check([...save.options.body.keys()].length===19,'Every configuration field is serialized');
  check(Boolean(save.options.signal),'State-changing request has an abort signal');

  const beforeDemo=requests.length;
  await ids.demo.listeners.click();
  const demo=requests.slice(beforeDemo).find(r=>r.url==='/api/config');
  check(Boolean(demo),'Demo action uses the normal settings endpoint');
  check(demo.options.headers['X-Plant-Token']===status.token,'Demo save uses the live authorization token');
  const expectedDemo={name:'Peace lily',enabled:'1',calibrated:'0',noise:'8',low:'0',target:'0',pulseMs:'2000',minPulseMs:'500',maxPulseMs:'2000',maxPulses:'5',maxEpisodeMs:'10000',observationMs:'10000',soakMs:'60000',extraWaitMs:'60000',maxAgeMs:'10000',coolTemp:'15',highRh:'80',conservativePulseMs:'2000',conservativeSoakMs:'120000'};
  for(const [key,value] of Object.entries(expectedDemo))check(demo.options.body.get(key)===value,`Demo applies requested ${key}`);
  check([...demo.options.body.keys()].length===19,'Demo supplies all configuration fields');
  check(!requests.slice(beforeDemo).some(r=>r.url==='/api/arm'),'Applying the demo never arms watering');
  check(html.includes('Accelerated timing: 10 s observation, 60 s soak'),'Demo timing is visibly labelled');
  rejectPost=true;
  await ids.demo.listeners.click();
  check(form.elements.calibrated.value===0&&form.elements.low.value===0&&form.elements.target.value===0,'Rejected preset keeps thresholds unset for inspection');
  await run('poll()');
  check(form.elements.soakMs.value===60000,'Polling preserves the rejected preset as an unsaved edit');
  rejectPost=false;ids.reload.click();

  ids.csv.click();
  const csv=await csvBlob.text();
  check(csv.startsWith('hub_uptime_ms,soil_raw,soil_filtered_adc,temperature_c,humidity_percent,pump_on,reserved_runtime_ms,pulses,start_adc,target_adc,config_version,soil_raw_adc,raw_temperature_c,raw_humidity_percent\n'),'CSV declares units and columns');
  check(csv.includes('6000,1850,1849,22,50,1,600,2,,,1,1850,22.2,50.1'),'CSV includes raw and filtered readings, pump, thresholds and configuration');
  check(csv.trim().split('\n').every(row=>row.split(',').length===14),'Every CSV row matches all14 headers');
  status.online=false;await run('poll()');
  check(ids['reservoir-state'].textContent==='Unknown · node offline','Offline node never shows a stale water confirmation');
  check(ids['reservoir-summary'].dataset.state==='unknown','Offline sensor uses an unknown state');
  check(ids['raw-reading'].textContent==='Unavailable','Offline node does not present old ADC value as current');
  check(ids['active-count'].textContent==='0 active / 4 planned stations','Offline station is not counted active');
  check(ids['node-badge'].textContent==='Offline','Node state is separate from connected hub');
  check(ids['node-1'].dataset.state==='offline','Offline topology station uses inactive styling');
  check(ids['temperature-reading'].textContent==='22','Shared hub air remains available when node is offline');
  status.temperature=null;status.humidity=null;await run('poll()');
  check(ids['temperature-reading'].textContent==='Unavailable'&&ids['humidity-reading'].textContent==='Unavailable','Missing air measurements stay unavailable');
  status.temperature=22;status.humidity=50;
  status.online=true;
  status.pump=null;await run('poll()');
  check(ids.status.children.some(x=>x.textContent==='Unconfirmed'),'Unknown pump status stays unconfirmed');

  check(ids['manual-controls'].hidden===true,'Manual controls stay hidden in automatic mode');
  const beforeMode=requests.length;
  await ids['manual-mode'].listeners.click();
  const modeRequest=requests.slice(beforeMode).find(r=>r.url==='/api/mode');
  check(modeRequest.options.body.get('manual')==='1','Manual selection requests disarmed manual mode');
  status.manualMode=true;status.canManual=true;status.canArm=true;await run('poll()');
  check(ids['manual-controls'].hidden===false,'Confirmed manual mode reveals timed pump controls');
  check(ids.arm.disabled===true,'Manual mode disables automatic arming');
  ids['manual-duration'].value=2000;
  const beforeManual=requests.length;
  await ids['manual-run'].listeners.click();
  const manualRequest=requests.slice(beforeManual).find(r=>r.url==='/api/manual');
  check(manualRequest.options.body.get('pulseMs')==='2000','Manual run sends the requested duration in milliseconds');
  check(requests.slice(beforeManual).filter(r=>r.url==='/api/manual').length===1,'One click requests exactly one pulse');
  status.canManual=false;await run('poll()');
  const beforeBlockedManual=requests.length;await ids['manual-run'].listeners.click();
  check(requests.length===beforeBlockedManual,'Node interlocks prevent a manual request from the UI');
  status.manualMode=false;status.canManual=false;await run('poll()');
  holdPost=true;
  const pending=run("command('/api/arm','')");
  await tick();
  check(ids.arm.disabled===true&&ids.save.disabled===true,'Pending commands disable arming and settings');
  check(ids.demo.disabled===true,'Pending commands disable demo settings');
  check(ids['manual-run'].disabled&&ids['manual-mode'].disabled,'Pending commands disable manual controls');
  const beforeBusyDemo=requests.length;await ids.demo.listeners.click();
  check(requests.length===beforeBusyDemo,'Demo action cannot overlap a pending command');
  check(ids.stop.disabled===false,'Pending commands leave Stop available');
  const before=requests.length;
  const stopping=run("command('/api/stop','')");
  await stopping;await pending;
  check(heldSignal.aborted,'Stop aborts the prior browser request');
  check(requests.slice(before).some(r=>r.url==='/api/stop'),'Stop is posted while another command is pending');
  holdPost=false;
  failed=true;await run('poll()');
  check(ids['reservoir-state'].textContent==='Unknown · hub unavailable','Hub failure clears the top water-level result');
  check(ids.arm.disabled===true&&ids.save.disabled===true,'Connection failure disables arming and saving');
  check(ids.demo.disabled===true,'Connection failure disables demo settings');
  check(ids['manual-run'].disabled&&ids['manual-mode'].disabled,'Connection failure disables manual controls');
  const beforeOfflineDemo=requests.length;await ids.demo.listeners.click();
  check(requests.length===beforeOfflineDemo,'Offline demo click cannot issue a settings request');
  check(ids.connection.textContent==='Hub unavailable','Hub failure changes the connection indicator');
  check(ids['active-count'].textContent==='Station status unknown','Lost hub link makes station state unknown');
  check(ids['temperature-reading'].textContent==='Unavailable'&&ids['dose-reading'].textContent==='Unavailable','Failed polling clears all user current readings');
  check(ids['raw-reading'].textContent==='Unavailable'&&ids['fir-reading'].textContent==='Unavailable','Failed polling clears current readouts');
  check(ids.notice.textContent.includes('Hub connection unavailable'),'Connection failure is visible');
  check(ids.stop.disabled===false,'Connection failure keeps Stop available for retry');
  console.log(`PASS ${checks} dashboard checks`);
})().catch(error=>{console.error(error);process.exitCode=1;});
