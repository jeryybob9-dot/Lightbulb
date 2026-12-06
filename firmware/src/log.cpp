#include "log.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdarg.h>
#include <time.h>
#include <string.h>
#include <esp_attr.h>

namespace {
const int kLines = 64;
const int kLineLen = 128;
const uint32_t kMagic = 0x4c4f4731;  // "LOG1"

// Kept in RAM that is not cleared on a restart, so the lines written before a
// crash or watchdog reset can still be read afterwards.
struct Ring {
  uint32_t magic;
  int head;        // next slot to write
  int count;       // lines stored
  uint32_t total;  // lines ever written
  char lines[kLines][kLineLen];
};
__NOINIT_ATTR Ring gRing;
SemaphoreHandle_t gMutex = nullptr;

#define gLines gRing.lines
#define gHead gRing.head
#define gCount gRing.count
#define gTotal gRing.total
}  // namespace

bool logInit(bool keepOld) {
  bool kept = keepOld && gRing.magic == kMagic && gHead >= 0 && gHead < kLines && gCount >= 0 &&
              gCount <= kLines;
  if (!kept) {
    memset(&gRing, 0, sizeof(gRing));
    gRing.magic = kMagic;
  } else {
    for (int i = 0; i < kLines; i++) gLines[i][kLineLen - 1] = 0;
  }
  if (!gMutex) gMutex = xSemaphoreCreateMutex();
  return kept;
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
