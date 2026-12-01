#include "voice_dsp.h"

#include <math.h>
#include <string.h>

namespace {

constexpr float kPi = 3.14159265358979f;

// 远端“有声”判据：对齐参考帧的均方 > 50²（约 -56 dBFS）
constexpr float kFarMeanSquare = 50.0f * 50.0f;
constexpr int kFarHangFrames = 6;  // 远端停止后继续抑制约 96 ms，覆盖混响拖尾

// 降噪参数
constexpr int kNsInitFrames = 20;          // 开机前 ~320 ms 假定为纯噪声，用来初始化噪声谱
constexpr float kNsSmooth = 0.7f;          // 功率谱时间平滑
constexpr float kNsRiseFactor = 1.0025f;   // 噪声估计向上爬升速率（每帧）
constexpr float kNsFallRate = 0.15f;       // 噪声估计向下跟踪速率
constexpr float kNsBias = 1.5f;            // 最小值跟踪偏低，乘上偏置补偿
constexpr float kNsDdAlpha = 0.92f;        // decision-directed 先验信噪比平滑
constexpr float kNsNoiseFloor = 1.0f;

// 啸叫检测
constexpr float kHowlMinRms = 1500.0f;     // 小声的窄带信号不算啸叫
constexpr float kHowlPeakRatio = 60.0f;    // 峰值 bin 功率 / 平均功率
constexpr int kHowlFrames = 8;             // 同一频点持续 ~128 ms
constexpr int kHowlHoldFrames = 190;       // 陷波保持 ~3 s
constexpr float kNotchGain = 0.03f;        // 陷波深度（约 -30 dB）

inline float dot(const float* a, const float* b, size_t n) {
  float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
  for (size_t i = 0; i < n; i += 4) {
    s0 += a[i] * b[i];
    s1 += a[i + 1] * b[i + 1];
    s2 += a[i + 2] * b[i + 2];
    s3 += a[i + 3] * b[i + 3];
  }
  return (s0 + s1) + (s2 + s3);
}

inline float toDb(float meanSquare) { return 10.0f * log10f(meanSquare + 1e-9f); }

// 以 int16 满量程为 0 dBFS
inline float rmsDbFs(const float* x, size_t n) {
  float s = 0;
  for (size_t i = 0; i < n; ++i) s += x[i] * x[i];
  return toDb(s / n / (32768.0f * 32768.0f));
}

}  // namespace

// ---------------------------------------------------------------------------
void HighPass::init(float cutoffHz, float sampleRate) {
  const float w0 = 2.0f * kPi * cutoffHz / sampleRate;
  const float c = cosf(w0);
  const float alpha = sinf(w0) / (2.0f * 0.70710678f);  // Butterworth, Q = 1/sqrt(2)
  const float a0 = 1.0f + alpha;
  b0_ = (1.0f + c) / 2.0f / a0;
  b1_ = -(1.0f + c) / a0;
  b2_ = b0_;
  a1_ = -2.0f * c / a0;
  a2_ = (1.0f - alpha) / a0;
  z1_ = z2_ = 0;
}

float HighPass::run(float x) {
  const float y = b0_ * x + z1_;
  z1_ = b1_ * x - a1_ * y + z2_;
  z2_ = b2_ * x - a2_ * y;
  return y;
}

// ---------------------------------------------------------------------------
EchoCanceller::EchoCanceller() {
  memset(w_, 0, sizeof(w_));
  memset(hist_, 0, sizeof(hist_));
}

float EchoCanceller::erleDb() const { return toDb(micPow_ + 1.0f) - toDb(resPow_ + 1.0f); }

void EchoCanceller::process(float* mic, const float* ref) {
  memmove(hist_, hist_ + kFrameSamples, (kHist - kFrameSamples) * sizeof(float));
  memcpy(hist_ + kHist - kFrameSamples, ref, kFrameSamples * sizeof(float));

  // mic[i] 对应的参考窗口是 hist_[i .. i+kTaps-1]，其中 hist_[i+kTaps-1] 是滞后 kDelay 的参考样本
  float aligned = 0;
  for (size_t i = 0; i < kFrameSamples; ++i) {
    const float r = hist_[i + kTaps - 1];
    aligned += r * r;
  }
  if (aligned / kFrameSamples > kFarMeanSquare) {
    hang_ = kFarHangFrames;
  } else if (hang_ > 0) {
    --hang_;
  }
  farActive_ = hang_ > 0;

#if AEC_ENABLE
  float energy = 0;
  for (size_t m = 0; m < kTaps; ++m) energy += hist_[m] * hist_[m];
  const float adaptEnergy = kFarMeanSquare * kTaps;

  float micPow = 0, resPow = 0;
  for (size_t i = 0; i < kFrameSamples; ++i) {
    const float* p = hist_ + i;
    const float e = mic[i] - dot(w_, p, kTaps);

    // 参考信号几乎静音时不更新，避免权重被噪声带偏
    if (energy > adaptEnergy) {
      const float g = AEC_MU * e / (energy + 1.0f);
      for (size_t m = 0; m < kTaps; ++m) w_[m] += g * p[m];
    }
    energy += p[kTaps] * p[kTaps] - p[0] * p[0];
    if (energy < 0) energy = 0;

    micPow += mic[i] * mic[i];
    resPow += e * e;
    mic[i] = e;
  }

  if (farActive_) {  // ERLE 只在远端有声时统计才有意义
    micPow_ += 0.1f * (micPow / kFrameSamples - micPow_);
    resPow_ += 0.1f * (resPow / kFrameSamples - resPow_);
  }
#endif
}

