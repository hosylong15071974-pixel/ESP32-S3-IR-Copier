#pragma once
#include <Arduino.h>
#include <vector>

struct BleDev {
  String addr;
  uint8_t type = 0;
  String name;
  int rssi = 0;
  std::vector<uint8_t> data;
};
