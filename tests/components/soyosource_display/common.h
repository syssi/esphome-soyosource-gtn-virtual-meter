#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include "esphome/core/application.h"
#include "esphome/components/number/number.h"
#include "esphome/components/soyosource_display/soyosource_display.h"

#include "ms51_settings.h"
#include "ms51_status.h"
#include "ms51_v2_settings.h"
#include "soyo_settings_display_and_wifi_version.h"
#include "soyo_settings_display_version.h"
#include "soyo_settings_wifi_version.h"
#include "soyo_status_display_and_wifi_version.h"
#include "soyo_status_display_version.h"
#include "soyo_status_wifi_version.h"

namespace esphome::soyosource_display::testing {

class TestableNumber : public number::Number {
 protected:
  void control(float value) override { this->publish_state(value); }
};

// Feeds loop() from a byte queue
class FakeUARTComponent : public uart::UARTComponent {
 public:
  std::vector<uint8_t> rx;

  void write_array(const uint8_t *data, size_t len) override {}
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

class TestableSoyosourceDisplay : public SoyosourceDisplay {
 public:
  FakeUARTComponent uart;

  TestableSoyosourceDisplay() { this->set_uart_parent(&this->uart); }

  // Queue bytes in the UART and run loop() at the given time
  void receive(const std::vector<uint8_t> &bytes, uint32_t now) {
    this->uart.rx.insert(this->uart.rx.end(), bytes.begin(), bytes.end());
    LoopBlockingGuard{nullptr, nullptr, now};
    this->loop();
  }

  int send_command_calls{0};
  uint8_t last_send_command_arg{0};

  void update() override {}
  void send_command(uint8_t function) override {
    send_command_calls++;
    last_send_command_arg = function;
  }

  // Direct handler accessors bypass send_command() (which would crash with null UART parent).
  void on_soyo_status(const std::vector<uint8_t> &data) { this->on_soyosource_status_data_(data); }
  void on_soyo_settings(const std::vector<uint8_t> &data) { this->on_soyosource_settings_data_(data); }
  void on_soyo_display_data(uint8_t function, const std::vector<uint8_t> &data) {
    this->on_soyosource_display_data_(function, data);
  }
  void on_ms51_status(const std::vector<uint8_t> &data) { this->on_ms51_status_data_(data); }
  void on_ms51_settings(const std::vector<uint8_t> &data) { this->on_ms51_settings_data_(data); }
  void on_ms51_v2_settings(const std::vector<uint8_t> &data) { this->on_ms51_v2_settings_data_(data); }

  void set_protocol(ProtocolVersion v) { this->protocol_version_ = v; }
};

}  // namespace esphome::soyosource_display::testing
