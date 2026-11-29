#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <Adafruit_SHT31.h>
#include <esp_system.h>
#include <math.h>
#include <errno.h>
#include <PlantTypes.h>
#include <PlantControl.h>
#include <PlantNodeGuard.h>
#include <PlantRadio.h>
#include <PlantStorage.h>
#include <PlantSecrets.h>
#include <PlantFir.h>
#include <PlantProfiler.h>
#include <PlantTaskStats.h>
#include <PlantRemoteGuard.h>
#include <cJSON.h>
#include "PlantCloud.h"
#include "Dashboard.h"

using namespace plant;
struct HubRecord {
  uint32_t format = 1;
  Config config{};
  uint64_t sequence = 0;
  uint32_t reservedMs = 0;
  uint16_t reservedPulses = 0;
  bool pending = false;
  bool interrupted = false;
  Kind pendingKind = Kind::Stop;
  uint32_t pendingPulseMs = 0;
};
Store<HubRecord> storage;
HubRecord record;
Radio radio;
Fir<8> tempFir(5000),rhFir(5000);
Profiler profiler;
TaskMonitor taskMonitor;
Controller controller;
WebServer server(80);
Adafruit_SHT31 air;
Packet node{};
bool storageOk = false, radioOk = false, haveNode = false, airFound = false;
bool pendingSent = false, manualMode = false;
uint32_t nodeSeen = 0, airRead = 0, pendingAt = 0, pendingBoot = 0;
float temperature = NAN, humidity = NAN;
float rawTemperature = NAN,rawHumidity = NAN;
String csrf;
Cloud cloud;
RemoteGuard remoteGuard;
const cJSON* remoteArgs=nullptr; // Accessed only in loop(), never in MQTT callbacks.
int remoteReplyCode=500;
String remoteReplyText;
uint32_t telemetryBootId = 0;
struct DoseEvent {
  uint64_t id = 0;
  uint32_t requestedMs = 0, updatedMs = 0;
  const char* status = nullptr;
};
DoseEvent latestDose;
const char* localReason = "Automatic watering is disarmed.";
struct Reading { uint32_t time; float raw,m,t,rh; bool pump; uint32_t used; uint16_t pulses; float low,target; uint32_t configVersion; float rawM,rawT,rawRh; };
constexpr size_t HISTORY_SIZE=256;
Reading history[HISTORY_SIZE];
size_t historyStart = 0, historyCount = 0;
uint32_t historyAt = 0;

bool persist() {
  if (!storageOk || !storage.save(record)) {
    storageOk = false;
    controller.fail("Hub storage failed. Automatic watering is stopped.");
    localReason = "Hub storage failed. Inspect storage before arming.";
    return false;
  }
  return true;
}
bool online() { return haveNode && !elapsed(millis(), nodeSeen, 3000); }
bool applied() { return online() && node.configVersion == record.config.version; }
bool rawSoilFresh() {
  return online() && (node.flags&SoilValid) && node.soilAgeMs<=record.config.maxAgeMs &&
    uint64_t(node.soilAgeMs)+uint32_t(millis()-nodeSeen)<=record.config.maxAgeMs &&
    isfinite(moisture(node.rawSoil,record.config));
}
bool soilFresh() {
  return rawSoilFresh() && (node.flags&SoilFiltered) && isfinite(moisture(node.filteredSoil,record.config));
}
bool readingsFresh() {
  return soilFresh() && isfinite(temperature) && isfinite(humidity) && tempFir.ready(millis()) && rhFir.ready(millis()) &&
    !elapsed(millis(), airRead, record.config.maxAgeMs);
}
bool readyToArm() {
  return !manualMode && storageOk && radioOk && applied() && !controller.isArmed() && !record.pending && !record.interrupted &&
    validateConfig(record.config, true) && readingsFresh() && (node.flags & WaterPresent) &&
    (node.flags & StorageOk) && !(node.flags & PumpOn) &&
    controller.phase() != Phase::Fault && controller.phase() != Phase::Unknown;
}

bool readyForManual() {
  return manualMode && storageOk && radioOk && applied() && !controller.isArmed() &&
    !record.pending && !record.interrupted && (node.flags&StorageOk) &&
    (node.flags&WaterPresent) && !(node.flags&(PumpOn|NodeArmed)) && node.result!=Result::Running &&
    validateConfig(record.config,false) && record.config.minPulseMs>0 &&
    record.reservedPulses<record.config.maxPulses && record.reservedMs<=record.config.maxEpisodeMs &&
    record.config.minPulseMs<=record.config.maxEpisodeMs-record.reservedMs;
}

