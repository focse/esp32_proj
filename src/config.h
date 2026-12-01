// 全局配置：引脚、通信方式、音频参数。
// 所有 #ifndef 保护的宏都可以用 platformio.ini 的 build_flags（-DXXX=...）覆盖。
#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------------------
// 通信方式（编译期宏切换）：在 platformio.ini 的 build_flags 里改 -DCOMM_MODE=...
//   COMM_ESPNOW  ESP-NOW 广播，两块板无需路由器，延迟最低
//   COMM_UDP     WiFi STA + UDP，需要同一路由器；默认子网广播，可用 UDP_PEER_IP 改单播
//   COMM_MQTT    WiFi STA + MQTT，经 Broker 转发，可跨网段，延迟最高
// ---------------------------------------------------------------------------
#define COMM_ESPNOW 1
#define COMM_UDP 2
#define COMM_MQTT 3

#ifndef COMM_MODE
#define COMM_MODE COMM_ESPNOW
#endif

#if COMM_MODE != COMM_ESPNOW && COMM_MODE != COMM_UDP && COMM_MODE != COMM_MQTT
#error "COMM_MODE must be COMM_ESPNOW, COMM_UDP or COMM_MQTT"
#endif

// WiFi / MQTT 凭据放在 src/secrets.h（已被 .gitignore），模板见 secrets.example.h
#if __has_include("secrets.h")
#include "secrets.h"
#endif

#ifndef WIFI_SSID
#define WIFI_SSID "YOUR_WIFI_SSID"
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"
#endif

#ifndef ESPNOW_CHANNEL
#define ESPNOW_CHANNEL 1  // 两块板必须一致
#endif

#ifndef UDP_PORT
#define UDP_PORT 5004
#endif
// 定义 UDP_PEER_IP "192.168.1.50" 则单播到对端；不定义则广播
// #define UDP_PEER_IP "192.168.1.50"

#ifndef MQTT_BROKER_URI
#define MQTT_BROKER_URI "mqtt://broker.emqx.io:1883"
#endif
#ifndef MQTT_TOPIC
#define MQTT_TOPIC "nuaa/esp32/intercom/audio"  // 两块板必须一致；公共 Broker 请改成自己独有的主题
#endif
#ifndef MQTT_USERNAME
#define MQTT_USERNAME nullptr
#endif
#ifndef MQTT_PASSWORD
#define MQTT_PASSWORD nullptr
#endif

// ---------------------------------------------------------------------------
// 引脚（接线表见 README）
// ---------------------------------------------------------------------------
// INMP441 麦克风（I2S RX，L/R 接 GND = 左声道）
#ifndef PIN_MIC_WS
#define PIN_MIC_WS 4
#endif
#ifndef PIN_MIC_SCK
#define PIN_MIC_SCK 5
#endif
#ifndef PIN_MIC_SD
#define PIN_MIC_SD 6
#endif
#ifndef MIC_USE_RIGHT_CHANNEL
#define MIC_USE_RIGHT_CHANNEL 0  // L/R 脚接 3V3 时改 1
#endif

// MAX98357A 功放（I2S TX）
#ifndef PIN_SPK_DIN
#define PIN_SPK_DIN 7
#endif
#ifndef PIN_SPK_BCLK
#define PIN_SPK_BCLK 15
#endif
#ifndef PIN_SPK_LRC
#define PIN_SPK_LRC 16
#endif

// 三个按键：一端接引脚，另一端接 GND，使用内部上拉（按下为低电平）
#ifndef PIN_BTN_VOL_UP
#define PIN_BTN_VOL_UP 9
#endif
#ifndef PIN_BTN_VOL_DOWN
#define PIN_BTN_VOL_DOWN 10
#endif
#ifndef PIN_BTN_RESET
#define PIN_BTN_RESET 11
#endif

// 板上 WS2812（状态灯）。部分 v1.1 板子在 GPIO38，可用 -DPIN_RGB=38 覆盖
#ifndef PIN_RGB
#define PIN_RGB 48
#endif

// ---------------------------------------------------------------------------
// 音频参数
// ---------------------------------------------------------------------------
constexpr uint32_t kSampleRate = 16000;
constexpr size_t kFrameSamples = 256;  // 处理帧 = 16 ms，同时是 FFT 的 hop

#ifndef I2S_DMA_DESC_NUM
#define I2S_DMA_DESC_NUM 4
#endif
#ifndef I2S_DMA_FRAME_NUM
#define I2S_DMA_FRAME_NUM 128
#endif
// 扬声器 DMA 队列总深度（样本数）。写入的数据要经过这么久才真正播出，AEC 参考信号需据此对齐
constexpr size_t kSpkQueueSamples = I2S_DMA_DESC_NUM * I2S_DMA_FRAME_NUM;

