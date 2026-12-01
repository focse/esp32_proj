// ESP32-S3 双工对讲机：INMP441 麦克风 + MAX98357A 功放，
// 通信方式由 COMM_MODE 宏选择（ESP-NOW / UDP / MQTT，见 config.h 与 platformio.ini）。
//
// 串口监视器（115200）每 2 s 输出一行统计，状态灯含义：
//   红色慢闪  链路未就绪（WiFi / Broker 未连上）    绿色  链路就绪，待机
//   蓝色      正在播放对端语音                      红色快闪  音频初始化失败
#include <Arduino.h>

#include "buttons.h"
#include "config.h"
#include "intercom.h"
#include "packet.h"
#include "transport.h"

namespace {

constexpr uint32_t kStatsMs = 2000;
constexpr uint32_t kLedMs = 50;
constexpr uint8_t kLedLevel = 40;  // WS2812 很亮，40/255 已足够

void printIdentityCard() {
  Serial.printf("chip  %s rev %d, %d cores @ %lu MHz, flash %lu MB, psram %lu MB\n", ESP.getChipModel(),
                ESP.getChipRevision(), ESP.getChipCores(), static_cast<unsigned long>(ESP.getCpuFreqMHz()),
                static_cast<unsigned long>(ESP.getFlashChipSize() / (1024 * 1024)),
                static_cast<unsigned long>(ESP.getPsramSize() / (1024 * 1024)));
  Serial.printf("mode  %s, %lu Hz, opus %d ms frame, %d bit/s, complexity %d, dtx %d, fec %d, jitter %d ms\n",
                transportName(), static_cast<unsigned long>(kSampleRate), CODEC_FRAME_MS, CODEC_BITRATE,
                CODEC_COMPLEXITY, CODEC_DTX, CODEC_FEC, JITTER_TARGET_MS);
  Serial.printf("pins  mic WS%d SCK%d SD%d | spk DIN%d BCLK%d LRC%d | btn vol+ %d vol- %d reset %d\n", PIN_MIC_WS,
                PIN_MIC_SCK, PIN_MIC_SD, PIN_SPK_DIN, PIN_SPK_BCLK, PIN_SPK_LRC, PIN_BTN_VOL_UP, PIN_BTN_VOL_DOWN,
                PIN_BTN_RESET);
}

void printStats() {
  const IntercomStats s = intercomStats();
  auto ul = [](uint32_t v) { return static_cast<unsigned long>(v); };
  Serial.printf("[%s %s] vol %d/%d | tx %lu (avg %lu B, fail %lu drop %lu) rx %lu (lost %lu late %lu bad %lu) | "
                "jitter %lu ms %s under %lu over %lu | mic %.0f out %.0f dBFS erle %.1f dB far %d notch %d | "
                "us: dsp %lu/%lu enc %lu/%lu dec %lu/%lu (avg/max) | heap %lu KB\n",
                transportName(), intercomLinkReady() ? "up" : "down", intercomVolume(), VOLUME_STEPS,
                ul(s.txPackets), ul(s.txPackets ? s.txBytes / s.txPackets : 0), ul(s.txFailed), ul(s.txDropped),
                ul(s.rxPackets), ul(s.rxLost), ul(s.rxLate), ul(s.rxInvalid), ul(s.jitterMs),
                s.playing ? "play" : "idle", ul(s.underruns), ul(s.overflows), s.voice.micDb, s.voice.outDb,
                s.voice.erleDb, s.voice.farActive, s.voice.notches, ul(s.frameAvgUs), ul(s.frameMaxUs),
                ul(s.encAvgUs), ul(s.encMaxUs), ul(s.decAvgUs), ul(s.decMaxUs), ul(ESP.getFreeHeap() / 1024));
}

void updateLed(uint32_t now) {
  if (!intercomLinkReady()) {
    rgbLedWrite(PIN_RGB, (now / 500) % 2 ? kLedLevel : 0, 0, 0);
  } else if (intercomPlaying()) {
    rgbLedWrite(PIN_RGB, 0, 0, kLedLevel);
  } else {
    rgbLedWrite(PIN_RGB, 0, kLedLevel / 4, 0);
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1500);  // 等串口监视器挂上，避免丢掉第一行

  Serial.println("hello nuaa...");
  buttonsBegin();

  if (!intercomBegin()) {
    Serial.println("error audio/intercom init failed, check wiring and the log above");
    for (;;) {
      rgbLedWrite(PIN_RGB, (millis() / 150) % 2 ? kLedLevel : 0, 0, 0);
      delay(50);
    }
  }
  printIdentityCard();
}

void loop() {
  static uint32_t lastStats = 0, lastLed = 0;
  const uint32_t now = millis();

  buttonsPoll();

  if (now - lastLed >= kLedMs) {
    lastLed = now;
    updateLed(now);
  }
  if (now - lastStats >= kStatsMs) {
    lastStats = now;
    printStats();
  }
  delay(5);
}
