#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include "esphome/core/application.h"
#include "esphome/components/soyosource_modbus/soyosource_modbus.h"

namespace esphome::soyosource_modbus::testing {

// Frame from source comments (address=0x23, 10 data bytes, 1 CRC byte):
// 0x23 0x01 0x01 0x00 | 0x00 0x02 0x3E 0x00 0x17 0x00 0xEF 0x64 0x02 0x9E | 0xB5
static const std::vector<uint8_t> MODBUS_FRAME = {0x23, 0x01, 0x01, 0x00, 0x00, 0x02, 0x3E, 0x00,
                                                  0x17, 0x00, 0xEF, 0x64, 0x02, 0x9E, 0xB5};

static const std::vector<uint8_t> STATUS_REQUEST = {0x24, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const std::vector<uint8_t> DEMAND_40W = {0x24, 0x56, 0x00, 0x21, 0x00, 0x28, 0x80, 0xE0};
static const std::vector<uint8_t> DEMAND_80W = {0x24, 0x56, 0x00, 0x21, 0x00, 0x50, 0x80, 0xB8};

static const std::vector<uint8_t> MODBUS_FRAME_DATA = {0x00, 0x02, 0x3E, 0x00, 0x17, 0x00, 0xEF, 0x64, 0x02, 0x9E};

class MockSoyosourceModbusDevice : public SoyosourceModbusDevice {
 public:
  std::vector<uint8_t> received_data;
  int call_count{0};

  void on_soyosource_modbus_data(const std::vector<uint8_t> &data) override {
    received_data = data;
    call_count++;
  }
};

// Feeds loop() from a byte queue and records the transmitted bytes
class FakeUARTComponent : public uart::UARTComponent {
 public:
  std::vector<uint8_t> rx;
  std::vector<uint8_t> tx;

  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len)
      return false;
    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    return true;
  }
  bool peek_byte(uint8_t *data) override {
    if (this->rx.empty())
      return false;
    *data = this->rx.front();
    return true;
  }
  size_t available() override { return this->rx.size(); }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS; }
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
};

class TestableSoyosourceModbus : public SoyosourceModbus {
 public:
  FakeUARTComponent uart;

  TestableSoyosourceModbus() { this->set_uart_parent(&this->uart); }

  // Set the time seen by loop(), send() and query_status()
  static void at(uint32_t now) { LoopBlockingGuard{nullptr, nullptr, now}; }

  // Queue bytes in the UART and run loop() at the given time
  void receive(const std::vector<uint8_t> &bytes, uint32_t now) {
    this->uart.rx.insert(this->uart.rx.end(), bytes.begin(), bytes.end());
    at(now);
    this->loop();
  }

  using SoyosourceModbus::parse_soyosource_modbus_byte_;

  bool feed(const std::vector<uint8_t> &frame) {
    bool result = false;
    for (uint8_t byte : frame) {
      result = parse_soyosource_modbus_byte_(byte);
      if (!result)
        rx_buffer_.clear();
    }
    return result;
  }
};

}  // namespace esphome::soyosource_modbus::testing
