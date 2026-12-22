#pragma once
#include <cstdint>
#include <vector>

namespace esphome::soyosource_display::testing {

// Energy frame (19 bytes, SOF=0x37) sent unprompted every 36 seconds by inverters with display+wifi port.
// Source: docs/display-and-wifi-version/README.md traffic capture.
static const std::vector<uint8_t> SOYO_ENERGY = {
    0x37,                                // header
    0x01,                                // always 0x01
    0x00, 0x46,                          // total energy, integer part: 70 kWh
    0x02,                                // total energy, tenths digit
    0x05,                                // total energy, hundredths digit
    0x00, 0x00,                          // energy today
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // unused
    0xB1,                                // checksum: 0xFF − sum(bytes[1..13]) = 0xB1
    0x00, 0x00, 0x00, 0x00,              // trailing bytes, not covered by the checksum
};

}  // namespace esphome::soyosource_display::testing
