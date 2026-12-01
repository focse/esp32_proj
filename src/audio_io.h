// I2S 音频输入输出：INMP441 麦克风（I2S_NUM_0 RX）+ MAX98357A 功放（I2S_NUM_1 TX）。
#pragma once
#include <stddef.h>
#include <stdint.h>

bool audioIoBegin();

// 阻塞读取 n 个样本，已转为 16 位量级并乘以 MIC_GAIN。成功返回 true
bool audioIoReadMic(float* mic, size_t n);

// 写 n 个单声道样本到扬声器（内部复制到左右声道）
bool audioIoWriteSpeaker(const int16_t* mono, size_t n);