String quote(const String& input) {
  String out = "\"";
  for (size_t i=0; i<input.length(); ++i) {
    const unsigned char ch = input[i];
    if (ch == '"' || ch == '\\') { out += '\\'; out += char(ch); }
    else if (ch < 32) { char code[7]; snprintf(code, sizeof(code), "\\u%04x", ch); out += code; }
    else out += char(ch);
  }
  return out + '"';
}
String number(float value) { return isfinite(value) ? String(value, 3) : String("null"); }
void updateDose(const char* status) {
  if(latestDose.id && (!latestDose.status || strcmp(latestDose.status,status))) {
    latestDose.status=status;latestDose.updatedMs=millis();
  }
}
String configJson() {
  const Config& c=record.config;
  String j="{\"name\":"+quote(c.name);
#define FIELD(key) j += ",\"" #key "\":"; j += String(c.key)
  FIELD(version); FIELD(enabled); FIELD(calibrated); FIELD(dryRaw); FIELD(wetRaw);
  FIELD(pulseMs); FIELD(minPulseMs); FIELD(maxPulseMs);
  FIELD(observationMs); FIELD(soakMs); FIELD(extraWaitMs); FIELD(maxAgeMs); FIELD(maxPulses);
  FIELD(maxEpisodeMs); FIELD(conservativePulseMs); FIELD(conservativeSoakMs);
#undef FIELD
#define FLOAT_FIELD(key) j += ",\"" #key "\":"; j += String(c.key, 6)
  FLOAT_FIELD(low); FLOAT_FIELD(target); FLOAT_FIELD(noise); FLOAT_FIELD(coolTemp); FLOAT_FIELD(highRh);
#undef FLOAT_FIELD
  return j+"}";
}

