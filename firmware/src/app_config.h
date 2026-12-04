// Loads include/bridge_config.h (your settings), then fills in defaults for anything
// not set. Build with -DLEPRO_USE_EXAMPLE_CONFIG to compile with the example.
#pragma once

#if __has_include("bridge_config.h")
#include "bridge_config.h"
#elif defined(LEPRO_USE_EXAMPLE_CONFIG)
#include "bridge_config.example.h"
#else
#error "Missing firmware/include/bridge_config.h: copy include/bridge_config.example.h to include/bridge_config.h and fill in your Wi-Fi and MQTT details."
#endif

#define FW_VERSION "1.0.0"

#ifndef DEVICE_NAME
#define DEVICE_NAME "lepro-bridge"
#endif
#ifndef TIMEZONE
#define TIMEZONE "UTC0"
#endif
#ifndef NTP_SERVER_1
#define NTP_SERVER_1 "pool.ntp.org"
#endif
#ifndef NTP_SERVER_2
#define NTP_SERVER_2 "time.google.com"
#endif
#ifndef MQTT_ENABLED
#define MQTT_ENABLED 0
#endif
#ifndef MQTT_PORT
#define MQTT_PORT 8883
#endif
#ifndef MQTT_TLS
#define MQTT_TLS 1
#endif
#ifndef MQTT_USER
#define MQTT_USER ""
#endif
#ifndef MQTT_PASSWORD
#define MQTT_PASSWORD ""
#endif
#ifndef MQTT_BASE_TOPIC
#define MQTT_BASE_TOPIC "lepro/bulb1"
#endif
#ifndef MQTT_HA_DISCOVERY
#define MQTT_HA_DISCOVERY 0
#endif
#ifndef MQTT_TLS_INSECURE
#define MQTT_TLS_INSECURE 0
#endif
#ifndef WEB_USER
#define WEB_USER "admin"
#endif
#ifndef WEB_PASSWORD
#define WEB_PASSWORD ""
#endif
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif
#ifndef BULB_KEEP_CONNECTED
#define BULB_KEEP_CONNECTED 0
#endif
#ifndef BULB_IDLE_DISCONNECT_S
#define BULB_IDLE_DISCONNECT_S 60
#endif
#ifndef CT_MIN_KELVIN
#define CT_MIN_KELVIN 2700
#endif
#ifndef CT_MAX_KELVIN
#define CT_MAX_KELVIN 6500
#endif
#ifndef CT_INVERT
#define CT_INVERT 0
#endif
#ifndef LEPRO_SEND_DELAY_MS
#define LEPRO_SEND_DELAY_MS 400
#endif
#ifndef LEPRO_COMMIT_ROUNDS
#define LEPRO_COMMIT_ROUNDS 3
#endif
#ifndef MQTT_HOST
#define MQTT_HOST ""
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif
#ifndef WIFI_COUNTRY
#define WIFI_COUNTRY ""
#endif
