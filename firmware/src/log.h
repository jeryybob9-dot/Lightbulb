// Serial + in-memory log, readable from the web page and over MQTT.
#pragma once

#include <Arduino.h>

// keepOld: keep the lines from before a restart (not after power-on).
// Returns true if old lines were kept.
bool logInit(bool keepOld);
void logPrintf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void logLine(const char* msg);
// All buffered lines, oldest first, separated by '\n'.
String logDump();
// Calls fn for every stored line, oldest first.
void logForEach(void (*fn)(const char* line, void* ctx), void* ctx);

#define LOG(...) logPrintf(__VA_ARGS__)
