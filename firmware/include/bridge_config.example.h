// Copy this file to bridge_config.h (same folder) and fill in your details.
// bridge_config.h is ignored by git so your passwords stay on your computer.
#pragma once

// ---------------------------------------------------------------- Wi-Fi ---
// ESP32-C5: any network, 2.4 GHz or 5 GHz, so no router changes are needed.
// Other ESP32s (classic, S3, C3): the network must have 2.4 GHz.
#define WIFI_SSID "your-wifi-name"
#define WIFI_PASSWORD "your-wifi-password"

// Your country as two capital letters, e.g. "GB", "US", "DE", "AU", "CA".
// Lets the ESP32 use every Wi-Fi channel allowed where you live (matters most
// for 5 GHz on the ESP32-C5). Leave "" to use the chip's worldwide default.
#define WIFI_COUNTRY ""

// Name on your network: the local page is http://lepro-bridge.local
#define DEVICE_NAME "lepro-bridge"

// ----------------------------------------------------------------- Time ---
// POSIX time zone string, used for schedules. Examples:
//   UK / Ireland:        "GMT0BST,M3.5.0/1,M10.5.0"
//   Central Europe:      "CET-1CEST,M3.5.0,M10.5.0/3"
//   US Eastern:          "EST5EDT,M3.2.0,M11.1.0"
//   US Central:          "CST6CDT,M3.2.0,M11.1.0"
//   US Mountain:         "MST7MDT,M3.2.0,M11.1.0"
//   US Pacific:          "PST8PDT,M3.2.0,M11.1.0"
//   Australia (Sydney):  "AEST-10AEDT,M10.1.0,M4.1.0/3"
#define TIMEZONE "GMT0BST,M3.5.0/1,M10.5.0"
#define NTP_SERVER_1 "pool.ntp.org"
#define NTP_SERVER_2 "time.google.com"

// ------------------------------------------------- Remote access (MQTT) ---
// Lets you control the light from anywhere through a cloud MQTT broker.
// A free EMQX Serverless deployment works well (see SETUP_GUIDE.md).
// Set MQTT_ENABLED to 0 to use the bridge on your home Wi-Fi only.
#define MQTT_ENABLED 1
#define MQTT_HOST "xxxxxxxx.ala.eu-central-1.emqxsl.com"  // the broker's address, no mqtts://
#define MQTT_PORT 8883          // 8883 = TLS (encrypted). Use 1883 only on a home broker.
#define MQTT_TLS 1              // 1 for cloud brokers, 0 for a plain local broker
#define MQTT_USER "esp32-bridge"
#define MQTT_PASSWORD "your-mqtt-password"
// Topic prefix. Use the same value in the phone app's settings.
#define MQTT_BASE_TOPIC "lepro/bulb1"
// 1 = announce the light to Home Assistant (MQTT discovery), if you use it.
#define MQTT_HA_DISCOVERY 0
// The broker's TLS certificate is checked against the public certificate
// authorities web browsers trust, which covers EMQX, HiveMQ and other cloud
// brokers. Only if the log shows a certificate error: open the broker's CA
// certificate (e.g. the one on EMQX's Overview page) in a text editor and copy
// it in like the example below (one quoted line per line of the file, each
// ending in \n), then delete the /* and */ lines around it.
/*
#define MQTT_CA_CERT \
  "-----BEGIN CERTIFICATE-----\n" \
  "MIIDjjCCAnagAwIBAgIQAzrx5qcRqaC7KGSxHQn65TANBgkqhkiG9w0BAQsFADBh\n" \
  "...\n" \
  "-----END CERTIFICATE-----\n"
*/
// Last resort if the certificate check fails (encrypts, but does not verify the server):
#define MQTT_TLS_INSECURE 0

// ------------------------------------------------------ Local web page ---
// Optional password for http://lepro-bridge.local (leave empty for none).
#define WEB_USER "admin"
#define WEB_PASSWORD ""

// Password for over-the-air firmware updates (pio run -e esp32c5-ota -t upload).
#define OTA_PASSWORD "change-me"

// ------------------------------------------------------------ The bulb ---
// 0 = disconnect from the bulb after BULB_IDLE_DISCONNECT_S seconds without
//     commands, so the Lepro phone app can still connect to it.
// 1 = stay connected all the time (commands react faster).
#define BULB_KEEP_CONNECTED 0
#define BULB_IDLE_DISCONNECT_S 60

// Colour temperature range of the bulb in Kelvin (the Lepro B1 is 2700-6500 K).
#define CT_MIN_KELVIN 2700
#define CT_MAX_KELVIN 6500
// Set to 1 if "warm" and "cool" come out the wrong way round.
#define CT_INVERT 0

// ------------------------------------------------------------- Advanced ---
// Pause after every Bluetooth write (ms) and how many times the app's
// "commit" tokens are repeated after each command. The defaults copy the
// official app; lower values make the light react faster if your bulb
// copes with it.
#define LEPRO_SEND_DELAY_MS 400
#define LEPRO_COMMIT_ROUNDS 3
