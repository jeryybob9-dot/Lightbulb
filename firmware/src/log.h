// Serial + in-memory log, readable from the web page and over MQTT.
#pragma once

#include <Arduino.h>

void logInit();
void logPrintf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void logLine(const char* msg);
// All buffered lines, oldest first, separated by '\n'.
String logDump();

#define LOG(...) logPrintf(__VA_ARGS__)
