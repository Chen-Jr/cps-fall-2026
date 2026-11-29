#include <Arduino.h>
#include <esp_timer.h>
#include <driver/gpio.h>
#include <PlantTypes.h>
#include <PlantNodeGuard.h>
#include <PlantRadio.h>
#include <PlantStorage.h>
#include <PlantFir.h>
#include <PlantProfiler.h>
#include <PlantTaskStats.h>

using namespace plant;
constexpr uint8_t SOIL_PIN=36, PUMP_PIN=25, LEVEL_PIN=26;
constexpr uint16_t ADC_MAX=4095;
struct NodeJournal {
  Config config{};
  uint64_t sequence=0;
  uint32_t usedMs=0;
  uint16_t pulses=0;
  Result result=Result::Idle;
};
Store<NodeJournal> store;
NodeJournal journal;
Radio radio;
Fir<8> soilFir(2000);
Profiler profiler;
TaskMonitor taskMonitor;
esp_timer_handle_t pumpTimer=nullptr;
volatile bool timerExpired=false;
portMUX_TYPE pumpMux=portMUX_INITIALIZER_UNLOCKED;
bool storageOk=false, armed=false, pumping=false, soilValid=false;
bool interrupted=false;
uint32_t bootSession=0, lastRead=0, lastSample=0, lastStatus=0;
uint32_t sampleNumber=0, lastPulseEnd=0;
uint16_t rawSoil=0;
int64_t pumpDueUs=0;
volatile uint32_t maxPumpOffLateUs=0;

