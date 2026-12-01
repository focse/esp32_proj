#include "audio_io.h"

#include <driver/i2s_std.h>

#include "config.h"

namespace {

i2s_chan_handle_t gRx = nullptr;
i2s_chan_handle_t gTx = nullptr;

int32_t gRxRaw[kFrameSamples * 2];   // 32 位立体声：[左, 右, 左, 右...]
int16_t gTxStereo[kFrameSamples * 2];

bool check(esp_err_t err, const char* what) {
  if (err == ESP_OK) return true;
  log_e("%s failed: %s", what, esp_err_to_name(err));
  return false;
}

i2s_chan_config_t channelConfig(i2s_port_t port) {
  i2s_chan_config_t cfg = I2S_CHANNEL_DEFAULT_CONFIG(port, I2S_ROLE_MASTER);
  cfg.dma_desc_num = I2S_DMA_DESC_NUM;
  cfg.dma_frame_num = I2S_DMA_FRAME_NUM;
  cfg.auto_clear_after_cb = true;  // 队列空时自动输出静音，不重复上一段数据
  return cfg;
}

}  // namespace

bool audioIoBegin() {
  // 两个 I2S 外设各用一组独立引脚，且同为 16 kHz、同一时钟源，不会相互漂移
  i2s_chan_config_t rxChan = channelConfig(I2S_NUM_0);
  if (!check(i2s_new_channel(&rxChan, nullptr, &gRx), "i2s rx channel")) return false;

  i2s_std_config_t rxCfg = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
      .gpio_cfg = {.mclk = I2S_GPIO_UNUSED,
                   .bclk = static_cast<gpio_num_t>(PIN_MIC_SCK),
                   .ws = static_cast<gpio_num_t>(PIN_MIC_WS),
                   .dout = I2S_GPIO_UNUSED,
                   .din = static_cast<gpio_num_t>(PIN_MIC_SD),
                   .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false}},
  };
  if (!check(i2s_channel_init_std_mode(gRx, &rxCfg), "i2s rx init")) return false;

  i2s_chan_config_t txChan = channelConfig(I2S_NUM_1);
  if (!check(i2s_new_channel(&txChan, &gTx, nullptr), "i2s tx channel")) return false;

  i2s_std_config_t txCfg = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
      .gpio_cfg = {.mclk = I2S_GPIO_UNUSED,
                   .bclk = static_cast<gpio_num_t>(PIN_SPK_BCLK),
                   .ws = static_cast<gpio_num_t>(PIN_SPK_LRC),
                   .dout = static_cast<gpio_num_t>(PIN_SPK_DIN),
                   .din = I2S_GPIO_UNUSED,
                   .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false}},
  };
  if (!check(i2s_channel_init_std_mode(gTx, &txCfg), "i2s tx init")) return false;

  if (!check(i2s_channel_enable(gTx), "i2s tx enable")) return false;

  // 预装满整个 DMA 队列的静音：此后每帧写入都恰好补充刚播完的一帧，
  // “写入 -> 播出”的延迟恒等于 kSpkQueueSamples，AEC 参考信号据此对齐
  memset(gTxStereo, 0, sizeof(gTxStereo));
  for (size_t queued = 0; queued < kSpkQueueSamples; queued += kFrameSamples) {
    size_t written = 0;
    const size_t n = min(kFrameSamples, kSpkQueueSamples - queued);
    if (!check(i2s_channel_write(gTx, gTxStereo, n * 4, &written, 100), "i2s tx preload")) return false;
  }

  return check(i2s_channel_enable(gRx), "i2s rx enable");
}

bool audioIoReadMic(float* mic, size_t n) {
  size_t got = 0;
  if (i2s_channel_read(gRx, gRxRaw, n * 8, &got, 200) != ESP_OK || got != n * 8) return false;

  constexpr float kScale = MIC_GAIN / 65536.0f;  // 24 位数据左对齐在 32 位里，高 16 位即 16 位量级
  for (size_t i = 0; i < n; ++i) {
    const int32_t raw = gRxRaw[i * 2 + (MIC_USE_RIGHT_CHANNEL ? 1 : 0)];
    float v = static_cast<float>(raw) * kScale;
    if (v > 32767.0f) v = 32767.0f;
    if (v < -32768.0f) v = -32768.0f;
    mic[i] = v;
  }
  return true;
}

bool audioIoWriteSpeaker(const int16_t* mono, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    gTxStereo[i * 2] = mono[i];
    gTxStereo[i * 2 + 1] = mono[i];
  }
  size_t written = 0;
  return i2s_channel_write(gTx, gTxStereo, n * 4, &written, 100) == ESP_OK;
}
