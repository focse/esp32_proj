#include "intercom.h"

#include <esp_memory_utils.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <math.h>
#include <opus.h>
#include <string.h>

#include "audio_io.h"
#include "config.h"
#include "jitter_buffer.h"
#include "packet.h"
#include "transport.h"
#include "voice_dsp.h"

// 线程划分（实时性从高到低）：
//   audio（core 1, prio 6）  I2S 读写 + 降噪/回声消除；只做定长 DSP，不碰编解码，保证 16 ms 节拍
//   codec（core 0, prio 5）  Opus 编码（发送）/ 解码 + 丢包补偿（接收）
//   net  （core 0, prio 4）  把编码后的包交给传输层
namespace {

struct WirePacket {
  uint16_t len;
  uint8_t data[kMaxPacketBytes];
};

struct PcmBlock {
  int16_t s[kFrameSamples];
};

constexpr uint32_t kPeerTimeoutMs = 1000;  // 对端静默超过该时间，允许切换到新的对端
constexpr int kMaxConcealFrames = 6;

QueueHandle_t gTxQueue = nullptr;   // codec -> net
QueueHandle_t gRxQueue = nullptr;   // 传输层回调 -> codec
QueueHandle_t gPcmQueue = nullptr;  // audio -> codec

uint32_t gSelfId = 0;
volatile int gVolume = VOLUME_DEFAULT;

// 统计（各自只有一个写者，读端容忍瞬时不一致）
uint32_t gTxPackets = 0, gTxBytes = 0, gTxFailed = 0, gTxDropped = 0;
uint32_t gRxPackets = 0, gRxLost = 0, gRxLate = 0, gRxInvalid = 0;
uint32_t gFrameSumUs = 0, gFrameCount = 0, gFrameMaxUs = 0;
uint32_t gEncSumUs = 0, gEncCount = 0, gEncMaxUs = 0;
uint32_t gDecSumUs = 0, gDecCount = 0, gDecMaxUs = 0;
bool gPlaying = false;
uint32_t gJitterSamples = 0;
uint32_t gUnderruns = 0, gOverflows = 0;
VoiceStats gVoiceStats{};

JitterBuffer gJitter(JITTER_TARGET_MS * kSampleRate / 1000, 150 * kSampleRate / 1000);
float gPlayGain = 0;

// 以下只在 codec 任务里访问
OpusDecoder* gDecoder = nullptr;
uint32_t gPeer = 0;
bool gPeerValid = false;
uint32_t gLastRxMs = 0;
bool gHaveSeq = false;
uint16_t gExpectedSeq = 0;
int gLastFrameSamples = kCodecFrameSamples;
int16_t gDecodeBuf[kMaxDecodeSamples];

float volumeGain(int level) {
  const float x = static_cast<float>(level) / VOLUME_STEPS;
  return x * x;  // 平方曲线，听感上档位更均匀
}

void recordTime(uint32_t& sum, uint32_t& count, uint32_t& maxUs, uint32_t us) {
  sum += us;
  ++count;
  if (us > maxUs) maxUs = us;
}

int decodeFrame(const uint8_t* data, int len, int frameSamples, bool fec) {
  const uint32_t t0 = micros();
  const int n = opus_decode(gDecoder, data, len, gDecodeBuf, frameSamples, fec ? 1 : 0);
  recordTime(gDecSumUs, gDecCount, gDecMaxUs, micros() - t0);
  if (n > 0) gJitter.push(gDecodeBuf, static_cast<size_t>(n));
  return n;
}

void handlePacket(const WirePacket& pkt) {
  PacketHeader hdr;
  memcpy(&hdr, pkt.data, sizeof(hdr));
  if (pkt.len <= sizeof(PacketHeader) || hdr.magic != kPacketMagic) {
    ++gRxInvalid;
    return;
  }
  if (hdr.sender == gSelfId) return;  // UDP 广播 / MQTT 会回环自己的包

  const uint8_t* payload = pkt.data + sizeof(PacketHeader);
  const int payloadLen = pkt.len - static_cast<int>(sizeof(PacketHeader));
  const int frameSamples = opus_packet_get_nb_samples(payload, payloadLen, kSampleRate);
  if (frameSamples <= 0 || frameSamples > static_cast<int>(kMaxDecodeSamples)) {
    ++gRxInvalid;
    return;
  }

  const uint32_t now = millis();
  if (!gPeerValid || hdr.sender != gPeer) {
    if (gPeerValid && now - gLastRxMs < kPeerTimeoutMs) return;  // 一对一对讲：已有活跃对端时忽略第三方
    gPeer = hdr.sender;
    gPeerValid = true;
    gHaveSeq = false;
    opus_decoder_ctl(gDecoder, OPUS_RESET_STATE);
    gJitter.reset();
  }
  gLastRxMs = now;
  ++gRxPackets;

  if (gHaveSeq) {
    const int16_t diff = static_cast<int16_t>(hdr.seq - gExpectedSeq);
    if (diff < 0 && diff > -32) {
      ++gRxLate;
      return;
    }
    if (diff <= -32 || diff > kMaxConcealFrames) {  // 对端重启或长时间中断：重新同步
      if (diff > 0) gRxLost += diff;
      opus_decoder_ctl(gDecoder, OPUS_RESET_STATE);
      gJitter.reset();
    } else if (diff > 0) {
      gRxLost += diff;
      // 缺 diff 个包：前面的用 Opus PLC 外推，最后一个优先用本包携带的带内 FEC 恢复
      for (int m = 0; m < diff; ++m) {
        const bool useFec = CODEC_FEC && m == diff - 1;
        if (useFec) {
          decodeFrame(payload, payloadLen, frameSamples, true);
        } else {
          decodeFrame(nullptr, 0, gLastFrameSamples, false);
        }
      }
    }
  }
  gHaveSeq = true;
  gExpectedSeq = hdr.seq + 1;

  const int n = decodeFrame(payload, payloadLen, kMaxDecodeSamples, false);
  if (n > 0) {
    gLastFrameSamples = n;
  } else {
    ++gRxInvalid;
  }
}

// 取一帧并应用音量；返回的就是实际写给扬声器的数据，同时作为 AEC 的参考信号
void playbackFrame(int16_t* out) {
  gJitter.pop(out, kFrameSamples);
  gPlaying = gJitter.playing();
  gJitterSamples = gJitter.buffered();
  gUnderruns = gJitter.underruns();
  gOverflows = gJitter.overflows();

  const float target = volumeGain(gVolume);
  for (size_t i = 0; i < kFrameSamples; ++i) {
    gPlayGain += (target - gPlayGain) * 0.002f;  // 平滑音量变化，避免“咔哒”声
    float v = out[i] * gPlayGain;
    if (v > 32767.0f) v = 32767.0f;
    if (v < -32768.0f) v = -32768.0f;
    out[i] = static_cast<int16_t>(lrintf(v));
  }
}

VoiceProcessor gVoice;

void audioTask(void*) {
  float mic[kFrameSamples];
  int16_t ref[kFrameSamples];
  PcmBlock block;

  gPlayGain = volumeGain(gVolume);

  for (;;) {
    if (!audioIoReadMic(mic, kFrameSamples)) {
      log_e("mic read failed");
      continue;
    }

    // 先把要播放的帧写出去，让扬声器 DMA 队列时刻保持满，写入时刻不受后面处理耗时影响
    playbackFrame(ref);
    audioIoWriteSpeaker(ref, kFrameSamples);

    const uint32_t t0 = micros();
    gVoice.process(mic, ref, block.s);
    recordTime(gFrameSumUs, gFrameCount, gFrameMaxUs, micros() - t0);
    gVoiceStats = gVoice.stats();

    if (xQueueSend(gPcmQueue, &block, 0) != pdTRUE) ++gTxDropped;
  }
}

OpusEncoder* createEncoder() {
  int err = OPUS_OK;
  OpusEncoder* enc = opus_encoder_create(kSampleRate, 1, OPUS_APPLICATION_VOIP, &err);
  if (enc == nullptr || err != OPUS_OK) {
    log_e("opus_encoder_create failed: %d", err);
    return nullptr;
  }
  opus_encoder_ctl(enc, OPUS_SET_BITRATE(CODEC_BITRATE));
  opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(CODEC_COMPLEXITY));
  opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
  opus_encoder_ctl(enc, OPUS_SET_DTX(CODEC_DTX));
  opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(CODEC_FEC));
  opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(CODEC_LOSS_PERC));
  return enc;
}