bool waterPresent() { return digitalRead(LEVEL_PIN)==LOW; }
void timerOff(void*) {
  portENTER_CRITICAL(&pumpMux);
  gpio_set_level(static_cast<gpio_num_t>(PUMP_PIN),0);
  const int64_t late=esp_timer_get_time()-pumpDueUs;
  if(late>0 && uint64_t(late)>maxPumpOffLateUs)maxPumpOffLateUs=uint32_t(late>UINT32_MAX?UINT32_MAX:late);
  timerExpired=true;
  portEXIT_CRITICAL(&pumpMux);
}
void outputOff() {
  digitalWrite(PUMP_PIN,LOW);
  if(pumpTimer) esp_timer_stop(pumpTimer);
  if(pumping) lastPulseEnd=millis();
  pumping=false;timerExpired=false;
}
bool persist() {
  if(!storageOk || !store.save(journal)) {
    outputOff();armed=false;storageOk=false;return false;
  }
  return true;
}
bool freshSoil(uint32_t now) {
  return soilValid && uint32_t(now-lastSample)<=journal.config.maxAgeMs;
}
NodeState nodeState(uint32_t now) {
  NodeState s{};s.boot=bootSession;s.sequence=journal.sequence;
  s.usedMs=journal.usedMs;s.pulses=journal.pulses;s.armed=armed;s.pumping=pumping;
  s.interrupted=interrupted;s.waterPresent=waterPresent();s.soilFresh=freshSoil(now);
  s.rawSoil=rawSoil;s.lastPulseEnd=lastPulseEnd;return s;
}
void sendStatus() {
  ProfileScope timing(profiler,RadioSend);
  Packet p{};p.kind=Kind::Status;p.nodeId=secrets::NODE_ID;
  p.boot=bootSession;p.sequence=journal.sequence;p.configVersion=journal.config.version;
  p.uptimeMs=millis();p.sample=sampleNumber;p.rawSoil=rawSoil;
  p.soilAgeMs=soilValid?uint32_t(millis()-lastSample):UINT32_MAX;
  p.flags=(freshSoil(millis())?SoilValid:0)|(waterPresent()?WaterPresent:0)|
          (armed?NodeArmed:0)|(pumping?PumpOn:0)|(storageOk?StorageOk:0)|
          (soilFir.ready(millis())?SoilFiltered:0);
  p.filterCount=uint8_t(soilFir.count());p.filteredSoil=soilFir.value(millis());
  p.result=journal.result;p.usedMs=journal.usedMs;p.pulses=journal.pulses;
  radio.send(p);lastStatus=millis();
}
void finish(Result result) {
  outputOff();journal.result=result;
  if(result!=Result::Done) armed=false;
  persist();sendStatus();
}
void reject(uint64_t sequence) {
  journal.sequence=sequence;journal.result=Result::Rejected;
  persist();sendStatus();
}
void command(const Packet& p) {
  const uint32_t now=millis();
  if(p.kind==Kind::Status) return;
  // An authenticated STOP always removes power, including a retransmitted STOP.
  if(p.kind==Kind::Stop) {outputOff();armed=false;}
  if(p.sequence<=journal.sequence) {sendStatus();return;}
  if(!storageOk) {sendStatus();return;}
  if(p.kind==Kind::Stop) {
    journal.sequence=p.sequence;journal.result=Result::Stopped;persist();sendStatus();return;
  }
  // Keep the running command identity intact until its completion record.
  if(pumping) {sendStatus();return;}
  // Status frames report node uptime; commands expire in that same boot clock.
  if(p.boot!=bootSession || !future(p.expiresMs,now) || uint32_t(p.expiresMs-now)>COMMAND_TTL_MS) {
    reject(p.sequence);return;
  }
  if(p.kind==Kind::ConfigureNewEpisode) {
    if(!configureNewEpisode(p,journal,nodeState(now),now)) {reject(p.sequence);return;}
    armed=false;interrupted=false;soilFir.reset();
    // Configuration and cleared counters share one checked persistent record.
    persist();sendStatus();return;
  }
  if(p.kind==Kind::Config) {
    if(pumping || !validateConfig(p.config) || p.config.version!=p.configVersion ||
       p.config.version<journal.config.version ||
       (p.config.version==journal.config.version && memcmp(&p.config,&journal.config,sizeof(Config)))) {
      reject(p.sequence);return;
    }
    armed=false;soilFir.reset();journal.config=p.config;journal.sequence=p.sequence;
    journal.result=Result::Applied;persist();sendStatus();return;
  }
  if(p.configVersion!=journal.config.version || !validateConfig(journal.config,p.kind!=Kind::ManualPulse)) {
    reject(p.sequence);return;
  }
  if(p.kind==Kind::Release) {
    // Only local, fresh soil feedback can release an episode budget.
    if(!releaseAllowed(p,journal.config,nodeState(now),now)) {
      reject(p.sequence);return;
    }
    journal.sequence=p.sequence;journal.usedMs=0;journal.pulses=0;
    journal.result=Result::Done;interrupted=false;
    persist();sendStatus();return;
  }
  if(p.kind==Kind::Arm) {
    if(pumping || interrupted || !waterPresent() || !freshSoil(now) || !soilFir.ready(now)) {reject(p.sequence);return;}
    journal.sequence=p.sequence;journal.result=Result::Armed;
    if(persist()) armed=true;
    sendStatus();return;
  }
  if(!isDose(p.kind)) {reject(p.sequence);return;}
  if((p.kind==Kind::Pulse && !soilFir.ready(now)) || !pulseAllowed(p,journal.config,nodeState(now),now)) {
    reject(p.sequence);return;
  }
  // Atomically commit identity and reserved maximum runtime before energizing.
  journal.sequence=p.sequence;++journal.pulses;journal.usedMs+=p.pulseMs;
  journal.result=Result::Running;
  if(!persist()) {sendStatus();return;}
  if(!waterPresent() || (p.kind==Kind::Pulse && !freshSoil(millis())) ||
     !future(p.expiresMs,millis())) {finish(Result::Fault);return;}
  timerExpired=false;soilFir.reset();
  pumpDueUs=esp_timer_get_time()+int64_t(p.pulseMs)*1000;
  // Install the independent OFF deadline before the GPIO transition.
  if(esp_timer_start_once(pumpTimer,uint64_t(p.pulseMs)*1000)!=ESP_OK) {finish(Result::Fault);return;}
  portENTER_CRITICAL(&pumpMux);
  pumping=!timerExpired;
  if(pumping) gpio_set_level(static_cast<gpio_num_t>(PUMP_PIN),1);
  portEXIT_CRITICAL(&pumpMux);
  if(!pumping) {finish(Result::Fault);return;}
  sendStatus();
}

