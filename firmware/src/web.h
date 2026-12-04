// Local web page + JSON API on http://<DEVICE_NAME>.local
//
//   GET  /                  phone app (docs/index.html, embedded at build time)
//   GET  /api/state         light state
//   POST /api/set           light command (see api.h)
//   GET  /api/info          bridge status, scan results
//   POST /api/action        bridge action (see api.h)
//   GET  /api/schedules     schedule list
//   POST /api/schedules     replace the schedule list
//   GET  /api/log           recent log lines
#pragma once

void webBegin();
void webLoop();
