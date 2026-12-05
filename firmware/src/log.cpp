#include "log.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdarg.h>
#include <time.h>

namespace {
const int kLines = 64;
const int kLineLen = 128;
char gLines[kLines][kLineLen];
int gHead = 0;        // next slot to write
int gCount = 0;       // lines stored
uint32_t gTotal = 0;  // lines ever written
SemaphoreHandle_t gMutex = nullptr;
}  // namespace

void logInit() {
  if (!gMutex) gMutex = xSemaphoreCreateMutex();
}

void logLine(const char* msg) {
  char stamp[20];
  time_t now = time(nullptr);
  if (now > 1600000000) {
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(stamp, sizeof(stamp), "%H:%M:%S", &tmv);
  } else {
    snprintf(stamp, sizeof(stamp), "+%lus", (unsigned long)(millis() / 1000));
  }
  Serial.printf("[%s] %s\n", stamp, msg);
  if (!gMutex) return;
  if (xSemaphoreTake(gMutex, pdMS_TO_TICKS(50)) != pdTRUE) return;
  snprintf(gLines[gHead], kLineLen, "[%s] %s", stamp, msg);
  gHead = (gHead + 1) % kLines;
  if (gCount < kLines) gCount++;
  gTotal++;
  xSemaphoreGive(gMutex);
}

void logForEach(void (*fn)(const char* line, void* ctx), void* ctx) {
  if (!gMutex) return;
  // Copy one line at a time so logging is never blocked for long and no big
  // buffer is needed.
  uint32_t first, end;
  if (xSemaphoreTake(gMutex, pdMS_TO_TICKS(200)) != pdTRUE) return;
  end = gTotal;
  first = gTotal - (uint32_t)gCount;
  xSemaphoreGive(gMutex);
  char line[kLineLen];
  for (uint32_t k = first; k < end; k++) {
    if (xSemaphoreTake(gMutex, pdMS_TO_TICKS(200)) != pdTRUE) return;
    bool gone = gTotal - k > (uint32_t)kLines;  // overwritten meanwhile
    if (!gone) memcpy(line, gLines[k % kLines], kLineLen);
    xSemaphoreGive(gMutex);
    if (!gone) fn(line, ctx);
  }
}

void logPrintf(const char* fmt, ...) {
  char buf[kLineLen];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  logLine(buf);
}

String logDump() {
  String out;
  if (!gMutex || xSemaphoreTake(gMutex, pdMS_TO_TICKS(200)) != pdTRUE) return out;
  out.reserve(gCount * 60);
  int start = (gHead - gCount + kLines) % kLines;
  for (int i = 0; i < gCount; i++) {
    out += gLines[(start + i) % kLines];
    out += '\n';
  }
  xSemaphoreGive(gMutex);
  return out;
}
