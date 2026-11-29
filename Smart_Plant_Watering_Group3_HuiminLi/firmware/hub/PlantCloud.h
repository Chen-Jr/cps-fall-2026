#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <mqtt_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <atomic>
#include <cstring>
#include <ctime>
#include "PlantCloudConfig.h"
#include "PlantCloudCa.h"

namespace plant {
struct CloudMessage {
  char payload[4096]{};
  bool retained = false;
  uint32_t receivedAt = 0;
};

// MQTT owns its network task. Only the Hub loop may execute queued commands.
class Cloud {
  QueueHandle_t commands_ = nullptr;
  esp_mqtt_client_handle_t client_ = nullptr;
  std::atomic<bool> connected_{false};
  std::atomic<const char*> problem_{"Cloud MQTT disabled"};
  std::atomic<int> subscription_{-1};
  bool enabled_ = false, wifiAttempted_ = false, clockStarted_ = false;
  bool wifiRetryPending_ = false;
  std::atomic<int> wifiReason_{0};
  uint32_t wifiAttemptAt_ = 0;
  String commandTopic_, availabilityTopic_, clientId_;
  CloudMessage inbound_{};

  static void event(void* context, esp_event_base_t, int32_t id, void* data) {
    static_cast<Cloud*>(context)->onEvent(static_cast<esp_mqtt_event_id_t>(id),
                                         static_cast<esp_mqtt_event_handle_t>(data));
  }
  void onEvent(esp_mqtt_event_id_t id, esp_mqtt_event_handle_t e) {
    if(id == MQTT_EVENT_CONNECTED) {
      problem_.store("MQTT subscribing");
      subscription_.store(esp_mqtt_client_subscribe(client_,commandTopic_.c_str(),1));
      if(subscription_.load()<0) problem_.store("MQTT subscribe failed");
    } else if(id == MQTT_EVENT_SUBSCRIBED && e->msg_id == subscription_.load()) {
      connected_.store(true);
      problem_.store("MQTT connected");
      esp_mqtt_client_enqueue(client_,availabilityTopic_.c_str(),"online",6,1,1,true);
    } else if(id == MQTT_EVENT_DISCONNECTED) {
      connected_.store(false);
      subscription_.store(-1);
      problem_.store("MQTT disconnected; reconnecting");
    } else if(id == MQTT_EVENT_ERROR) {
      connected_.store(false);
      problem_.store("MQTT connection failed; check credentials, TLS and network");
    } else if(id == MQTT_EVENT_DATA) {
      // Commands must arrive as one non-retained, bounded MQTT message.
      if(e->retain || e->current_data_offset != 0 || e->data_len <= 0 ||
         e->total_data_len != e->data_len || size_t(e->data_len)>=sizeof(CloudMessage::payload) ||
         e->topic_len != int(commandTopic_.length()) || !e->topic ||
         memcmp(e->topic,commandTopic_.c_str(),commandTopic_.length()) || !e->data ||
         memchr(e->data,'\0',size_t(e->data_len))) return;
      // Keep the 4 KB staging buffer off the MQTT task's stack.
      memset(&inbound_,0,sizeof(inbound_));
      memcpy(inbound_.payload,e->data,size_t(e->data_len));
      inbound_.receivedAt=millis();
      if(xQueueSend(commands_,&inbound_,0)!=pdTRUE)problem_.store("MQTT command queue full");
    }
  }
  void startMqtt() {
    esp_mqtt_client_config_t cfg{};
    cfg.broker.address.hostname=cloudconfig::MQTT_HOST;
    cfg.broker.address.port=cloudconfig::MQTT_PORT;
    cfg.broker.address.transport=MQTT_TRANSPORT_OVER_SSL;
    cfg.broker.verification.certificate=cloudconfig::CA_CERT;
    cfg.credentials.username=cloudconfig::MQTT_USERNAME;
    cfg.credentials.authentication.password=cloudconfig::MQTT_PASSWORD;
    cfg.credentials.client_id=clientId_.c_str();
    cfg.session.protocol_ver=MQTT_PROTOCOL_V_3_1_1;
    cfg.session.keepalive=30;
    cfg.session.last_will.topic=availabilityTopic_.c_str();
    cfg.session.last_will.msg="offline";
    cfg.session.last_will.msg_len=7;
    cfg.session.last_will.qos=1;
    cfg.session.last_will.retain=1;
    cfg.network.timeout_ms=5000;
    cfg.network.reconnect_timeout_ms=10000;
    cfg.task.priority=3;
    cfg.task.stack_size=7168;
    cfg.buffer.size=4608;
    cfg.buffer.out_size=2048;
    cfg.outbox.limit=32768;
    client_=esp_mqtt_client_init(&cfg);
    if(!client_) {enabled_=false;problem_.store("MQTT initialization failed");return;}
    if(esp_mqtt_client_register_event(client_,MQTT_EVENT_ANY,event,this)!=ESP_OK ||
       esp_mqtt_client_start(client_)!=ESP_OK) {
      esp_mqtt_client_destroy(client_);client_=nullptr;enabled_=false;
      problem_.store("MQTT task start failed");return;
    }
    problem_.store("MQTT connecting with TLS");
  }
public:
  bool begin() {
    if(commands_ || enabled_)return enabled_;
    if(!cloudconfig::ENABLED)return false;
    if(!cloudconfig::WIFI_SSID[0] || !cloudconfig::MQTT_HOST[0] ||
       !cloudconfig::MQTT_USERNAME[0] || !cloudconfig::MQTT_PASSWORD[0] ||
       cloudconfig::MQTT_PORT!=8883 || !cloudconfig::TOPIC_PREFIX[0] ||
       strchr(cloudconfig::TOPIC_PREFIX,'#') || strchr(cloudconfig::TOPIC_PREFIX,'+')) {
      problem_.store("Cloud configuration incomplete");return false;
    }
    commands_=xQueueCreate(4,sizeof(CloudMessage));
    if(!commands_){problem_.store("MQTT command queue allocation failed");return false;}
    commandTopic_=String(cloudconfig::TOPIC_PREFIX)+"/command";
    availabilityTopic_=String(cloudconfig::TOPIC_PREFIX)+"/availability";
    char id[32];snprintf(id,sizeof(id),"plant-hub-%012llx",(unsigned long long)ESP.getEfuseMac());
    clientId_=id;enabled_=true;problem_.store("Waiting for internet Wi-Fi");
    WiFi.setAutoReconnect(false);
    WiFi.onEvent([this](arduino_event_id_t,arduino_event_info_t info) {
      wifiReason_.store(info.wifi_sta_disconnected.reason);
    },ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    return true;
  }
  void tick() {
    if(!enabled_)return;
    const uint32_t now=millis();
    const int reason=wifiReason_.exchange(0);
    if(reason)Serial.printf("Cloud Wi-Fi disconnected: %d (%s)\n",reason,
      WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(reason)));
    if(WiFi.status()!=WL_CONNECTED) {
      connected_.store(false);
      if(!wifiAttempted_) {
        wifiAttempted_=true;wifiAttemptAt_=now;
        WiFi.begin(cloudconfig::WIFI_SSID,cloudconfig::WIFI_PASSWORD);
        problem_.store("Connecting internet Wi-Fi");
      } else if(wifiRetryPending_) {
        if(uint32_t(now-wifiAttemptAt_)>=250) {
          wifiRetryPending_=false;wifiAttemptAt_=now;
          const esp_err_t result=esp_wifi_connect();
          Serial.printf("Cloud Wi-Fi retry: %s\n",esp_err_to_name(result));
          problem_.store("Retrying internet Wi-Fi; inspect serial disconnect reason");
        }
      } else if(uint32_t(now-wifiAttemptAt_)>=30000) {
        // Cancel an unfinished attempt before reconnecting. Keep AP/STA mode,
        // paired ESP-NOW and saved credentials; never rewrite Wi-Fi config here.
        esp_wifi_disconnect();wifiRetryPending_=true;wifiAttemptAt_=now;
      }
      return;
    }
    wifiRetryPending_=false;wifiAttemptAt_=now;
    if(!clockStarted_) {
      configTime(0,0,"pool.ntp.org","time.google.com");clockStarted_=true;
    }
    // TLS certificate validity requires a synchronized wall clock.
    if(time(nullptr)<1700000000) {problem_.store("Waiting for network time for TLS");return;}
    if(!client_)startMqtt();
  }
  bool connected() const {return connected_.load();}
  const char* error() const {return problem_.load();}
  const char* topicPrefix() const {return cloudconfig::TOPIC_PREFIX;}
  bool receive(CloudMessage& message) {
    return commands_ && xQueueReceive(commands_,&message,0)==pdTRUE;
  }
  bool publish(const String& suffix,const String& payload,bool retain=false,int qos=0) {
    if(!connected() || !client_ || payload.length()>16384 ||
       (qos!=0 && qos!=1) || suffix.indexOf('#')>=0 || suffix.indexOf('+')>=0)return false;
    const String topic=String(cloudconfig::TOPIC_PREFIX)+"/"+suffix;
    return esp_mqtt_client_enqueue(client_,topic.c_str(),payload.c_str(),payload.length(),qos,
                                   retain?1:0,true)>=0;
  }
};
}