Packet commandPacket() {
  Packet p{};
  p.nodeId=secrets::NODE_ID; p.kind=record.pendingKind; p.boot=pendingBoot;
  p.sequence=record.sequence; p.configVersion=record.config.version;
  // Receiver validates this deadline against its own monotonic clock.
  p.expiresMs=node.uptimeMs + uint32_t(millis()-nodeSeen) + COMMAND_TTL_MS;
  p.pulseMs=record.pendingPulseMs; p.config=record.config;
  return p;
}
bool dispatch(Kind kind, uint32_t pulseMs=0) {
  if (!storageOk || !radioOk || !online() || record.pending || record.sequence==UINT64_MAX) return false;
  record.sequence++;
  record.pending=true; record.pendingKind=kind; record.pendingPulseMs=pulseMs;
  if (isDose(kind)) {
    record.reservedMs += pulseMs;
    record.reservedPulses++;
    record.interrupted=true;
  }
  if (!persist()) return false;
  pendingAt=millis(); pendingBoot=node.boot; pendingSent=true;
  if(isDose(kind)) {
    latestDose={record.sequence,pulseMs,0,nullptr};
    updateDose("Requested");
  }
  bool sent;{ProfileScope timing(profiler,RadioSend);sent=radio.send(commandPacket());}
  if (!sent) {
    if (isDose(kind)) {
      updateDose("Unknown");
      controller.unknown("Pulse send outcome is unknown. Inspect the station.");
    }
    else controller.disarm();
    localReason="Radio send failed. The command remains pending.";
    return false;
  }
  return true;
}
void recordReading(bool force=false) {
  const uint32_t now=millis();
  if (!force && historyCount && !elapsed(now,historyAt,5000)) return;
  historyAt=now;
  const size_t at=(historyStart+historyCount)%HISTORY_SIZE;
  const float raw=rawSoilFresh()?float(node.rawSoil):NAN;
  history[at]={now,raw,soilFresh()?node.filteredSoil:NAN,
    temperature,humidity, bool(node.flags & PumpOn),record.reservedMs,record.reservedPulses,
    record.config.low,record.config.target,record.config.version,
    raw,rawTemperature,rawHumidity};
  if(historyCount<HISTORY_SIZE) ++historyCount; else historyStart=(historyStart+1)%HISTORY_SIZE;
}
String liveJson() {
  const bool fresh=soilFresh();
  const bool faulted=controller.phase()==Phase::Fault||controller.phase()==Phase::Unknown;
  const char* reason = !radioOk ? radio.error() : !storageOk ? localReason : record.pending ?
    "Command pending. Automatic dosing is paused." : (controller.isArmed()||faulted) ? controller.reason() : localReason;
  return String("\"online\":")+(online()?"true":"false")+
    ",\"applied\":"+(applied()?"true":"false")+",\"armed\":"+(controller.isArmed()?"true":"false")+
    ",\"canArm\":"+(readyToArm()?"true":"false")+",\"reason\":"+quote(reason)+
    ",\"manualMode\":"+(manualMode?"true":"false")+",\"canManual\":"+(readyForManual()?"true":"false")+
    ",\"nodeResult\":"+quote(haveNode?resultName(node.result):"Unavailable")+
    ",\"rawSoil\":"+number(rawSoilFresh()?float(node.rawSoil):NAN)+",\"moisture\":"+number(fresh?node.filteredSoil:NAN)+
    ",\"soilFiltered\":"+number(fresh?node.filteredSoil:NAN)+",\"soilUnit\":\"ADC counts\""+
    ",\"rawMoisture\":"+number(rawSoilFresh()?float(node.rawSoil):NAN)+
    ",\"rawTemperature\":"+number(rawTemperature)+",\"rawHumidity\":"+number(rawHumidity)+
    ",\"soilFilterCount\":"+String(node.filterCount)+",\"airFilterCount\":"+String(tempFir.count())+
    ",\"temperature\":"+number(temperature)+",\"humidity\":"+number(humidity)+
    ",\"water\":"+((online()&&(node.flags&WaterPresent))?"true":"false")+
    ",\"pump\":"+(!online()?"null":(node.flags&PumpOn)?"true":"false")+
    ",\"usedMs\":"+String(record.reservedMs)+",\"pulses\":"+String(record.reservedPulses)+
    ",\"cloudConnected\":"+(cloud.connected()?"true":"false")+",\"cloudStatus\":"+quote(cloud.error());
}
void statusPage() {
  String j; j.reserve(14000);
  j="{\"token\":"+quote(csrf)+","+liveJson()+",\"config\":"+configJson()+",\"history\":[";
  for(size_t i=0;i<historyCount;++i) {
    const Reading&r=history[(historyStart+i)%HISTORY_SIZE];
    if(i)j+=',';
    j+='[';j+=String(r.time)+','+number(r.raw)+','+number(r.m)+','+number(r.t)+','+number(r.rh)+','+
      String(r.pump?1:0)+','+String(r.used)+','+String(r.pulses)+','+number(r.low)+','+number(r.target)+','+String(r.configVersion)+','+
      number(r.rawM)+','+number(r.rawT)+','+number(r.rawRh)+']';
  }
  j+="]}";
  server.sendHeader("Cache-Control","no-store"); server.send(200,"application/json",j);
}
void telemetryPage() {
  char boot[9];
  snprintf(boot,sizeof(boot),"%08lx",(unsigned long)telemetryBootId);
  String j="{"+liveJson()+",\"uptimeMs\":"+String(millis())+",\"bootId\":"+quote(boot)+
    ",\"config\":{\"version\":"+String(record.config.version)+",\"calibrated\":"+String(record.config.calibrated)+",\"low\":"+number(record.config.low)+
    ",\"target\":"+number(record.config.target)+"},\"latestDose\":";
  if(latestDose.id) {
    char id[21];
    snprintf(id,sizeof(id),"%llu",(unsigned long long)latestDose.id);
    j+="{\"id\":"+quote(id)+",\"status\":"+quote(latestDose.status)+
      ",\"requestedMs\":"+String(latestDose.requestedMs)+",\"updatedMs\":"+String(latestDose.updatedMs)+"}";
  } else j+="null";
  j+='}';
  server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",j);
}
void timingPage(){
  if(!authorized())return;
  if(!online() || controller.isArmed() || record.pending || (node.flags&PumpOn)){
    server.send(409,"text/plain","Disarm and confirm the pump is OFF before taking task diagnostics.");return;
  }
  const TaskReport report=taskMonitor.capture();
  String j="{\"clockMHz\":"+String(getCpuFrequencyMhz())+",\"note\":\"Observed elapsed block times include waits and preemption; they are not WCET or exclusive CPU time.\",\"blocks\":[";
  for(size_t i=0;i<StageCount;++i){
    if(i)j+=',';const TimingMetric& s=profiler.stage[i];
    j+="{\"stage\":"+quote(stageName(i))+",\"count\":"+String(s.count)+",\"minUs\":"+String(s.count?s.minUs:0)+
      ",\"maxUs\":"+String(s.maxUs)+",\"meanUs\":"+number(s.count?float(double(s.totalUs)/s.count):NAN)+
      ",\"minCycles\":"+String(s.count?s.minCycles:0)+",\"maxCycles\":"+String(s.maxCycles)+"}";
  }
  j+="],\"os\":{\"available\":"+String(report.available?"true":"false")+",\"intervalValid\":"+String(report.intervalValid?"true":"false")+
    ",\"intervalMs\":"+String(report.intervalMs)+",\"busyPct\":"+number(report.busyPct)+",\"note\":"+quote(report.error)+",\"tasks\":[";
  for(size_t i=0;i<report.count;++i){
    if(i)j+=',';const TaskInfo& t=report.tasks[i];
    j+="{\"name\":"+quote(t.name)+",\"priority\":"+String(t.priority)+",\"stackMinFreeBytes\":"+String(t.stackHighWater)+",\"cpuPct\":"+number(t.cpuPct)+"}";
  }
  j+="]}}";server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",j);
}
bool authorized() {
  // This context is installed only after TLS MQTT envelope validation below.
  if(remoteArgs)return true;
  const String host=server.hostHeader();
  const String local=WiFi.softAPIP().toString();
  const String station=WiFi.localIP().toString();
  const bool stationHost=WiFi.status()==WL_CONNECTED&&(host==station||host==station+":80");
  if (host!=local && host!=local+":80" && !stationHost) { server.send(403,"text/plain","Host rejected."); return false; }
  const String origin=server.header("Origin");
  if (origin.length() && origin!="http://"+host) { server.send(403,"text/plain","Origin rejected.");return false; }
  if (!csrf.length() || server.header("X-Plant-Token")!=csrf) { server.send(403,"text/plain","Reload the local page before sending commands.");return false; }
  return true;
}
bool hasCommandArg(const char* name) {
  return remoteArgs ? cJSON_GetObjectItemCaseSensitive(remoteArgs,name)!=nullptr : server.hasArg(name);
}
String commandArg(const char* name) {
  if(!remoteArgs)return server.arg(name);
  const cJSON* value=cJSON_GetObjectItemCaseSensitive(remoteArgs,name);
  return cJSON_IsString(value)&&value->valuestring ? String(value->valuestring) : String();
}
void commandReply(int code,const String& message) {
  if(remoteArgs){remoteReplyCode=code;remoteReplyText=message;}
  else server.send(code,"text/plain",message);
}
bool uintArg(const char* name, uint32_t& result) {
  if(!hasCommandArg(name))return false;
  const String s=commandArg(name);
  if(!s.length() || s.length()>10)return false;
  uint64_t value=0;
  for(size_t i=0;i<s.length();++i){if(s[i]<'0'||s[i]>'9')return false;value=value*10+s[i]-'0';if(value>UINT32_MAX)return false;}
  result=uint32_t(value);return true;
}
bool floatArg(const char* name,float& value) {
  if(!hasCommandArg(name))return false;
  const String s=commandArg(name);if(!s.length()||s.length()>20)return false;
  for(size_t i=0;i<s.length();++i)if(!((s[i]>='0'&&s[i]<='9')||s[i]=='-'||s[i]=='+'||s[i]=='.'))return false;
  char* end=nullptr;errno=0;value=strtof(s.c_str(),&end);
  return errno==0 && end==s.c_str()+s.length() && isfinite(value);
}
bool parseConfig(Config& c) {
  if(!hasCommandArg("name"))return false;
  const String name=commandArg("name");
  if(!name.length()||name.length()>=sizeof(c.name))return false;
  for(size_t i=0;i<name.length();++i)if(uint8_t(name[i])<32)return false;
  name.toCharArray(c.name,sizeof(c.name));
  uint32_t v;
#define NARROW(key,max) if(!uintArg(#key,v)||v>max)return false;c.key=v
  NARROW(enabled,1);NARROW(calibrated,2);NARROW(maxPulses,65535);
  c.dryRaw=0;c.wetRaw=0;
#undef NARROW
#define UINT_FIELD(key) if(!uintArg(#key,c.key))return false
  UINT_FIELD(pulseMs);UINT_FIELD(minPulseMs);UINT_FIELD(maxPulseMs);UINT_FIELD(observationMs);UINT_FIELD(soakMs);
  UINT_FIELD(extraWaitMs);UINT_FIELD(maxAgeMs);UINT_FIELD(maxEpisodeMs);UINT_FIELD(conservativePulseMs);UINT_FIELD(conservativeSoakMs);
#undef UINT_FIELD
#define FLOAT_FIELD(key) if(!floatArg(#key,c.key))return false
  FLOAT_FIELD(low);FLOAT_FIELD(target);FLOAT_FIELD(noise);FLOAT_FIELD(coolTemp);FLOAT_FIELD(highRh);
#undef FLOAT_FIELD
  if(record.config.version==UINT32_MAX)return false;
  c.version=record.config.version+1;
  return validateConfig(c,false);
}
void saveSettings() {
  if(!authorized())return;
  if(!storageOk||!radioOk){commandReply(503,"Storage or radio requires setup.");return;}
  if(!online() || record.pending || !(node.flags&StorageOk) ||
     (node.flags&PumpOn) || node.result==Result::Running){commandReply(409,"Save requires an online station, confirmed pump OFF and no pending command. Stop and wait for confirmation.");return;}
  Config c=record.config;
  if(!parseConfig(c)){commandReply(400,"Settings rejected. Check every field and calibration limits.");return;}
  const HubRecord previous=record;
  controller.disarm();record.config=c;
  // dispatch commits the new config and reset intent together, before transmission.
  if(!dispatch(Kind::ConfigureNewEpisode)) {
    if(!storageOk){commandReply(500,"Settings could not be saved. Watering remains disarmed.");return;}
    if(!record.pending){record=previous;commandReply(503,"Station unavailable. Settings were not changed.");return;}
  }
  localReason="Settings saved. Waiting for the node to clear the previous dosing episode.";
  commandReply(202,"Settings saved. New episode awaits node confirmation; watering remains disarmed.");
}
void armStation() {
  if(!authorized())return;
  if(!readyToArm()){commandReply(409,"Arming requires applied ADC thresholds (start above stop), fresh sensors, water, and resolved faults.");return;}
  if(!dispatch(Kind::Arm)){commandReply(503,"Arming was not confirmed.");return;}
  localReason="Waiting for the node to confirm arming.";
  commandReply(202,localReason);
}
void stopStation() {
  if(!authorized())return;
  controller.disarm();localReason="Automatic watering stopped. The node owns the local pump deadline.";
  if(record.interrupted)controller.unknown("Watering stopped with a reserved pulse. Await fresh target confirmation.");
  if(record.pending && isDose(record.pendingKind) && latestDose.id==record.sequence)updateDose("Unknown");
  // A stop may supersede a command, but never clears its reserved budget or uncertainty.
  record.pending=false;pendingSent=false;
  if(!persist()){commandReply(500,"Hub storage failed. Disconnect pump USB power to stop physically.");return;}
  if(!dispatch(Kind::Stop)){commandReply(503,"Stop unconfirmed. Disconnect pump USB power if needed.");return;}
  commandReply(202,"Stop requested. Await node confirmation.");
}

