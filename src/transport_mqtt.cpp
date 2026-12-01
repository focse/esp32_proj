#include "config.h"

#if COMM_MODE == COMM_MQTT

#include <WiFi.h>
#include <mqtt_client.h>

#include "transport.h"

namespace {

esp_mqtt_client_handle_t gClient = nullptr;
volatile bool gConnected = false;
bool gStarted = false;

void onMqttEvent(void*, esp_event_base_t, int32_t eventId, void* eventData) {
  auto* ev = static_cast<esp_mqtt_event_handle_t>(eventData);
  switch (static_cast<esp_mqtt_event_id_t>(eventId)) {
    case MQTT_EVENT_CONNECTED:
      esp_mqtt_client_subscribe_single(gClient, MQTT_TOPIC, 0);  // QoS 0：语音丢了就丢了，重传只会增加延迟
      gConnected = true;
      log_i("mqtt connected, topic %s", MQTT_TOPIC);
      break;
    case MQTT_EVENT_DISCONNECTED:
      gConnected = false;
      log_w("mqtt disconnected");
      break;
    case MQTT_EVENT_DATA:
      // 音频包远小于缓冲区，不会被分片；若出现分片直接丢弃
      if (ev->current_data_offset == 0 && ev->data_len == ev->total_data_len) {
        intercomOnReceive(reinterpret_cast<const uint8_t*>(ev->data), static_cast<size_t>(ev->data_len));
      }
      break;
    default:
      break;
  }
}

}  // namespace

const char* transportName() { return "MQTT"; }

bool transportBegin() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  esp_mqtt_client_config_t cfg = {};
  cfg.broker.address.uri = MQTT_BROKER_URI;
  cfg.credentials.username = MQTT_USERNAME;
  cfg.credentials.authentication.password = MQTT_PASSWORD;
  cfg.session.keepalive = 30;
  cfg.network.reconnect_timeout_ms = 2000;
  cfg.buffer.size = 1024;
  cfg.buffer.out_size = 1024;

  gClient = esp_mqtt_client_init(&cfg);
  if (gClient == nullptr) {
    log_e("esp_mqtt_client_init failed");
    return false;
  }
  esp_mqtt_client_register_event(gClient, static_cast<esp_mqtt_event_id_t>(ESP_EVENT_ANY_ID), onMqttEvent, nullptr);
  return true;
}

void transportPoll() {
  // WiFi 连上后才启动 MQTT，避免 DNS/连接失败刷屏；之后的断线重连由 esp-mqtt 自己处理
  if (gClient == nullptr || gStarted || WiFi.status() != WL_CONNECTED) return;
  if (esp_mqtt_client_start(gClient) == ESP_OK) gStarted = true;
}

bool transportReady() { return gConnected; }

bool transportSend(const uint8_t* data, size_t len) {
  if (!gConnected) return false;
  return esp_mqtt_client_publish(gClient, MQTT_TOPIC, reinterpret_cast<const char*>(data), static_cast<int>(len), 0, 0) >= 0;
}

#endif  // COMM_MODE == COMM_MQTT
