#include "soyosource_modbus.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

// Fallback for ESPHome < 2026.10.0
#ifndef ESPHOME_LOG_TAG
#define ESPHOME_LOG_TAG(name, tag) static const char *const name = tag
#endif

namespace esphome::soyosource_modbus {

ESPHOME_LOG_TAG(TAG, "soyosource_modbus");

static constexpr size_t MAX_HEX_DUMP_BYTES = 100;
static constexpr uint8_t HEADER[] = {0x23, 0x01, 0x01, 0x00};
static constexpr uint8_t STATUS_REQUEST[] = {0x24, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
// The inverter shuts down without a power demand for about 3s (#16), so a longer pause means the power demands
// stopped. Status requests no longer wait for the next one then.
static constexpr uint32_t DEMAND_STREAM_TIMEOUT_MS = 10000;

void SoyosourceModbus::setup() {
  if (this->flow_control_pin_ != nullptr) {
    this->flow_control_pin_->setup();
  }
}
void SoyosourceModbus::loop() {
  const uint32_t now = App.get_loop_component_start_time();

  if (this->status_request_pending_ && !this->demand_stream_active_(now)) {
    this->status_request_pending_ = false;
    this->write_frame_(STATUS_REQUEST, sizeof(STATUS_REQUEST));
  }

  // A pause of more than 50ms on the wire ends a partial frame. Only an empty RX buffer proves the pause:
  // when loop() runs late, the rest of the frame is already waiting and must not be dropped.
  if (!this->available()) {
    if (now - this->last_soyosource_modbus_byte_ > 50)
      this->rx_buffer_.clear();
    return;
  }

  this->last_soyosource_modbus_byte_ = now;
  while (this->available()) {
    uint8_t byte;
    this->read_byte(&byte);
    if (!this->parse_soyosource_modbus_byte_(byte))
      this->rx_buffer_.clear();
  }
}

static uint8_t chksum(const uint8_t data[]) {
  // Firmware combines two partial byte sums with bitwise OR instead of addition:
  // 0xFF - ((sum(data[1..6]) | sum(data[7..13])) & 0xFF)
  uint8_t s1 = data[1] + data[2] + data[3] + data[4] + data[5] + data[6];
  uint8_t s2 = data[7] + data[8] + data[9] + data[10] + data[11] + data[12] + data[13];
  return 0xFF - (s1 | s2);
}

bool SoyosourceModbus::parse_soyosource_modbus_byte_(uint8_t byte) {
  size_t at = this->rx_buffer_.size();
  this->rx_buffer_.push_back(byte);
  const uint8_t *raw = &this->rx_buffer_[0];

  // Soyosource info frame: 0x23 0x01 0x01 0x00 0x00 0x02 0x3E 0x00 0x17 0x00 0xEF 0x64 0x02 0x9E 0xB5
  //                          0    1    2    3    4    5    6    7    8    9   10    11  12   13   14

  // Byte 0..3: Header. Validate each byte on arrival, so after a corrupted or truncated frame the
  // parser resyncs on the next frame start instead of dropping the stream in 4-byte chunks.
  if (at < sizeof(HEADER)) {
    if (byte != HEADER[at]) {
      char hex_buf[format_hex_pretty_size(sizeof(HEADER))];
      ESP_LOGW(TAG, "Invalid header: %s", format_hex_pretty_to(hex_buf, raw, at + 1, '.'));

      // return false to reset buffer
      return false;
    }

    return true;
  }
  uint8_t address = raw[0];

  // Byte 4..15: Data + CRC
  if (at < 4 + 10)
    return true;

  char hex_buf[format_hex_pretty_size(MAX_HEX_DUMP_BYTES)];
  ESP_LOGVV(TAG, "RX <- %s", format_hex_pretty_to(hex_buf, raw, at + 1, '.'));

  uint8_t computed_crc = chksum(raw);
  uint8_t remote_crc = raw[14];
  if (computed_crc != remote_crc) {
    ESP_LOGW(TAG, "CRC check failed! 0x%02X != 0x%02X", computed_crc, remote_crc);
    return false;
  }

  std::vector<uint8_t> data(this->rx_buffer_.begin() + 4, this->rx_buffer_.begin() + 4 + 10);

  bool found = false;
  for (auto *device : this->devices_) {
    if (device->address_ == address) {
      device->on_soyosource_modbus_data(data);
      found = true;
    }
  }
  if (!found) {
    ESP_LOGW(TAG, "Got SoyosourceModbus frame from unknown address 0x%02X!", address);
  }

  // return false to reset buffer
  return false;
}

void SoyosourceModbus::dump_config() {
  ESP_LOGCONFIG(TAG, "SoyosourceModbus:");
  LOG_PIN("  Flow Control Pin: ", this->flow_control_pin_);
}

float SoyosourceModbus::get_setup_priority() const {
  // After UART bus
  return setup_priority::BUS - 1.0f;
}

void SoyosourceModbus::send(uint8_t address, uint16_t power_demand) {
  // 239V AC 1 Unit
  // 24 56 00 21 00 00 80 08 -> 0 Watt
  // 24 56 00 21 00 28 80 E0 -> 40 Watt 28h -> 40d 1*40 = 40
  //
  // 239V AC 2 Unit
  // 24 56 00 21 00 00 80 08 -> 0 Watt
  // 24 56 00 21 00 14 80 F4 -> 40 Watt 14h -> 20d 2*20 = 40
  //
  // 239V AC 3 Unit
  // 24 56 00 21 00 00 80 08 -> 0 Watt
  // 24 56 00 21 00 0D 80 FB -> 40 Watt 0dh -> 13d 3*13 = 39
  //
  // 239V AC 4 Unit
  // 24 56 00 21 00 00 80 08 -> 0 Watt
  // 24 56 00 21 00 0A 80 FE -> 40 Watt 0Ah -> 10d 4*10 = 40
  //
  // 239V AC 5 Unit
  // 24 56 00 21 00 00 80 08 -> 0 Watt
  // 24 56 00 21 00 08 80 00 -> 40 Watt 08h -> 8d 5*8 = 40

  uint8_t frame[8];
  frame[0] = address;
  frame[1] = 0x56;
  frame[2] = 0x00;
  frame[3] = 0x21;
  frame[4] = power_demand >> 8;
  frame[5] = power_demand >> 0;
  frame[6] = 0x80;
  frame[7] = 264 - frame[4] - frame[5];

  // The inverter never answers a power demand, so it goes out right away
  this->write_frame_(frame, sizeof(frame));
  this->demand_sent_ = true;
  this->last_demand_at_ = App.get_loop_component_start_time();

  if (this->status_request_pending_) {
    this->status_request_pending_ = false;
    this->write_frame_(STATUS_REQUEST, sizeof(STATUS_REQUEST));
  }
}

void SoyosourceModbus::query_status() {
  // A power demand sent while the inverter answers would corrupt the answer. Wait for the next power demand instead,
  // which also keeps an inverter that never answers from delaying the power demands.
  if (this->demand_stream_active_(App.get_loop_component_start_time())) {
    this->status_request_pending_ = true;
    return;
  }

  this->write_frame_(STATUS_REQUEST, sizeof(STATUS_REQUEST));
}

bool SoyosourceModbus::demand_stream_active_(uint32_t now) const {
  return this->demand_sent_ && now - this->last_demand_at_ <= DEMAND_STREAM_TIMEOUT_MS;
}

void SoyosourceModbus::write_frame_(const uint8_t *frame, size_t len) {
  if (this->flow_control_pin_ != nullptr)
    this->flow_control_pin_->digital_write(true);

  this->write_array(frame, len);
  this->flush();

  if (this->flow_control_pin_ != nullptr)
    this->flow_control_pin_->digital_write(false);
}

}  // namespace esphome::soyosource_modbus