void changeMode() {
  if(!authorized())return;
  uint32_t value=0;
  if(!uintArg("manual",value)||value>1){commandReply(400,"Select automatic or manual mode.");return;}
  manualMode=value==1;
  // Both directions stop/disarm first. Automatic mode still needs an explicit Arm.
  stopStation();
}
void manualPulse() {
  if(!authorized())return;
  uint32_t duration=0;
  if(!readyForManual()){commandReply(409,"Select manual mode and wait for pump OFF, applied settings, water and resolved commands. Save settings to start a new episode if its budget is exhausted.");return;}
  if(!uintArg("pulseMs",duration) || duration<record.config.minPulseMs ||
     duration>record.config.pulseMs || duration>record.config.maxPulseMs || duration>HARD_MAX_PULSE_MS ||
     duration>record.config.maxEpisodeMs-record.reservedMs){commandReply(400,"Manual duration exceeds the saved pulse or episode limits. Save new limits first.");return;}
  if(!dispatch(Kind::ManualPulse,duration)){commandReply(503,"Manual pulse unconfirmed. Wait for node status before another command.");return;}
  localReason="Manual pulse requested. Automatic watering remains disarmed.";
  commandReply(202,localReason);
}

bool shallowJson(const char* text) {
  unsigned depth=0;bool quoted=false,escaped=false;
  for(const char* p=text;*p;++p) {
    if(quoted){if(escaped)escaped=false;else if(*p=='\\')escaped=true;else if(*p=='"')quoted=false;}
    else if(*p=='"')quoted=true;
    else if(*p=='{'||*p=='['){if(++depth>4)return false;}
    else if(*p=='}'||*p==']'){if(!depth)return false;--depth;}
  }
  return !quoted&&depth==0;
}
bool uniqueJsonKeys(const cJSON* object,unsigned maximum) {
  if(!cJSON_IsObject(object))return false;
  unsigned count=0;
  for(const cJSON* a=object->child;a;a=a->next) {
    if(!a->string||++count>maximum)return false;
    for(const cJSON* b=a->next;b;b=b->next)if(b->string&&!strcmp(a->string,b->string))return false;
  }
  return true;
}
bool jsonUint(const cJSON* object,const char* key,uint32_t& value) {
  const cJSON* item=cJSON_GetObjectItemCaseSensitive(object,key);
  if(!cJSON_IsNumber(item)||!isfinite(item->valuedouble)||item->valuedouble<0||
     item->valuedouble>UINT32_MAX||floor(item->valuedouble)!=item->valuedouble)return false;
  value=uint32_t(item->valuedouble);return true;
}
const char* jsonText(const cJSON* object,const char* key) {
  const cJSON* item=cJSON_GetObjectItemCaseSensitive(object,key);
  return cJSON_IsString(item)&&item->valuestring ? item->valuestring : "";
}
String cloudStatusJson() {
  char boot[9];snprintf(boot,sizeof(boot),"%08lx",(unsigned long)telemetryBootId);
  return String("{\"token\":")+quote(csrf)+",\"bootId\":"+quote(boot)+
    ",\"uptimeMs\":"+String(millis())+","+liveJson()+",\"config\":"+configJson()+",\"history\":[]}";
}
void cloudCommands() {
  static CloudMessage message;
  if(!cloud.receive(message)||message.retained||!shallowJson(message.payload))return;
  cJSON* envelope=cJSON_ParseWithLengthOpts(message.payload,strlen(message.payload)+1,nullptr,true);
  if(!envelope)return;
  const char* id=jsonText(envelope,"id");
  const char* action=jsonText(envelope,"action");
  const cJSON* args=cJSON_GetObjectItemCaseSensitive(envelope,"args");
  uint32_t expires=0,version=0;
  char boot[9];snprintf(boot,sizeof(boot),"%08lx",(unsigned long)telemetryBootId);
  const bool knownAction=!strcmp(action,"config")||!strcmp(action,"arm")||!strcmp(action,"stop")||
    !strcmp(action,"mode")||!strcmp(action,"manual");
  bool valid=uniqueJsonKeys(envelope,7)&&uniqueJsonKeys(args,28)&&knownAction&&
    !strcmp(jsonText(envelope,"bootId"),boot)&&csrf==jsonText(envelope,"token")&&
    jsonUint(envelope,"expiresAt",expires)&&jsonUint(envelope,"version",version);
  if(valid)for(const cJSON* arg=args->child;arg;arg=arg->next)if(!cJSON_IsString(arg)){valid=false;break;}
  // STOP can supersede a settings version; all other changes use optimistic
  // version checking so a stale browser cannot overwrite newly saved settings.
  if(valid&&strcmp(action,"stop")&&version!=record.config.version)valid=false;
  const RemoteGuard::Result gate=valid ? remoteGuard.admit(id,expires,message.receivedAt,millis(),!strcmp(action,"stop")) : RemoteGuard::InvalidId;
  if(gate==RemoteGuard::Accept) {
    remoteReplyCode=500;remoteReplyText="Command was not processed.";remoteArgs=args;
    if(!strcmp(action,"config"))saveSettings();
    else if(!strcmp(action,"arm"))armStation();
    else if(!strcmp(action,"stop"))stopStation();
    else if(!strcmp(action,"mode"))changeMode();
    else if(!strcmp(action,"manual"))manualPulse();
    remoteArgs=nullptr;
    cloud.publish("ack",String("{\"id\":")+quote(id)+",\"code\":"+String(remoteReplyCode)+
      ",\"message\":"+quote(remoteReplyText)+"}",false,1);
    cloud.publish("status",cloudStatusJson(),false,0);
  } else if(strlen(id)>0&&strlen(id)<=64) {
    const char* reason=!valid?"Stale or invalid command context. Wait for a fresh reading.":
      gate==RemoteGuard::Duplicate?"Duplicate request ignored; inspect current status.":
      gate==RemoteGuard::TooFast?"Wait before sending another command.":"Command expired. Wait for a fresh reading.";
    cloud.publish("ack",String("{\"id\":")+quote(id)+",\"code\":409,\"message\":"+quote(reason)+"}",false,1);
  }
  cJSON_Delete(envelope);
}

