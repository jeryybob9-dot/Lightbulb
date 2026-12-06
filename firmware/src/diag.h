// Health information for the log and the web page: why the bridge last
// restarted, and warnings when the main loop is held up or a stack runs low.
#pragma once

#include <Arduino.h>

// Reads the reset reason and starts the log (keeping the lines from before a
// restart that was not a power-on).
void diagBegin();
// Plain-English reason for the last restart, e.g. "crash".
const char* diagResetReason();
// True if the last restart was unexpected (crash, watchdog, brownout).
bool diagUnexpectedReset();
// Call between main-loop steps: logs a step that held up the web page.
void diagStep(const char* name, uint32_t startedMs);
// Call now and then: logs once when a task's free stack gets low.
void diagCheckStacks(TaskHandle_t bulbTask);