#ifndef MIC_GAIN
#define MIC_GAIN 4.0f  // 麦克风数字增益（INMP441 灵敏度偏低，约 +12 dB）
#endif

// ---------------------------------------------------------------------------
// 编解码：Opus（定点版，参考小智 AI 的音频方案：16 kHz 单声道、VOIP 模式、低复杂度、DTX）
// ---------------------------------------------------------------------------
// Opus 帧时长（ms），一帧 = 一个网络包。可选 10 / 20 / 40 / 60。
// 小智为单向语音推流取 60 ms；双工对讲更看重延迟，ESP-NOW / UDP 取 20 ms，MQTT 消息速率受限取 60 ms
#ifndef CODEC_FRAME_MS
#if COMM_MODE == COMM_MQTT
#define CODEC_FRAME_MS 60
#else
#define CODEC_FRAME_MS 20
#endif
#endif
#ifndef CODEC_BITRATE
#define CODEC_BITRATE 24000  // bit/s，宽带语音足够清晰
#endif
#ifndef CODEC_COMPLEXITY
#define CODEC_COMPLEXITY 3  // 0~10，小智用 3（ESP32-S3 上编码耗时与音质的折中）
#endif
#ifndef CODEC_DTX
#define CODEC_DTX 1  // 静音时只发极小的包
#endif
#ifndef CODEC_FEC
#define CODEC_FEC 1  // 带内前向纠错：丢 1 包时可由下一包恢复
#endif
#ifndef CODEC_LOSS_PERC
#define CODEC_LOSS_PERC 10  // 告诉编码器预期丢包率（%），FEC 开启时有效
#endif

constexpr size_t kCodecFrameSamples = kSampleRate * CODEC_FRAME_MS / 1000;
static_assert(CODEC_FRAME_MS == 10 || CODEC_FRAME_MS == 20 || CODEC_FRAME_MS == 40 || CODEC_FRAME_MS == 60,
              "CODEC_FRAME_MS must be 10, 20, 40 or 60");

// 接收端预缓冲（抖动缓冲）目标时长，毫秒
#ifndef JITTER_TARGET_MS
#if COMM_MODE == COMM_MQTT
#define JITTER_TARGET_MS 240
#elif COMM_MODE == COMM_UDP
#define JITTER_TARGET_MS 96
#else
#define JITTER_TARGET_MS 64
#endif
#endif

// ---------------------------------------------------------------------------
// 降噪 / 防啸叫
// ---------------------------------------------------------------------------
#ifndef AEC_ENABLE
#define AEC_ENABLE 1  // 回声消除（NLMS 自适应滤波）
#endif
#ifndef AEC_TAPS
#define AEC_TAPS 512  // 滤波器长度（样本），必须是 4 的倍数；512 = 32 ms
#endif
#ifndef AEC_REF_DELAY
// 参考信号延迟（样本）。回声滞后 ≈ 扬声器 DMA 队列深度，再留 128 样本余量覆盖麦克风侧 DMA 抖动
#define AEC_REF_DELAY (kSpkQueueSamples - 128)
#endif
#ifndef AEC_MU
#define AEC_MU 0.3f  // NLMS 步长，0~1；越大收敛越快、对双讲越敏感
#endif

#ifndef NS_ENABLE
#define NS_ENABLE 1  // 频谱降噪（维纳增益 + 最小值噪声跟踪）
#endif
#ifndef NS_MAX_ATTEN_DB
#define NS_MAX_ATTEN_DB 18.0f  // 最大降噪量，越大越干净但越“空”
#endif

#ifndef DUCK_GAIN
#define DUCK_GAIN 0.25f  // 对端说话时发送端的残余衰减（0~1）；1.0 = 关闭回声抑制
#endif

#ifndef HOWL_GUARD_ENABLE
#define HOWL_GUARD_ENABLE 1  // 检测到持续窄带强音（啸叫）后自动陷波
#endif

// ---------------------------------------------------------------------------
// 音量按键
// ---------------------------------------------------------------------------
#ifndef VOLUME_STEPS
#define VOLUME_STEPS 10
#endif
#ifndef VOLUME_DEFAULT
#define VOLUME_DEFAULT 6
#endif

static_assert(AEC_TAPS % 4 == 0, "AEC_TAPS must be a multiple of 4");