void received(const Packet& p) {
  ProfileScope timing(profiler,RadioReceive);
  if(p.kind!=Kind::Status || p.nodeId!=secrets::NODE_ID)return;
  const uint32_t now=millis();
  if(haveNode&&staleStatus(p,node))return;
  if(haveNode && p.boot!=node.boot){
    if(record.pending && isDose(record.pendingKind) && latestDose.id==record.sequence)updateDose("Unknown");
    controller.disarm();localReason="Node restarted. Inspect the station before arming.";
    if(record.interrupted)controller.unknown("Node restarted after a reserved pulse. Wait for fresh target confirmation.");
  }
  const bool event=!haveNode || p.result!=node.result || p.pulses!=node.pulses ||
    bool(p.flags&PumpOn)!=bool(node.flags&PumpOn);
  node=p;nodeSeen=now;haveNode=true;
  if(!(p.flags&StorageOk)){controller.fail("Node storage failed.");localReason="Node storage failed. Inspect the station.";}
  // Reconcile conservatively: lower node counters never erase a hub reservation.
  if(p.usedMs>record.reservedMs || p.pulses>record.reservedPulses){
    if(p.usedMs>record.reservedMs)record.reservedMs=p.usedMs;
    if(p.pulses>record.reservedPulses)record.reservedPulses=p.pulses;
    persist();
  }
  if(record.pending && pendingSent && p.boot==pendingBoot && p.sequence==record.sequence){
    bool done=false;
    switch(record.pendingKind){
      case Kind::Config:done=p.result==Result::Applied&&p.configVersion==record.config.version;break;
      case Kind::ConfigureNewEpisode:
        if(newEpisodeConfirmed(p,pendingBoot,record.sequence,record.config.version)) {
          done=true;record.reservedMs=0;record.reservedPulses=0;record.interrupted=false;
          controller=Controller{};
          localReason="New settings applied. Previous dosing cleared. Wait for fresh sensors, then arm watering.";
        }break;
      case Kind::Arm:
        if(p.result==Result::Armed&&(p.flags&NodeArmed)){
          done=true;
          if(readingsFresh()&&validateConfig(record.config,true)&&controller.arm(record.config,now))localReason="Automatic feedback is armed.";
          else {controller.disarm();localReason="Arming paused because sensor data or controller state changed.";}
        }break;
      case Kind::Stop:done=p.result==Result::Stopped;break;
      case Kind::Pulse:
      case Kind::ManualPulse:
        if(latestDose.id==record.sequence &&
           (p.result==Result::Running || p.result==Result::Done || p.result==Result::Rejected || p.result==Result::Fault))
          updateDose(resultName(p.result));
        if(p.result==Result::Done){
          done=true;record.interrupted=false;
          if(record.pendingKind==Kind::Pulse)controller.completed(now);
          else {controller.disarm();controller.unknown("Manual dosing completed. Save settings before arming a new automatic episode.");localReason=controller.reason();}
        }
        break;
      case Kind::Release:
        if(p.result==Result::Done&&p.usedMs==0&&p.pulses==0){done=true;record.reservedMs=0;record.reservedPulses=0;record.interrupted=false;localReason="Target reached. Episode budget released.";}
        break;
      default:break;
    }
    if(p.result==Result::Rejected||p.result==Result::Fault){
      controller.fail("Node rejected the command or reported a fault.");localReason="Node command fault. Inspect sensors, limits and settings.";
      done=true;
    }
    if(done){record.pending=false;pendingSent=false;persist();}
  }
  if(controller.isArmed()&&!(p.flags&NodeArmed)&&!record.pending){controller.disarm();localReason="Node is disarmed. Inspect the station before rearming.";}
  recordReading(event);
}
void pendingCommands() {
  if(!record.pending||!radioOk||!online())return;
  if(!pendingSent){
    // A reboot never replays an unresolved pulse or arm command.
    if(isDose(record.pendingKind)||record.pendingKind==Kind::Arm){
      controller.unknown("Unresolved command after hub restart. Stop, inspect and await target confirmation.");
      localReason=controller.reason();return;
    }
    pendingBoot=node.boot;pendingAt=millis();pendingSent=true;radio.send(commandPacket());return;
  }
  if(elapsed(millis(),pendingAt,COMMAND_TTL_MS+HARD_MAX_PULSE_MS+3000)){
    if(isDose(record.pendingKind)){
      if(latestDose.id==record.sequence)updateDose("Unknown");
      controller.unknown("Pulse result missing. No additional water is permitted.");localReason=controller.reason();
    }
    else {controller.disarm();localReason="Command confirmation missing. Stop or resend settings after inspecting the node.";}
    // Keep the durable pending identity; only Stop can supersede it.
  }
}
void controlLoop() {
  ProfileScope timing(profiler,Feedback);
  if(manualMode||!storageOk||!radioOk||!applied()||record.pending)return;
  const bool fresh=readingsFresh();
  const float policyTemperature=min(rawTemperature,temperature),policyHumidity=max(rawHumidity,humidity);
  const Decision d=controller.evaluate(record.config,fresh?moisture(node.filteredSoil,record.config):NAN,
    policyTemperature,policyHumidity,fresh,millis(),node.sample,record.reservedMs,record.reservedPulses);
  if(d.action==Action::Release){
    if(moisture(node.rawSoil,record.config)<=record.config.target)dispatch(Kind::Release);
    return;
  }
  if(d.action==Action::Pulse){
    if(!(node.flags&NodeArmed)||!(node.flags&WaterPresent)||!(node.flags&StorageOk)){controller.fail("Node interlock prevents watering.");return;}
    if(moisture(node.rawSoil,record.config)<=record.config.target)return;
    const bool conservative=policyTemperature<=record.config.coolTemp&&policyHumidity>=record.config.highRh;
    const uint32_t soak=conservative?max(record.config.soakMs,record.config.conservativeSoakMs):record.config.soakMs;
    controller.dispatched(moisture(node.filteredSoil,record.config),millis(),soak);
    if(!dispatch(Kind::Pulse,d.pulseMs))controller.unknown("Pulse dispatch unconfirmed. Inspect the station.");
  }
}

