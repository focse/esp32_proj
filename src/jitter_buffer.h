// 接收端抖动缓冲：codec 任务写入，音频任务读取，内部用互斥锁保护。
// 预缓冲到目标时长才开始播放；缓冲耗尽则静音并重新预缓冲；积压过多时丢弃旧数据追回延迟。
#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

class JitterBuffer {
 public:
  JitterBuffer(size_t targetSamples, size_t maxExtraSamples) : target_(targetSamples), maxExtra_(maxExtraSamples) {}

  bool begin() {
    mutex_ = xSemaphoreCreateMutex();
    return mutex_ != nullptr;
  }

  void reset() {
    Lock lock(mutex_);
    head_ = count_ = 0;
    playing_ = false;
  }

  void push(const int16_t* pcm, size_t n) {
    Lock lock(mutex_);
    for (size_t i = 0; i < n; ++i) {
      if (count_ == kCapacity) {  // 满了丢最旧的
        head_ = (head_ + 1) % kCapacity;
        --count_;
        ++overflows_;
      }
      buf_[(head_ + count_) % kCapacity] = pcm[i];
      ++count_;
    }
  }

  // 返回 true 表示 out 里是真实音频；false 表示填了静音
  bool pop(int16_t* out, size_t n) {
    Lock lock(mutex_);
    if (!playing_) {
      if (count_ < target_) {
        memset(out, 0, n * sizeof(int16_t));
        return false;
      }
      playing_ = true;
    }
    if (count_ < n) {
      playing_ = false;
      ++underruns_;
      memset(out, 0, n * sizeof(int16_t));
      return false;
    }
    for (size_t i = 0; i < n; ++i) out[i] = buf_[(head_ + i) % kCapacity];
    head_ = (head_ + n) % kCapacity;
    count_ -= n;

    if (count_ > target_ + maxExtra_) {
      const size_t drop = count_ - target_;
      head_ = (head_ + drop) % kCapacity;
      count_ -= drop;
      ++overflows_;
    }
    return true;
  }

  // 以下统计读取不加锁，允许瞬时不一致
  size_t buffered() const { return count_; }
  bool playing() const { return playing_; }
  uint32_t underruns() const { return underruns_; }
  uint32_t overflows() const { return overflows_; }

 private:
  class Lock {
   public:
    explicit Lock(SemaphoreHandle_t m) : m_(m) { xSemaphoreTake(m_, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(m_); }

   private:
    SemaphoreHandle_t m_;
  };

  static constexpr size_t kCapacity = 16384;  // 1 s @ 16 kHz

  int16_t buf_[kCapacity];
  size_t head_ = 0, count_ = 0;
  size_t target_, maxExtra_;
  bool playing_ = false;
  uint32_t underruns_ = 0, overflows_ = 0;
  SemaphoreHandle_t mutex_ = nullptr;
};
