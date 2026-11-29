#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <atomic>
#include "PlantTypes.h"
#include "PlantSecrets.h"
#include "PlantRadioRecovery.h"

namespace plant {
class Radio {
  QueueHandle_t queue = nullptr;
  bool ready = false;
  bool isHub = false;
  std::atomic<uint32_t> lastDeliveryAt{0};
  uint32_t lastSendAt = 0;
  RadioRecovery recovery;
  std::atomic<const char*> problem{"Not started"};
  uint8_t peer[6]{};
  static Radio*& active() { static Radio* instance=nullptr;return instance; }
  static void received(const esp_now_recv_info_t* info,const uint8_t* data,int len) {
    Radio* r=active();
    if(!r || !info || !data || len!=sizeof(Packet) || memcmp(info->src_addr,r->peer,6)) return;
    Packet p{}; memcpy(&p,data,sizeof(p));
    if(p.magic!=MAGIC || p.protocol!=PROTOCOL || p.nodeId!=secrets::NODE_ID || uint8_t(p.kind)>uint8_t(Kind::ManualPulse)) return;
    r->lastDeliveryAt=millis();r->problem="Ready";
    xQueueSend(r->queue,&p,0);
  }
  static void sent(const esp_now_send_info_t* info,esp_now_send_status_t status) {
    Radio* r=active();
    if(r && info && info->des_addr && !memcmp(info->des_addr,r->peer,6) && status==ESP_NOW_SEND_SUCCESS) {
      r->lastDeliveryAt=millis();r->problem="Ready";
    }
  }
public:
  bool begin(bool hub) {
    isHub=hub;
    if(!WiFi.mode(hub ? WIFI_AP_STA : WIFI_STA)) {problem="WiFi mode failed";return false;}
    WiFi.setSleep(false);
    if(hub && !WiFi.softAP(secrets::AP_SSID,secrets::AP_PASSWORD,secrets::CHANNEL)) {problem="Hotspot failed";return false;}
    if(esp_wifi_set_channel(secrets::CHANNEL,WIFI_SECOND_CHAN_NONE)!=ESP_OK) {problem="Radio channel failed";return false;}
    // Read the driver MAC; the network interface may still be starting.
    uint8_t staMac[6]{};
    if(esp_wifi_get_mac(WIFI_IF_STA,staMac)!=ESP_OK) {problem="STA MAC read failed";return false;}
    Serial.printf("STA MAC for provisioning: %02X:%02X:%02X:%02X:%02X:%02X\n",
                  staMac[0],staMac[1],staMac[2],staMac[3],staMac[4],staMac[5]);
    if(hub) {Serial.print("Hotspot address: ");Serial.println(WiFi.softAPIP());}
    if(!secrets::PROVISIONED) {problem="Generate provisioning file with board MAC addresses";return false;}
    memcpy(peer,hub?secrets::NODE_MAC:secrets::HUB_MAC,6);
    queue=xQueueCreate(8,sizeof(Packet));
    if(!queue) {problem="Receive queue failed";return false;}
    active()=this;
    if(esp_now_init()!=ESP_OK || esp_now_set_pmk(secrets::PMK)!=ESP_OK) {problem="ESP NOW init failed";return false;}
    esp_now_peer_info_t entry{};
    memcpy(entry.peer_addr,peer,6);memcpy(entry.lmk,secrets::LMK,16);
    // Follow the current radio channel when the hub joins its internet router.
    entry.channel=0;entry.ifidx=WIFI_IF_STA;entry.encrypt=true;
    if(esp_now_add_peer(&entry)!=ESP_OK || esp_now_register_recv_cb(received)!=ESP_OK ||
       esp_now_register_send_cb(sent)!=ESP_OK) {problem="Encrypted peer setup failed";return false;}
    lastDeliveryAt=millis();lastSendAt=lastDeliveryAt;
    recovery.begin(lastDeliveryAt,secrets::CHANNEL);
    ready=true;problem="Ready";return true;
  }
  bool send(const Packet& p) {
    if(!ready)return false;
    lastSendAt=millis();
    return esp_now_send(peer,reinterpret_cast<const uint8_t*>(&p),sizeof(p))==ESP_OK;
  }
  bool needsRecovery() const {return ready && !isHub && recovery.overdue(millis(),lastDeliveryAt);}
  // Returns true after a channel change; the node then sends a fresh status probe.
  bool tick(bool allowScan=true) {
    if(!ready || isHub || uint32_t(millis()-lastSendAt)<200)return false;
    const uint8_t channel=recovery.next(millis(),lastDeliveryAt,allowScan);
    if(!channel)return false;
    if(esp_wifi_set_channel(channel,WIFI_SECOND_CHAN_NONE)!=ESP_OK){problem="Radio channel acquisition failed";return false;}
    problem="Acquiring hub radio channel";
    return true;
  }
  bool receive(Packet& p) {return ready && xQueueReceive(queue,&p,0)==pdTRUE;}
  const char* error() const {return problem.load();}
};
}
