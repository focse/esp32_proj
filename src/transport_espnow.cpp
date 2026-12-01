#include "config.h"

#if COMM_MODE == COMM_ESPNOW

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#include "transport.h"

namespace {

const uint8_t kBroadcast[ESP_NOW_ETH_ALEN] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
bool gReady = false;

void onRecv(const esp_now_recv_info_t*, const uint8_t* data, int len) {
  if (len > 0) intercomOnReceive(data, static_cast<size_t>(len));
}

}  // namespace

const char* transportName() { return "ESP-NOW"; }

bool transportBegin() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.setSleep(false);  // 省电模式会让收发延迟抖动
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    log_e("esp_now_init failed");
    return false;
  }
  esp_now_register_recv_cb(onRecv);

  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, kBroadcast, ESP_NOW_ETH_ALEN);
  peer.channel = 0;  // 0 = 跟随当前信道
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) {
    log_e("esp_now_add_peer failed");
    return false;
  }
  gReady = true;
  return true;
}

void transportPoll() {}

bool transportReady() { return gReady; }

bool transportSend(const uint8_t* data, size_t len) {
  return gReady && esp_now_send(kBroadcast, data, len) == ESP_OK;
}

#endif  // COMM_MODE == COMM_ESPNOW