void serialDiagnostics() {
  static char line[12]{};static uint8_t length=0;static bool overflow=false;
  for(uint8_t n=0;n<16 && Serial.available();++n) {
    const char ch=char(Serial.read());
    if(ch=='\n'||ch=='\r') {
      line[length]='\0';
      if(!overflow && !strcmp(line,"timing")) {
        if(!online() || controller.isArmed() || record.pending || (node.flags&PumpOn)) {
          Serial.println("Disarm and confirm the online station pump is OFF before taking task diagnostics.");
        } else {
          printProfile(Serial,profiler);
          Serial.printf("CPU_MHz=%lu\n",(unsigned long)getCpuFrequencyMhz());
          const TaskReport report=taskMonitor.capture();
          Serial.printf("Task snapshot: %s; interval_ms=%lu RTOS_busy_pct=%.2f\n",report.error,
            (unsigned long)report.intervalMs,report.busyPct);
          for(size_t i=0;i<report.count;++i)Serial.printf("%s priority=%lu stack_min_free_bytes=%lu cpu_pct=%.2f\n",
            report.tasks[i].name,(unsigned long)report.tasks[i].priority,
            (unsigned long)report.tasks[i].stackHighWater,report.tasks[i].cpuPct);
        }
      }
      length=0;overflow=false;
    } else if(!overflow && ch>=32 && ch<=126 && length<sizeof(line)-1)line[length++]=ch;
    else overflow=true;
  }
}

