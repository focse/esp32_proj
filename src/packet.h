// 三种传输方式共用的音频包格式（小端）：8 字节包头 + 一个 Opus 帧。
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "config.h"

constexpr uint8_t kPacketMagic = 0xA8;  // 过滤同信道/同主题上的无关数据

struct __attribute__((packed)) PacketHeader {
  uint8_t magic;
  uint8_t reserved;
  uint16_t seq;     // 包序号，每包 +1，用于丢包/乱序判断
  uint32_t sender;  // 发送端 ID，用于过滤自己发出的包（UDP 广播 / MQTT 会回环）
};

static_assert(sizeof(PacketHeader) == 8, "unexpected PacketHeader layout");

// 单个 Opus 帧的上限。ESP-NOW v1 单包最多 250 字节，编码器会被限制在此长度内
#if COMM_MODE == COMM_ESPNOW
constexpr size_t kMaxOpusBytes = 250 - sizeof(PacketHeader);
#else
constexpr size_t kMaxOpusBytes = 400;
#endif
constexpr size_t kMaxPacketBytes = sizeof(PacketHeader) + kMaxOpusBytes;

// 解码缓冲：Opus 单包最长 120 ms
constexpr size_t kMaxDecodeSamples = kSampleRate * 120 / 1000;