// ---------------------------------------------------------------------------
NoiseSuppressor::NoiseSuppressor() {
  for (size_t i = 0; i < kN; ++i) {
    window_[i] = sinf(kPi * i / kN);  // 周期 sqrt-Hann：分析/综合各乘一次，50% 重叠下 w² 之和为 1
  }
  for (size_t i = 0; i < kN / 2; ++i) {
    cosT_[i] = cosf(2.0f * kPi * i / kN);
    sinT_[i] = sinf(2.0f * kPi * i / kN);
  }
  for (size_t i = 0; i < kN; ++i) {
    uint16_t r = 0;
    size_t v = i;
    for (size_t n = kN; n > 1; n >>= 1) {
      r = static_cast<uint16_t>((r << 1) | (v & 1));
      v >>= 1;
    }
    bitrev_[i] = r;
  }
  memset(in_, 0, sizeof(in_));
  memset(ola_, 0, sizeof(ola_));
  memset(noise_, 0, sizeof(noise_));
  memset(smooth_, 0, sizeof(smooth_));
  memset(prevClean_, 0, sizeof(prevClean_));
  for (int i = 0; i < kMaxNotches; ++i) {
    notchBin_[i] = 0;
    notchLeft_[i] = 0;
  }
  for (size_t k = 0; k < kBins; ++k) gain_[k] = 1.0f;
}

int NoiseSuppressor::notchCount() const {
  int n = 0;
  for (int i = 0; i < kMaxNotches; ++i) n += notchLeft_[i] > 0;
  return n;
}

void NoiseSuppressor::fft(float* re, float* im, bool inverse) const {
  if (inverse) {
    for (size_t i = 0; i < kN; ++i) im[i] = -im[i];
  }
  for (size_t i = 0; i < kN; ++i) {
    const size_t j = bitrev_[i];
    if (j > i) {
      const float tr = re[i], ti = im[i];
      re[i] = re[j];
      im[i] = im[j];
      re[j] = tr;
      im[j] = ti;
    }
  }
  for (size_t len = 2; len <= kN; len <<= 1) {
    const size_t half = len / 2;
    const size_t step = kN / len;
    for (size_t i = 0; i < kN; i += len) {
      for (size_t j = 0; j < half; ++j) {
        const float wr = cosT_[j * step];
        const float wi = -sinT_[j * step];
        const size_t u = i + j, v = u + half;
        const float tr = re[v] * wr - im[v] * wi;
        const float ti = re[v] * wi + im[v] * wr;
        re[v] = re[u] - tr;
        im[v] = im[u] - ti;
        re[u] += tr;
        im[u] += ti;
      }
    }
  }
  if (inverse) {
    const float s = 1.0f / kN;
    for (size_t i = 0; i < kN; ++i) {
      re[i] *= s;
      im[i] = -im[i] * s;
    }
  }
}

void NoiseSuppressor::detectHowl(const float* power, float frameRms) {
  constexpr size_t kFirstBin = 8;  // 跳过 250 Hz 以下
  size_t peak = kFirstBin;
  float peakPow = 0, sum = 0;
  for (size_t k = kFirstBin; k < kBins - 1; ++k) {
    sum += power[k];
    if (power[k] > peakPow) {
      peakPow = power[k];
      peak = k;
    }
  }
  const float mean = sum / (kBins - 1 - kFirstBin);
  const bool tonal = frameRms > kHowlMinRms && peakPow > kHowlPeakRatio * mean;

  if (!tonal) {
    howlBin_ = -1;
    howlRun_ = 0;
    return;
  }
  if (howlBin_ >= 0 && abs(static_cast<int>(peak) - howlBin_) <= 1) {
    ++howlRun_;
  } else {
    howlRun_ = 1;
  }
  howlBin_ = static_cast<int>(peak);

  if (howlRun_ < kHowlFrames) return;

  int slot = 0;
  for (int i = 0; i < kMaxNotches; ++i) {
    if (notchLeft_[i] > 0 && abs(notchBin_[i] - howlBin_) <= 2) {
      slot = i;
      break;
    }
    if (notchLeft_[i] < notchLeft_[slot]) slot = i;
  }
  notchBin_[slot] = howlBin_;
  notchLeft_[slot] = kHowlHoldFrames;
}

