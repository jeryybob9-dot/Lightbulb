// Lepro "data point" (DP) JSON, sent encrypted with opcode 0x1100.
//
//   d1  power        0 / 1
//   d2  mode         0 = white (colour temperature), 1 = colour
//   d3  brightness   10..1000 (white mode)
//   d4  colour temp  0..1000 (0 = warmest)
//   d5  colour       "HHHHSSSSVVVV" upper-case hex; H 0..359, S/V 0..1000
#pragma once

#include <stdint.h>

#include <string>

namespace lepro {

struct DpState {
  int power = -1;
  int mode = -1;
  int bright = -1;
  int temp = -1;
  int h = -1;
  int s = -1;
  int v = -1;
};

// Compact JSON containing only the fields that are >= 0,
// e.g. {"d1":1,"d2":0,"d3":500,"d4":300}
std::string buildDpJson(const DpState& st);

// Parses a state JSON answer (d1..d5). Returns true if at least d1 was found.
bool parseDpJson(const char* json, DpState& out);

// h 0..359, s and v 0..1000.
void rgbToHsv(uint8_t r, uint8_t g, uint8_t b, int& h, int& s, int& v);
void hsvToRgb(int h, int s, int v, uint8_t& r, uint8_t& g, uint8_t& b);

}  // namespace lepro
