// 语音前处理链（发送方向）：
//   麦克风 -> 100 Hz 高通(去直流/低频噪声) -> 回声消除(NLMS) -> 频谱降噪 + 啸叫陷波 -> 对端说话时的回声抑制
// 全部按 kFrameSamples 为一帧处理；降噪带 50% 重叠，输出比输入延迟一帧（16 ms）。
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "config.h"

struct VoiceStats {
  float micDb;     // 麦克风 RMS（dBFS）
  float outDb;     // 发送信号 RMS（dBFS）
  float erleDb;    // 回声抑制比：远端有声时 mic 能量 / 残余能量
  bool farActive;  // 对端正在说话（扬声器有声）
  int notches;     // 当前生效的啸叫陷波数
};

class HighPass {
 public:
  void init(float cutoffHz, float sampleRate);
  float run(float x);

 private:
  float b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
  float z1_ = 0, z2_ = 0;
};

class EchoCanceller {
 public:
  EchoCanceller();
  // mic 原地替换为残余信号；ref 是同一时刻写给扬声器的帧
  void process(float* mic, const float* ref);
  bool farActive() const { return farActive_; }
  float erleDb() const;

 private:
  static constexpr size_t kTaps = AEC_TAPS;
  static constexpr size_t kDelay = AEC_REF_DELAY;
  static constexpr size_t kHist = kFrameSamples + kDelay + kTaps - 1;

  float w_[kTaps];
  float hist_[kHist + 1];  // +1：滑动能量时读 p[kTaps]，delay 为 0 时会多读 1 个
  float micPow_ = 0, resPow_ = 0;
  int hang_ = 0;
  bool farActive_ = false;
};

class NoiseSuppressor {
 public:
  NoiseSuppressor();
  // 输入一帧，输出前一帧的降噪结果
  void process(const float* in, float* out);
  int notchCount() const;

 private:
  static constexpr size_t kN = kFrameSamples * 2;
  static constexpr size_t kBins = kFrameSamples + 1;
  static constexpr int kMaxNotches = 4;

  void fft(float* re, float* im, bool inverse) const;
  void detectHowl(const float* power, float frameRms);

  float window_[kN];
  float cosT_[kN / 2], sinT_[kN / 2];
  uint16_t bitrev_[kN];

  float in_[kN];
  float ola_[kFrameSamples];
  float noise_[kBins];
  float smooth_[kBins];
  float prevClean_[kBins];
  float gain_[kBins];
  int initFrames_ = 0;

  int howlBin_ = -1;
  int howlRun_ = 0;
  int notchBin_[kMaxNotches];
  int notchLeft_[kMaxNotches];
};

class VoiceProcessor {
 public:
  VoiceProcessor();
  // mic：已乘麦克风增益的浮点帧；ref：本帧写给扬声器的 PCM；out：待编码的 PCM
  void process(const float* mic, const int16_t* ref, int16_t* out);
  VoiceStats stats() const { return stats_; }

 private:
  HighPass hp_;
  EchoCanceller aec_;
  NoiseSuppressor ns_;
  float duck_ = 1.0f;
  bool prevFar_ = false;
  VoiceStats stats_{};
};