void setup() {
  pinMode(PUMP_PIN,OUTPUT);digitalWrite(PUMP_PIN,LOW);
  pinMode(LEVEL_PIN,INPUT_PULLUP);
  Serial.begin(115200);
  analogReadResolution(12);
  analogSetPinAttenuation(SOIL_PIN,ADC_11db);
  bootSession=esp_random();if(!bootSession) bootSession=1;
  esp_timer_create_args_t timerArgs{};timerArgs.callback=timerOff;timerArgs.name="pump_off";
  bool timerOk=esp_timer_create(&timerArgs,&pumpTimer)==ESP_OK;
  storageOk=store.begin("plant_node");
  if(storageOk) {
    if(store.exists()) {
      storageOk=store.load(journal);
      if(storageOk && migrateLegacySoilConfig(journal.config))storageOk=store.save(journal);
      storageOk=storageOk && validateConfig(journal.config);
    }
    else storageOk=store.save(journal);
  }
  if(!timerOk) storageOk=false;
  if(storageOk && (journal.usedMs || journal.pulses)) interrupted=true;
  if(storageOk && journal.result==Result::Running) {
    journal.result=Result::Fault;persist();
  }
  // A restart cannot shorten a previous soak or clear a reserved episode.
  lastPulseEnd=millis();
  bool radioOk=radio.begin(false);
  Serial.println(radio.error());
  Serial.println(storageOk&&radioOk?"Node ready, disarmed":"Node inhibited; inspect setup status");
}
void loop() {
  ProfileScope loopTiming(profiler,LoopWork);
  {ProfileScope overhead(profiler,ProfileOverhead);}
  const uint32_t now=millis();
  // No I2C reads or persistence before these checks while the pump is active.
  if(pumping) {
    if(!waterPresent()) finish(Result::Fault);
    else if(timerExpired) finish(Result::Done);
  }
  Packet p{};
  // Bound queue work so traffic cannot starve the pump checks.
  for(int n=0;n<4 && radio.receive(p);++n) {
    ProfileScope receiveTiming(profiler,RadioReceive);
    command(p);
    if(pumping && (!waterPresent() || timerExpired)) finish(waterPresent()?Result::Done:Result::Fault);
  }
  if(!pumping && radio.needsRecovery()) {
    // A recovered link needs explicit arming. Preserve the durable episode budget.
    armed=false;
    if(radio.tick(true))sendStatus();
  }
  if(!pumping && elapsed(now,lastRead,2000)) {
    lastRead=now;
    {ProfileScope readTiming(profiler,SensorRead);rawSoil=analogRead(SOIL_PIN);}
    // Reject saturated readings. An unplugged analog lead can still float in range.
    soilValid=rawSoil>0 && rawSoil<ADC_MAX;
    if(soilValid) {
      lastSample=millis();++sampleNumber;
      ProfileScope firTiming(profiler,FirProcess);soilFir.push(float(rawSoil),now);
    } else soilFir.reset();
  }
  if(elapsed(millis(),lastStatus,2000)) sendStatus();
  // Diagnostic printing is manual and stays outside active pump operation.
  static char commandLine[12]{};static uint8_t commandLength=0;
  if(!pumping)for(uint8_t i=0;i<16 && Serial.available();++i){
    const char ch=char(Serial.read());
    if(ch=='\n'||ch=='\r'){
      commandLine[commandLength]='\0';
      if(strcmp(commandLine,"timing")==0){
        printProfile(Serial,profiler);
        uint32_t late;portENTER_CRITICAL(&pumpMux);late=maxPumpOffLateUs;portEXIT_CRITICAL(&pumpMux);
        Serial.printf("CPU_MHz=%lu pump_off_max_observed_late_us=%lu\n",(unsigned long)getCpuFrequencyMhz(),(unsigned long)late);
        const TaskReport report=taskMonitor.capture();
        Serial.printf("Task snapshot: %s; interval_ms=%lu RTOS_busy_pct=%.2f\n",report.error,(unsigned long)report.intervalMs,report.busyPct);
        for(size_t n=0;n<report.count;++n)Serial.printf("%s priority=%lu stack_min_free_bytes=%lu cpu_pct=%.2f\n",report.tasks[n].name,
          (unsigned long)report.tasks[n].priority,(unsigned long)report.tasks[n].stackHighWater,report.tasks[n].cpuPct);
      }
      commandLength=0;
    }else if(ch>=32 && ch<=126 && commandLength<sizeof(commandLine)-1)commandLine[commandLength++]=ch;
    else commandLength=0;
  }
  delay(1);
}