void codecTask(void*) {
  OpusEncoder* encoder = createEncoder();
  int err = OPUS_OK;
  gDecoder = opus_decoder_create(kSampleRate, 1, &err);
  if (encoder == nullptr || gDecoder == nullptr) {
    log_e("opus init failed (decoder err %d), free heap %lu", err, static_cast<unsigned long>(ESP.getFreeHeap()));
    vTaskDelete(nullptr);
    return;
  }
  // 编解码器状态约 55 KB，远超 malloc 的「始终用内部 RAM」门限（CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096），
  // 因此默认落在 PSRAM。这里打印实际位置，便于确认是否被 PSRAM 拖慢
  log_i("opus ready: %d ms frame, %d bit/s, complexity %d, encoder %d B in %s, decoder %d B in %s, free heap %lu",
        CODEC_FRAME_MS, CODEC_BITRATE, CODEC_COMPLEXITY, opus_encoder_get_size(1),
        esp_ptr_external_ram(encoder) ? "PSRAM" : "internal", opus_decoder_get_size(1),
        esp_ptr_external_ram(gDecoder) ? "PSRAM" : "internal", static_cast<unsigned long>(ESP.getFreeHeap()));

  static int16_t acc[kCodecFrameSamples + kFrameSamples];
  size_t accCount = 0;
  uint16_t seq = 0;

  for (;;) {
    // 接收优先：先清空收包队列，再等待发送方向的下一块 PCM（最多 2 ms）
    WirePacket rx;
    while (xQueueReceive(gRxQueue, &rx, 0) == pdTRUE) handlePacket(rx);

    PcmBlock block;
    if (xQueueReceive(gPcmQueue, &block, pdMS_TO_TICKS(2)) != pdTRUE) continue;
    memcpy(acc + accCount, block.s, sizeof(block.s));
    accCount += kFrameSamples;

    while (accCount >= kCodecFrameSamples) {
      WirePacket pkt;
      uint8_t* payload = pkt.data + sizeof(PacketHeader);
      const uint32_t t0 = micros();
      const int n = opus_encode(encoder, acc, kCodecFrameSamples, payload, kMaxOpusBytes);
      recordTime(gEncSumUs, gEncCount, gEncMaxUs, micros() - t0);

      accCount -= kCodecFrameSamples;
      memmove(acc, acc + kCodecFrameSamples, accCount * sizeof(int16_t));

      if (n <= 0) {
        log_e("opus_encode failed: %d", n);
        continue;
      }
      const PacketHeader hdr = {kPacketMagic, 0, seq++, gSelfId};
      memcpy(pkt.data, &hdr, sizeof(hdr));
      pkt.len = static_cast<uint16_t>(sizeof(hdr) + n);
      if (xQueueSend(gTxQueue, &pkt, 0) != pdTRUE) ++gTxDropped;
    }
  }
}

