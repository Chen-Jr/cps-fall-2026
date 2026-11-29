'use strict';
const assert=require('node:assert/strict');
const {EventEmitter}=require('node:events');
const fs=require('node:fs');
const path=require('node:path');
const vm=require('node:vm');
const createTransport=require('../web/mqtt-transport.js');
let checks=0,clock=1000,nextId=0;
const check=(value,message)=>{assert.ok(value,message);++checks;};
// Browser timer methods require their Window receiver. Node's native timers
// and the injected test clock do not enforce that requirement.
const browser=vm.createContext({});
vm.runInContext(`
  var timerCalls=[];
  function setTimeout(fn,ms){if(this!==globalThis)throw TypeError('Illegal invocation');timerCalls.push('set');return 1;}
  function clearTimeout(id){if(this!==globalThis)throw TypeError('Illegal invocation');timerCalls.push('clear');}
`,browser);
vm.runInContext(fs.readFileSync(path.join(__dirname,'../web/mqtt-transport.js'),'utf8'),browser);
vm.runInContext(`
  var handlers={};
  var client={on:function(name,fn){handlers[name]=fn;},end:function(){}};
  var transport=createPlantMqttTransport({connect:function(){return client;}},{randomId:function(){return 'test';}});
  transport.connect({host:'broker.example',port:8084,username:'test',password:'test'});
  handlers.close();
  transport.disconnect();
`,browser);
check(browser.timerCalls.includes('set')&&browser.timerCalls.filter(x=>x==='clear').length>=2,'Browser timer receivers survive connect, reconnect scheduling and disconnect');
const scheduled=new Map();
const timers={setTimeout(fn,ms){const id=++nextId;scheduled.set(id,{at:clock+ms,fn});return id;},clearTimeout(id){scheduled.delete(id);}};
function advance(ms){clock+=ms;for(const[id,t]of[...scheduled])if(t.at<=clock){scheduled.delete(id);t.fn();}}
class Client extends EventEmitter{
  constructor(url,options){super();this.url=url;this.options=options;this.connected=false;this.sent=[];this.ended=false;}
  subscribe(topics,opts,cb){this.topics=topics;cb();}
  publish(topic,payload,opts,cb){this.sent.push({topic,payload,opts});if(cb)cb();}
  end(){this.connected=false;this.ended=true;}
}
const clients=[];
const mqtt={connect(url,options){const c=new Client(url,options);clients.push(c);return c;}};
const transport=createTransport(mqtt,{now:()=>clock,randomId:()=>('a'+(++nextId).toString(16)).padEnd(32,'0'),timers});
const settings={host:'bb02f0a4.ala.us-east-1.emqxsl.com',port:8084,prefix:'plants/desk1',username:'test-user',password:'test-only'};
const snapshot=(uptime=1000,boot='aabbccdd',version=1)=>({bootId:boot,token:'1234567890abcdef1234567890abcdef',uptimeMs:uptime,config:{version,low:2000,target:1600},online:true,canArm:true,canManual:true,rawSoil:2184,soilFiltered:2180,temperature:23,humidity:40,pump:false,usedMs:0,pulses:0});
function status(c,data,retain=false){c.emit('message','plants/desk1/status',Buffer.from(JSON.stringify(data)),{retain});}
function connect(){transport.connect(settings);const c=clients.at(-1);c.connected=true;c.emit('connect');return c;}
const tick=()=>new Promise(resolve=>setImmediate(resolve));
(async()=>{
  let c=connect();
  check(c.url==='wss://'+settings.host+':8084/mqtt','TLS WebSockets endpoint');
  check(c.options.clean&&c.options.reconnectPeriod===0&&!c.options.queueQoSZero,'No persistent or automatic command replay');
  check(c.topics.includes('plants/desk1/ack'),'Acknowledgements subscribed');
  for(const value of ['null','[]','bad json'])c.emit('message','plants/desk1/ack',Buffer.from(value),{});
  check(!transport.isFresh(),'Malformed messages do not change live state');
  status(c,snapshot(),true);
  let data=await(await transport.fetch('/api/status')).json();
  check(!data.remoteFresh&&!data.token&&!data.canArm&&!data.canManual,'Retained data cannot enable controls');
  const blocked=assert.rejects(transport.fetch('/api/arm',{method:'POST'}),/fresh Hub/);advance(7000);await blocked;++checks;
  status(c,snapshot(2000));
  data=await(await transport.fetch('/api/status')).json();
  check(data.remoteFresh&&data.history[0][1]===2184,'Live data enables controls and raw ADC history');
  check(data.history[0][2]===2180&&data.history[0][10]===1,'History preserves FIR/config schema');
  const request=transport.fetch('/api/config',{method:'POST',body:new URLSearchParams({low:2000,target:1600})});await tick();
  const sent=c.sent.at(-1),command=JSON.parse(sent.payload);
  check(sent.topic==='plants/desk1/command'&&sent.opts.qos===1&&!sent.opts.retain,'Commands use non-retained QoS1');
  check(command.args.low==='2000'&&command.args.target==='1600'&&command.action==='config','Arguments are strings');
  check(command.bootId==='aabbccdd'&&command.version===1&&command.expiresAt===12000,'Command binds current Hub boot/version/expiry');
  let complete=false;request.then(()=>{complete=true;});
  c.emit('message','plants/desk1/ack',Buffer.from(JSON.stringify({id:'other',code:202,message:'Accepted'})),{});await tick();
  check(!complete,'Unknown acknowledgements ignored');
  c.emit('message','plants/desk1/ack',Buffer.from(JSON.stringify({id:command.id,code:202,message:'Accepted'})),{retain:true});await tick();
  check(!complete,'Retained acknowledgements ignored');
  c.emit('message','plants/desk1/ack',Buffer.from(JSON.stringify({id:command.id,code:202,message:'Accepted'})),{});
  check((await request).status===202,'Accepted acknowledgement returned separately from application state');
  status(c,snapshot(1,'ffffffff'),true);
  data=await(await transport.fetch('/api/status')).json();
  check(data.bootId==='aabbccdd','Retained status cannot replace live boot');
  advance(11000);
  await assert.rejects(transport.fetch('/api/status'),/stale/);++checks;
  const count=c.sent.length;
  const freshRequest=transport.fetch('/api/stop',{method:'POST'});await tick();
  check(c.sent.length===count,'Stale context is refreshed before sending even STOP');
  status(c,snapshot(4000));await tick();
  const stop=JSON.parse(c.sent.at(-1).payload);
  check(stop.action==='stop'&&stop.expiresAt===14000,'Fresh context used for pending STOP');
  c.emit('message','plants/desk1/ack',Buffer.from(JSON.stringify({id:stop.id,code:202,message:'Stop requested'})),{});await freshRequest;
  const pending=transport.fetch('/api/arm',{method:'POST'});await tick();
  const rejected=assert.rejects(pending,/connection lost/);c.connected=false;c.emit('close');await rejected;++checks;
  check(c.ended,'Disconnected MQTT client is destroyed');
  advance(3000);const replacement=clients.at(-1);check(replacement!==c&&replacement.sent.length===0,'Reconnect creates empty command state');
  replacement.connected=true;replacement.emit('connect');
  status(replacement,snapshot(6000));
  for(let n=0;n<300;++n)status(replacement,snapshot(7000+n));
  data=await(await transport.fetch('/api/status')).json();check(data.history.length===256,'History bounded');
  status(replacement,snapshot(1,'11223344',2));data=await(await transport.fetch('/api/status')).json();
  check(data.history.length===1&&data.bootId==='11223344','New boot resets history');
  status(replacement,{...snapshot(2,'11223344',2),online:false,pump:null});
  data=await(await transport.fetch('/api/status')).json();
  check(data.history.at(-1)[1]===null&&data.history.at(-1)[2]===null&&data.history.at(-1)[5]===null,'Unavailable node readings create plot gaps');
  replacement.emit('message','plants/desk1/availability',Buffer.from('offline'),{retain:false});
  data=await(await transport.fetch('/api/status')).json();check(!data.remoteFresh,'Offline Hub disables controls');
  transport.disconnect();
  await assert.rejects(transport.fetch('/api/arm',{method:'POST'}),/disconnected/);++checks;
  check(scheduled.size===0,'No command/reconnect timers survive explicit disconnect');
  assert.throws(()=>transport.connect({...settings,host:'https://bad.example'}),/hostname/);++checks;
  const local=fs.readFileSync(path.join(__dirname,'../web/dashboard.html'),'utf8');
  const remote=fs.readFileSync(path.join(__dirname,'../web/remote.html'),'utf8');
  const main=local.match(/<script>([\s\S]*?)<\/script>/)[1];
  check([...remote.matchAll(/<script>([\s\S]*?)<\/script>/g)].at(-1)[1]===main,'Local and remote share the exact dashboard application script');
  check(!/localStorage|sessionStorage/.test(remote+fs.readFileSync(path.join(__dirname,'../web/mqtt-transport.js'),'utf8')),'Credentials are not saved in browser storage');
  check(remote.includes('type="password"')&&remote.includes('mqtt-5.16.0.min.js'),'Password field and pinned MQTT client');
  console.log('PASS '+checks+' remote dashboard checks');
})().catch(error=>{console.error(error);process.exitCode=1;});
