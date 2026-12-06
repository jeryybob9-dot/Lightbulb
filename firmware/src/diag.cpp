#include "diag.h"

#include <esp_system.h>

#include "log.h"

static esp_reset_reason_t gReason = ESP_RST_UNKNOWN;

const char* diagResetReason() {
  switch (gReason) {
    case ESP_RST_POWERON:
      return "power on";
    case ESP_RST_SW:
      return "restart (reboot button, update or settings)";
    case ESP_RST_PANIC:
      return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return "watchdog (something hung)";
    case ESP_RST_BROWNOUT:
      return "power dip (brownout) - try another USB cable or power supply";
    case ESP_RST_DEEPSLEEP:
      return "wake from sleep";
    case ESP_RST_EXT:
      return "reset button";
    default:
      return "unknown";
  }
}

bool diagUnexpectedReset() {
  return gReason == ESP_RST_PANIC || gReason == ESP_RST_INT_WDT || gReason == ESP_RST_TASK_WDT ||
         gReason == ESP_RST_WDT || gReason == ESP_RST_BROWNOUT;
}

void diagBegin() {
  gReason = esp_reset_reason();
  bool kept = logInit(gReason != ESP_RST_POWERON && gReason != ESP_RST_BROWNOUT);
  if (kept) LOG("---------- restarted: %s (lines above are from before) ----------", diagResetReason());
}

void diagStep(const char* name, uint32_t startedMs) {
  uint32_t took = millis() - startedMs;
  if (took > 1500) LOG("main loop: %s took %lu ms (the web page waits meanwhile)", name, (unsigned long)took);
}

void diagCheckStacks(TaskHandle_t bulbTask) {
  static uint32_t lastMs = 0;
  static bool warnedLoop = false, warnedBulb = false;
  if (millis() - lastMs < 5000) return;
  lastMs = millis();
  UBaseType_t loopFree = uxTaskGetStackHighWaterMark(nullptr);
  if (!warnedLoop && loopFree < 1024) {
    warnedLoop = true;
    LOG("warning: main loop stack nearly full (%u bytes left)", (unsigned)loopFree);
  }
  if (bulbTask) {
    UBaseType_t bulbFree = uxTaskGetStackHighWaterMark(bulbTask);
    if (!warnedBulb && bulbFree < 1024) {
      warnedBulb = true;
      LOG("warning: bulb task stack nearly full (%u bytes left)", (unsigned)bulbFree);
    }
  }
}
