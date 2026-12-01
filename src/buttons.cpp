#include "buttons.h"

#include <Arduino.h>

#include "config.h"
#include "intercom.h"

namespace {

constexpr uint32_t kDebounceMs = 30;
constexpr uint32_t kRepeatDelayMs = 400;   // 按住多久开始连发
constexpr uint32_t kRepeatPeriodMs = 150;  // 连发间隔

enum class Action { VolUp, VolDown, Reset };

struct Button {
  uint8_t pin;
  Action action;
  bool stable;           // 去抖后的状态，true = 按下
  bool lastRaw;
  uint32_t rawChangedMs;
  uint32_t nextRepeatMs;
};

Button gButtons[] = {
    {PIN_BTN_VOL_UP, Action::VolUp, false, false, 0, 0},
    {PIN_BTN_VOL_DOWN, Action::VolDown, false, false, 0, 0},
    {PIN_BTN_RESET, Action::Reset, false, false, 0, 0},
};

void trigger(Action action) {
  switch (action) {
    case Action::VolUp:
    case Action::VolDown: {
      const int before = intercomVolume();
      intercomVolumeStep(action == Action::VolUp ? 1 : -1);
      if (intercomVolume() != before) Serial.printf("volume %d/%d\n", intercomVolume(), VOLUME_STEPS);
      break;
    }
    case Action::Reset:
      Serial.println("reset button pressed, restarting...");
      Serial.flush();
      ESP.restart();
      break;
  }
}

}  // namespace

void buttonsBegin() {
  for (Button& b : gButtons) {
    pinMode(b.pin, INPUT_PULLUP);
    // 开机时已被按住（或引脚被短接到 GND）：视为已处理，松开前不触发，避免 RESET 键造成重启循环
    if (digitalRead(b.pin) == LOW) {
      b.stable = b.lastRaw = true;
      b.nextRepeatMs = UINT32_MAX;
    }
  }
}

void buttonsPoll() {
  const uint32_t now = millis();
  for (Button& b : gButtons) {
    const bool raw = digitalRead(b.pin) == LOW;
    if (raw != b.lastRaw) {
      b.lastRaw = raw;
      b.rawChangedMs = now;
    }
    if (raw != b.stable && now - b.rawChangedMs >= kDebounceMs) {
      b.stable = raw;
      if (b.stable) {
        trigger(b.action);
        b.nextRepeatMs = now + kRepeatDelayMs;
      }
    }
    // 只有音量键支持按住连发；RESET 触发后设备已重启，不会走到这里
    if (b.stable && b.action != Action::Reset && now >= b.nextRepeatMs) {
      trigger(b.action);
      b.nextRepeatMs = now + kRepeatPeriodMs;
    }
  }
}
