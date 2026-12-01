// 复制为 secrets.h 并填写真实值（secrets.h 已在 .gitignore 中，不会被提交）。
// 仅 COMM_UDP / COMM_MQTT 需要；COMM_ESPNOW 不用路由器。
#pragma once

#define WIFI_SSID "your-ssid"
#define WIFI_PASSWORD "your-password"

// 仅 COMM_MQTT：
// #define MQTT_BROKER_URI "mqtt://192.168.1.10:1883"
// #define MQTT_TOPIC "my/unique/intercom/audio"
// #define MQTT_USERNAME "user"
// #define MQTT_PASSWORD "pass"
