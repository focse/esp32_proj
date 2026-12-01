// 传输层接口。每种通信方式在各自的 transport_*.cpp 中实现，由 COMM_MODE 宏选择其一参与编译。
// 收到的音频包统一交给 intercomOnReceive()（可在任意任务上下文调用，内部只做入队）。
#pragma once
#include <stddef.h>
#include <stdint.h>

const char* transportName();

// 非阻塞启动传输层
bool transportBegin();

// 周期调用（网络任务），用于连接状态机（WiFi 连上后再监听 / 连 Broker）
void transportPoll();

// 链路可用（ESP-NOW 初始化完成 / WiFi 已连上且 MQTT 已连 Broker）
bool transportReady();

bool transportSend(const uint8_t* data, size_t len);

// 由传输层调用
void intercomOnReceive(const uint8_t* data, size_t len);
