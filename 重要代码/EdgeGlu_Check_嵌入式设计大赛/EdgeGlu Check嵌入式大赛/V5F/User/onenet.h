#ifndef __ONENET_H__
#define __ONENET_H__

#include "debug.h"
#include <stdio.h>
#include <string.h>

/* ================== OneNET/ESP8266 配置参数 ================== */
#define WIFI_SSID         "YOUR_WIFI_SSID"
#define WIFI_PASS         "YOUR_WIFI_PASSWORD"

#define ONENET_BROKER     "mqtts.heclouds.com"
#define ONENET_PORT       1883
#define ONENET_DEV_ID     "YOUR_ONENET_DEVICE_ID"
#define ONENET_PRO_ID     "YOUR_ONENET_PRODUCT_ID"

// 鉴权信息：统一使用 ONENET_AUTH_INFO 名字
#define ONENET_AUTH_INFO  "YOUR_ONENET_AUTH_INFO"

/* OneNET 物模型 Topic 模板 (统一加 ONENET_ 前缀) */
#define ONENET_TOPIC_PROP_POST   "$sys/%s/%s/thing/property/post"
#define ONENET_TOPIC_PROP_SET    "$sys/%s/%s/thing/property/set"
#define ONENET_TOPIC_PROP_SET_REPLY "$sys/%s/%s/thing/property/set_reply"

/* ====================== 接口函数声明 ====================== */
void OneNET_Init(void);
void OneNET_PostProperty(const char* msg_id, const char* prop_name, int value);
void OneNET_PostProperty_Float_RAW(const char* msg_id, const char* prop_name, float value);
void OneNET_PostProperty_String(const char* msg_id, const char* prop_name, const char *value);
void OneNET_PostAllProperties(const char* msg_id,
                              float glucose, float temp,
                              int hr, int spo2, int cardio);
void OneNET_PostSetReply(const char *msg_id, int code, const char *msg);
void ESP_SendString(char *string);
void esp_init();
#endif