void netTask(void*) {
  if (!transportBegin()) log_e("transport %s begin failed", transportName());

  WirePacket pkt;
  uint32_t lastPoll = 0;
  for (;;) {
    if (xQueueReceive(gTxQueue, &pkt, pdMS_TO_TICKS(10)) == pdTRUE) {
      if (transportSend(pkt.data, pkt.len)) {
        ++gTxPackets;
        gTxBytes += pkt.len;
      } else {
        ++gTxFailed;
      }
    }
    const uint32_t now = millis();
    if (now - lastPoll >= 100) {
      lastPoll = now;
      transportPoll();
    }
  }
}

}  // namespace

void intercomOnReceive(const uint8_t* data, size_t len) {
  if (gRxQueue == nullptr) return;
  if (len <= sizeof(PacketHeader) || len > kMaxPacketBytes) {
    ++gRxInvalid;
    return;
  }
  WirePacket pkt;
  pkt.len = static_cast<uint16_t>(len);
  memcpy(pkt.data, data, len);
  xQueueSend(gRxQueue, &pkt, 0);  // 满了就丢：宁可丢包也不能阻塞网络任务
}

bool intercomBegin() {
  gSelfId = static_cast<uint32_t>(ESP.getEfuseMac() >> 16);  // 取 MAC 后 4 字节（前 3 字节是厂商前缀）

  gTxQueue = xQueueCreate(8, sizeof(WirePacket));
  gRxQueue = xQueueCreate(16, sizeof(WirePacket));
  gPcmQueue = xQueueCreate(16, sizeof(PcmBlock));
  if (gTxQueue == nullptr || gRxQueue == nullptr || gPcmQueue == nullptr || !gJitter.begin()) {
    log_e("queue alloc failed");
    return false;
  }
  if (!audioIoBegin()) return false;

  // Opus 的 SILK/CELT 用 alloca 在栈上开大块临时缓冲，codec 任务栈要给足
  xTaskCreatePinnedToCore(codecTask, "codec", 32768, nullptr, 5, nullptr, 0);
  xTaskCreatePinnedToCore(netTask, "net", 6144, nullptr, 4, nullptr, 0);
  xTaskCreatePinnedToCore(audioTask, "audio", 16384, nullptr, 6, nullptr, 1);
  return true;
}

void intercomVolumeStep(int delta) {
  int v = gVolume + delta;
  if (v < 0) v = 0;
  if (v > VOLUME_STEPS) v = VOLUME_STEPS;
  gVolume = v;
}

int intercomVolume() { return gVolume; }

bool intercomLinkReady() { return transportReady(); }

bool intercomPlaying() { return gPlaying; }

IntercomStats intercomStats() {
  IntercomStats s{};
  s.txPackets = gTxPackets;
  s.txBytes = gTxBytes;
  s.txFailed = gTxFailed;
  s.txDropped = gTxDropped;
  s.rxPackets = gRxPackets;
  s.rxLost = gRxLost;
  s.rxLate = gRxLate;
  s.rxInvalid = gRxInvalid;
  s.underruns = gUnderruns;
  s.overflows = gOverflows;
  s.jitterMs = gJitterSamples * 1000 / kSampleRate;
  s.playing = gPlaying;
  s.voice = gVoiceStats;

  const uint32_t frames = gFrameCount, encs = gEncCount, decs = gDecCount;
  s.frameAvgUs = frames ? gFrameSumUs / frames : 0;
  s.frameMaxUs = gFrameMaxUs;
  s.encAvgUs = encs ? gEncSumUs / encs : 0;
  s.encMaxUs = gEncMaxUs;
  s.decAvgUs = decs ? gDecSumUs / decs : 0;
  s.decMaxUs = gDecMaxUs;

  gFrameSumUs = gFrameCount = gFrameMaxUs = 0;
  gEncSumUs = gEncCount = gEncMaxUs = 0;
  gDecSumUs = gDecCount = gDecMaxUs = 0;
  return s;
}
