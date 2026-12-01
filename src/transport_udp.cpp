#include "config.h"

#if COMM_MODE == COMM_UDP

#include <AsyncUDP.h>
#include <WiFi.h>

#include "transport.h"

namespace {

AsyncUDP gUdp;
bool gListening = false;
bool gBegun = false;

#ifdef UDP_PEER_IP
IPAddress gPeer;
#endif

}  // namespace

const char* transportName() { return "UDP"; }

bool transportBegin() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
#ifdef UDP_PEER_IP
  gPeer.fromString(UDP_PEER_IP);
#endif
  gBegun = true;
  return true;
}

void transportPoll() {
  if (!gBegun) return;
  if (WiFi.status() != WL_CONNECTED) {
    gListening = false;  // 重连后 IP 可能变化，重新监听
    return;
  }
  if (gListening) return;

  gUdp.close();
  if (gUdp.listen(UDP_PORT)) {
    gUdp.onPacket([](AsyncUDPPacket& packet) { intercomOnReceive(packet.data(), packet.length()); });
    gListening = true;
    log_i("udp listening on %s:%d", WiFi.localIP().toString().c_str(), UDP_PORT);
  }
}

bool transportReady() { return gListening; }

bool transportSend(const uint8_t* data, size_t len) {
  if (!gListening) return false;
#ifdef UDP_PEER_IP
  return gUdp.writeTo(data, len, gPeer, UDP_PORT) == len;
#else
  return gUdp.broadcastTo(const_cast<uint8_t*>(data), len, UDP_PORT) == len;
#endif
}

#endif  // COMM_MODE == COMM_UDP
