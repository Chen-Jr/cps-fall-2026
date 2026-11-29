/* Browser transport for the plant dashboard. MQTT framing is supplied by MQTT.js. */
(function(root,factory){
  if(typeof module==='object'&&module.exports)module.exports=factory;
  else root.createPlantMqttTransport=factory;
})(typeof window!=='undefined'?window:this,function(mqtt,options){
  'use strict';
  options=options||{};
  const now=options.now||Date.now;
  const randomId=options.randomId||(()=>Array.from(crypto.getRandomValues(new Uint8Array(16)),b=>b.toString(16).padStart(2,'0')).join(''));
  const notify=options.onState||(()=>{});
  const timers=options.timers||{
    setTimeout:(...args)=>setTimeout(...args),
    clearTimeout:(...args)=>clearTimeout(...args)
  };
  let client=null,settings=null,reconnect=null,stopped=true,connected=false;
  let latest=null,receivedAt=0,live=false,available=false,history=[];
  const pending=new Map(),freshWaiters=new Set();
  function response(code,message){return {ok:code>=200&&code<300,status:code,text:async()=>message};}
  function fresh(maxAge=10000){return connected&&available&&live&&latest!==null&&now()-receivedAt<maxAge;}
  function rejectPending(message){for(const entry of pending.values())entry.finish(Error(message));for(const waiter of freshWaiters)waiter.finish(Error(message));}
  function offline(message){connected=false;available=false;live=false;rejectPending(message);notify(message);}
  function disconnect(){stopped=true;timers.clearTimeout(reconnect);reconnect=null;const old=client;client=null;offline('Disconnected');if(old)old.end(true);settings=null;latest=null;history=[];}
  function connect(config){
    disconnect();
    if(!/^[a-z0-9.-]+$/i.test(config.host)||!/^\d+$/.test(String(config.port))||Number(config.port)<1||Number(config.port)>65535)throw Error('Enter a broker hostname and valid port.');
    if(!config.username||!config.password)throw Error('Enter the MQTT username and password.');
    const prefix=String(config.prefix||'plants/desk1').replace(/\/+$/,'');
    if(!prefix||prefix.length>100||/[+#\s]/.test(prefix))throw Error('Enter a topic prefix without spaces or wildcards.');
    settings={...config,prefix};stopped=false;open();
  }
  function open(){
    if(stopped||!settings)return;
    // A fresh client on every connection discards old QoS1 commands rather than replaying them.
    const c=mqtt.connect('wss://'+settings.host+':'+settings.port+'/mqtt',{
      username:settings.username,password:settings.password,clientId:'plant_web_'+randomId(),
      protocolVersion:4,clean:true,reconnectPeriod:0,connectTimeout:10000,
      queueQoSZero:false,resubscribe:false,keepalive:30
    });
    client=c;notify('Connecting to cloud broker…');
    c.on('connect',()=>{if(client!==c)return;connected=true;live=false;available=false;
      c.subscribe([settings.prefix+'/status',settings.prefix+'/ack',settings.prefix+'/availability'],{qos:1},error=>{if(error&&client===c)offline('Subscription failed. Check MQTT permissions.');});
      notify('Connected · waiting for live Hub data');
    });
    c.on('message',(topic,payload,packet={})=>{
      if(client!==c||!settings)return;
      if(topic===settings.prefix+'/availability'){
        if(String(payload)==='offline')offline('Hub offline');
        // Connection remains active while the Hub is offline, allowing fresh data to restore status.
        if(client===c&&c.connected)connected=true;
        return;
      }
      if(payload.length>65536)return;
      let data;try{data=JSON.parse(String(payload));}catch{return;}
      if(!data||typeof data!=='object'||Array.isArray(data))return;
      if(topic===settings.prefix+'/ack'){
        const entry=pending.get(data.id);
        if(!packet.retain&&entry&&Number.isInteger(data.code)&&typeof data.message==='string')entry.finish(null,response(data.code,data.message));
        return;
      }
      if(topic!==settings.prefix+'/status'||!data||!/^[0-9a-f]{8}$/i.test(data.bootId)||!/^[0-9a-f]{32}$/i.test(data.token)||!Number.isFinite(data.uptimeMs)||data.uptimeMs<0||!data.config||!Number.isInteger(data.config.version))return;
      if(packet.retain&&live)return;
      const changed=!latest||latest.bootId!==data.bootId||latest.config.version!==data.config.version;
      if(!changed&&(data.uptimeMs-latest.uptimeMs|0)<0)return;
      if(changed||(latest&&data.uptimeMs<latest.uptimeMs))history=[];
      if(!latest||changed||data.uptimeMs!==latest.uptimeMs){
        history.push([data.uptimeMs,data.online?data.rawSoil:null,data.online?(data.soilFiltered??data.moisture):null,data.temperature,data.humidity,data.pump===null?null:data.pump?1:0,data.usedMs,data.pulses,data.config.low,data.config.target,data.config.version,data.online?data.rawSoil:null,data.rawTemperature,data.rawHumidity]);
        if(history.length>256)history.shift();
      }
      latest={...data,history:history.slice()};
      if(!packet.retain){receivedAt=now();live=true;available=true;connected=true;notify('Hub connected through cloud');
        for(const waiter of [...freshWaiters])waiter.finish(null);
      }else if(!live)notify('Saved reading · waiting for live Hub data');
    });
    c.on('error',()=>{if(client===c)notify('Cloud connection failed. Check credentials and internet access.');});
    c.on('close',()=>{
      if(client!==c)return;
      client=null;offline('Cloud connection lost');c.end(true);
      if(!stopped)reconnect=timers.setTimeout(open,3000);
    });
  }
  function waitForFresh(signal){
    if(fresh(5000))return Promise.resolve();
    if(!connected)return Promise.reject(Error('Cloud is disconnected.'));
    return new Promise((resolve,reject)=>{
      const waiter={finish(error){timers.clearTimeout(timer);freshWaiters.delete(waiter);if(signal)signal.removeEventListener('abort',abort);error?reject(error):resolve();}};
      const abort=()=>waiter.finish(Error('Command cancelled.'));
      const timer=timers.setTimeout(()=>waiter.finish(Error('Waiting for a fresh Hub reading. Try again.')),7000);
      freshWaiters.add(waiter);
      if(signal){if(signal.aborted)abort();else signal.addEventListener('abort',abort,{once:true});}
    });
  }
  async function fetch(path,request={}){
    if(path==='/api/status'){
      if(!latest)throw Error('Waiting for Hub data.');
      if(live&&!fresh())throw Error('Hub data is stale.');
      const ready=fresh();
      const data={...latest,history:history.slice(),remoteFresh:ready};
      if(!ready){data.canArm=false;data.canManual=false;data.token='';}
      return {ok:true,status:200,json:async()=>data};
    }
    const actions={'/api/config':'config','/api/arm':'arm','/api/stop':'stop','/api/mode':'mode','/api/manual':'manual'};
    if(request.method!=='POST'||!actions[path])throw Error('Unsupported remote operation.');
    await waitForFresh(request.signal);
    if(!fresh(5000)||!client||!client.connected)throw Error('Fresh Hub data is required.');
    const id=randomId(),args=Object.fromEntries(new URLSearchParams(request.body||''));
    const command={id,bootId:latest.bootId,token:latest.token,expiresAt:(latest.uptimeMs+10000)>>>0,version:latest.config.version,action:actions[path],args};
    return new Promise((resolve,reject)=>{
      const c=client;
      const entry={finish(error,value){timers.clearTimeout(timer);pending.delete(id);if(request.signal)request.signal.removeEventListener('abort',abort);error?reject(error):resolve(value);}};
      const abort=()=>entry.finish(Error('Command cancelled; its device result may be unconfirmed.'));
      const timer=timers.setTimeout(()=>entry.finish(Error('No Hub acknowledgement. Check status before retrying.')),8000);
      pending.set(id,entry);
      if(request.signal){if(request.signal.aborted){abort();return;}request.signal.addEventListener('abort',abort,{once:true});}
      c.publish(settings.prefix+'/command',JSON.stringify(command),{qos:1,retain:false},error=>{if(error&&pending.has(id))entry.finish(Error('Command delivery failed.'));});
    });
  }
  return {connect,disconnect,fetch,isFresh:fresh};
});
