// 对讲机核心：音频任务（采集 -> 降噪/回声消除；播放）+ codec 任务（Opus 编解码）+ 网络任务。
#pragma once
#include <stdint.h>

#include "voice_dsp.h"

struct IntercomStats {
  uint32_t txPackets;
  uint32_t txBytes;      // 累计发送字节（含包头），用于估算平均码率
  uint32_t txFailed;     // 传输层发送失败 / 链路未就绪而丢弃
  uint32_t txDropped;    // 内部队列满而丢弃
  uint32_t rxPackets;
  uint32_t rxLost;       // 序号缺口推算出的丢包
  uint32_t rxLate;       // 乱序/重复而丢弃
  uint32_t rxInvalid;    // 格式不符 / 解码失败
  uint32_t underruns;
  uint32_t overflows;
  uint32_t jitterMs;     // 当前缓冲时长
  bool playing;          // 正在播放对端语音
  uint32_t frameAvgUs;   // 降噪/回声消除每帧耗时（预算 16000 us）
  uint32_t frameMaxUs;
  uint32_t encAvgUs;     // Opus 编码每帧耗时（预算 CODEC_FRAME_MS * 1000 us）
  uint32_t encMaxUs;
  uint32_t decAvgUs;     // Opus 解码每帧耗时
  uint32_t decMaxUs;
  VoiceStats voice;
};

bool intercomBegin();

void intercomVolumeStep(int delta);
int intercomVolume();

// 读取统计，并清零耗时统计的区间值
IntercomStats intercomStats();
bool intercomLinkReady();
bool intercomPlaying();