void NoiseSuppressor::process(const float* in, float* out) {
  float re[kN], im[kN], power[kBins];

  memmove(in_, in_ + kFrameSamples, kFrameSamples * sizeof(float));
  memcpy(in_ + kFrameSamples, in, kFrameSamples * sizeof(float));
  for (size_t i = 0; i < kN; ++i) {
    re[i] = in_[i] * window_[i];
    im[i] = 0;
  }
  fft(re, im, false);
  for (size_t k = 0; k < kBins; ++k) power[k] = re[k] * re[k] + im[k] * im[k];

  float ms = 0;
  for (size_t i = 0; i < kFrameSamples; ++i) ms += in[i] * in[i];
  const float frameRms = sqrtf(ms / kFrameSamples);

  const float gainFloor = powf(10.0f, -NS_MAX_ATTEN_DB / 20.0f);

  if (initFrames_ < kNsInitFrames) {
    for (size_t k = 0; k < kBins; ++k) {
      noise_[k] += power[k] / kNsInitFrames;
      smooth_[k] = noise_[k];
    }
    ++initFrames_;
    for (size_t k = 0; k < kBins; ++k) gain_[k] = 1.0f;
  } else {
    float g[kBins];
    for (size_t k = 0; k < kBins; ++k) {
      smooth_[k] = kNsSmooth * smooth_[k] + (1.0f - kNsSmooth) * power[k];
      if (smooth_[k] < noise_[k]) {
        noise_[k] += kNsFallRate * (smooth_[k] - noise_[k]);
      } else {
        noise_[k] *= kNsRiseFactor;
      }
      if (noise_[k] < kNsNoiseFloor) noise_[k] = kNsNoiseFloor;

      const float n = noise_[k] * kNsBias;
      const float post = power[k] / n;
      const float prior = kNsDdAlpha * prevClean_[k] / n + (1.0f - kNsDdAlpha) * fmaxf(post - 1.0f, 0.0f);
      float gk = prior / (1.0f + prior);
      if (gk < gainFloor) gk = gainFloor;
      g[k] = gk;
      prevClean_[k] = gk * gk * power[k];
    }
    // 频域三点平滑，抑制“音乐噪声”
    gain_[0] = g[0];
    gain_[kBins - 1] = g[kBins - 1];
    for (size_t k = 1; k + 1 < kBins; ++k) gain_[k] = 0.25f * g[k - 1] + 0.5f * g[k] + 0.25f * g[k + 1];
  }

#if HOWL_GUARD_ENABLE
  detectHowl(power, frameRms);
  for (int i = 0; i < kMaxNotches; ++i) {
    if (notchLeft_[i] <= 0) continue;
    --notchLeft_[i];
    const int lo = max(notchBin_[i] - 2, 0);
    const int hi = min(notchBin_[i] + 2, static_cast<int>(kBins) - 1);
    for (int k = lo; k <= hi; ++k) gain_[k] = fminf(gain_[k], kNotchGain);
  }
#else
  (void)frameRms;
#endif

  for (size_t k = 0; k < kBins; ++k) {
    re[k] *= gain_[k];
    im[k] *= gain_[k];
    if (k > 0 && k < kBins - 1) {  // 共轭对称的镜像 bin，保证 IFFT 输出为实数
      re[kN - k] *= gain_[k];
      im[kN - k] *= gain_[k];
    }
  }
  fft(re, im, true);

  for (size_t i = 0; i < kFrameSamples; ++i) {
    out[i] = ola_[i] + re[i] * window_[i];
    ola_[i] = re[kFrameSamples + i] * window_[kFrameSamples + i];
  }
}

// ---------------------------------------------------------------------------
VoiceProcessor::VoiceProcessor() { hp_.init(100.0f, static_cast<float>(kSampleRate)); }

void VoiceProcessor::process(const float* mic, const int16_t* ref, int16_t* out) {
  float x[kFrameSamples], r[kFrameSamples], y[kFrameSamples];
  for (size_t i = 0; i < kFrameSamples; ++i) {
    x[i] = hp_.run(mic[i]);
    r[i] = ref[i];
  }
  stats_.micDb = rmsDbFs(x, kFrameSamples);

  aec_.process(x, r);
#if NS_ENABLE
  ns_.process(x, y);
#else
  memcpy(y, x, sizeof(y));
#endif

  // 降噪输出比输入晚一帧，因此用上一帧的“远端有声”判定来决定本帧输出的衰减
  const float target = prevFar_ ? DUCK_GAIN : 1.0f;
  prevFar_ = aec_.farActive();
  for (size_t i = 0; i < kFrameSamples; ++i) {
    duck_ += (target - duck_) * (target < duck_ ? 0.01f : 0.0005f);  // 快压慢放
    float v = y[i] * duck_;
    if (v > 32767.0f) v = 32767.0f;
    if (v < -32768.0f) v = -32768.0f;
    out[i] = static_cast<int16_t>(lrintf(v));
    y[i] = v;
  }

  stats_.outDb = rmsDbFs(y, kFrameSamples);
  stats_.erleDb = aec_.erleDb();
  stats_.farActive = aec_.farActive();
  stats_.notches = ns_.notchCount();
}
