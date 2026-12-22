#pragma once
#include <cstdint>
#include <vector>

namespace esphome::soyosource_display::testing {

// A6 settings frame of a GTN inverter with display+wifi port.
// Source: docs/display-and-wifi-version/README.md traffic capture (without the 4 trailing bytes 19:34:15:20).
//
// Bytes 9-11 don't contain the grid voltage and frequency on this model.
static const std::vector<uint8_t> SOYO_SETTINGS_DISPLAY_AND_WIFI_VERSION = {
    0xA6,              // header
    0x00, 0x00,        // unknown
    0x93,              // op_mode (high nibble=0x9 → Battery Limit) | function (low nibble=0x3 → SETTINGS)
    0x40,              // operation status bitmask
    0xD2,              // device model: (210 % 100) × 100 = 1000 W
    0x18,              // device type: 24 → "PV 26-56V / BAT 24V"
    0x18,              // start voltage: 24 V
    0x17,              // shutdown voltage: 23 V
    0x18, 0x0C, 0x20,  // unknown
    0x41,              // output power limit: 65 × 10 = 650 W
    0x06,              // start delay: 6 s
    0x88,              // checksum
};

}  // namespace esphome::soyosource_display::testing