void setup() {
  Serial.begin(115200);
  Wire.begin(21,22);Wire.setTimeOut(30);
  airFound=air.begin(0x44);
  radioOk=radio.begin(true);
  Serial.print("Hub station MAC: ");Serial.println(WiFi.macAddress());
  Serial.print("Local dashboard: http://");Serial.println(WiFi.softAPIP());
  storageOk=storage.begin("plant-hub");
  if(storageOk){
    if(storage.exists()) {
      storageOk=storage.load(record)&&record.format==1;
      if(storageOk && migrateLegacySoilConfig(record.config))storageOk=storage.save(record);
      storageOk=storageOk && validateConfig(record.config,false);
    }
    else storageOk=storage.save(record);
  }
  controller.restore(record.reservedMs,record.reservedPulses,record.interrupted);
  if(!storageOk)localReason="Hub storage is unavailable or invalid. Pump remains disarmed.";
  if(record.pending){pendingSent=false;localReason="Stored command awaits reconciliation. Automatic watering remains disarmed.";}
  telemetryBootId=esp_random();
  char token[33];snprintf(token,sizeof(token),"%08lx%08lx%08lx%08lx",(unsigned long)esp_random(),(unsigned long)esp_random(),(unsigned long)esp_random(),(unsigned long)esp_random());csrf=token;
  const char* headers[]={"Origin","X-Plant-Token"};server.collectHeaders(headers,2);
  server.on("/",HTTP_GET,[]{server.sendHeader("Cache-Control","no-store");server.sendHeader("X-Frame-Options","DENY");server.sendHeader("Content-Security-Policy","default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'");server.send_P(200,"text/html",DASHBOARD);});
  server.on("/api/status",HTTP_GET,statusPage);
  server.on("/api/telemetry",HTTP_GET,telemetryPage);
  server.on("/api/timing",HTTP_GET,timingPage);
  server.on("/api/config",HTTP_POST,saveSettings);
  server.on("/api/arm",HTTP_POST,armStation);
  server.on("/api/stop",HTTP_POST,stopStation);
  server.on("/api/mode",HTTP_POST,changeMode);
  server.on("/api/manual",HTTP_POST,manualPulse);
  server.onNotFound([]{server.send(404,"text/plain","Route unavailable.");});server.begin();
  cloud.begin();
}
void loop() {
  // Keep diagnostic printing outside the measured application loop block.
  serialDiagnostics();
  ProfileScope loopTiming(profiler,LoopWork);
  {ProfileScope overhead(profiler,ProfileOverhead);}
  {ProfileScope timing(profiler,HttpService);server.handleClient();}
  Packet p{};for(int n=0;n<4&&radio.receive(p);++n)received(p);
  const uint32_t now=millis();
  if(elapsed(now,airRead,5000)||airRead==0){
    float t=NAN,rh=NAN;
    bool valid=false;
    {ProfileScope timing(profiler,SensorRead);
      if(!airFound)airFound=air.begin(0x44);
      valid=airFound&&air.readBoth(&t,&rh)&&isfinite(t)&&isfinite(rh)&&t>=-40&&t<=125&&rh>=0&&rh<=100;
    }
    if(valid){
      rawTemperature=t;rawHumidity=rh;
      {ProfileScope timing(profiler,FirProcess);tempFir.push(t,now);rhFir.push(rh,now);}
      temperature=tempFir.value(millis());humidity=rhFir.value(millis());
    } else {temperature=humidity=rawTemperature=rawHumidity=NAN;airFound=false;tempFir.reset();rhFir.reset();}
    airRead=now;
  }
  if(!online()&&controller.isArmed()){controller.disarm();localReason="Node link lost. Automatic watering is paused.";}
  pendingCommands();
  if(storageOk&&radioOk&&online()&&!record.pending&&node.configVersion!=record.config.version)dispatch(Kind::Config);
  controlLoop();
  recordReading();
  cloud.tick();
  static const char* lastCloudState=nullptr;
  if(lastCloudState!=cloud.error()) {
    lastCloudState=cloud.error();Serial.printf("Cloud: %s\n",lastCloudState);
    if(cloud.connected()){Serial.print("Home-network dashboard: http://");Serial.println(WiFi.localIP());}
  }
  cloudCommands();
  static uint32_t cloudPublishedAt=0;static bool cloudWasConnected=false;
  const bool cloudConnected=cloud.connected();
  if(cloudConnected&&(!cloudWasConnected||elapsed(millis(),cloudPublishedAt,5000))) {
    if(cloud.publish("status",cloudStatusJson(),false,0))cloudPublishedAt=millis();
  }
  cloudWasConnected=cloudConnected;
  delay(1);
}
