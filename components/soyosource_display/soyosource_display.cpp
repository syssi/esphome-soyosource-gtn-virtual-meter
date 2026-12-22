#include "soyosource_display.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

// Fallback for ESPHome < 2026.10.0
#ifndef ESPHOME_LOG_TAG
#define ESPHOME_LOG_TAG(name, tag) static const char *const name = tag
#endif

namespace esphome::soyosource_display {

ESPHOME_LOG_TAG(TAG, "soyosource_display");

static constexpr size_t MAX_HEX_DUMP_BYTES = 100;

static void log_hex_chunked(const char *tag, const uint8_t *data, size_t size) {
  char buf[format_hex_pretty_size(100)];
  for (size_t i = 0; i < size; i += 100) {
    size_t len = std::min<size_t>(100, size - i);
    ESP_LOGVV(tag, "  %s", format_hex_pretty_to(buf, sizeof(buf), data + i, len, '.'));
  }
}

static const uint8_t SOF_REQUEST = 0x55;
static const uint8_t SOF_SOYO_RESPONSE = 0xA6;
static const uint8_t SOF_MS51_RESPONSE = 0x5A;
static const uint8_t SOF_SOYO_ENERGY = 0x37;

static const uint8_t SOF_SOYO_RESPONSE_LEN = 15;
static const uint8_t SOF_MS51_RESPONSE_LEN = 17;
static const uint8_t SOF_MS51_V2_RESPONSE_LEN = 25;

static const uint8_t STATUS_COMMAND = 0x01;
static const uint8_t SETTINGS_COMMAND = 0x03;
static const uint8_t REBOOT_COMMAND = 0x11;
static const uint8_t WRITE_SETTINGS_COMMAND = 0x0B;

static const uint8_t FRAME_TYPE_MS51_V2_SETTINGS = 0x17;
static const uint8_t FRAME_TYPE_MS51_V2_STATUS = 0x19;

static const uint8_t ERRORS_SIZE = 8;
static constexpr const char *const ERRORS[ERRORS_SIZE] = {
    "Reserved (Bit 1)",     // 0000 0001
    "DC voltage too low",   // 0000 0010
    "DC voltage too high",  // 0000 0100
    "AC voltage too high",  // 0000 1000
    "AC voltage too low",   // 0001 0000
    "Overheat",             // 0010 0000
    "Limiter connected",    // 0100 0000
    "Reserved (Bit 8)",     // 1000 0000
};

static std::string format_unknown_hex(uint8_t value) {
  char buf[16];
  snprintf(buf, sizeof(buf), "Unknown (0x%02X)", value);
  return buf;
}

void SoyosourceDisplay::loop() {
  const uint32_t now = App.get_loop_component_start_time();

  // A pause of more than 50ms on the wire ends a partial frame. Only an empty RX buffer proves the pause:
  // when loop() runs late, the rest of the frame is already waiting and must not be dropped.
  if (!this->available()) {
    if (now - this->last_byte_ > 50)
      this->rx_buffer_.clear();
    return;
  }

  this->last_byte_ = now;
  while (this->available()) {
    uint8_t byte;
    this->read_byte(&byte);
    if (!this->parse_soyosource_display_byte_(byte))
      this->rx_buffer_.clear();
  }
}

uint8_t chksum(const uint8_t data[], const uint8_t len) {
  uint8_t checksum = 0xFF;
  for (uint8_t i = 1; i < len; i++) {
    checksum = checksum - data[i];
  }
  return checksum;
}

bool SoyosourceDisplay::parse_soyosource_display_byte_(uint8_t byte) {
  size_t at = this->rx_buffer_.size();
  this->rx_buffer_.push_back(byte);
  const uint8_t *raw = &this->rx_buffer_[0];
  uint16_t frame_len = SOF_SOYO_RESPONSE_LEN;
  uint8_t function_pos = 3;

  // Supported Soyosource responses
  //
  // Status request        >>> 0x55 0x01 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0xFE
  // Status response       <<< 0xA6 0x00 0x00 0xD1 0x02 0x00 0x00 0x00 0x00 0x00 0xFB 0x64 0x02 0x0D 0xBE
  //
  // Settings request      >>> 0x55 0x03 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0xFC
  // Settings response     <<< 0xA6 0x00 0x00 0xD3 0x02 0xD4 0x30 0x30 0x2D 0x00 0xFB 0x64 0x4B 0x06 0x19
  //
  // Energy frame, sent unprompted every 36 seconds by inverters with display and WiFi port. It has the same length and
  // checksum position as the responses above. The 4 trailing bytes (always 0x00) are skipped as invalid headers.
  //
  //                       <<< 0x37 0x01 0x00 0x46 0x02 0x05 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0xB1
  //
  if (at == 0) {
    if (raw[0] != SOF_SOYO_RESPONSE && raw[0] != SOF_MS51_RESPONSE && raw[0] != SOF_SOYO_ENERGY) {
      ESP_LOGVV(TAG, "Invalid header: 0x%02X", raw[0]);

      // return false to reset buffer
      return false;
    }

    return true;
  }

  // 0x37 isn't a header if it's part of another frame. The current byte could be the header of the next one.
  if (raw[0] == SOF_SOYO_ENERGY && at == 1 && byte != 0x01) {
    this->rx_buffer_.clear();
    return this->parse_soyosource_display_byte_(byte);
  }

  // Supported MS51 responses
  //
  // Status request       >>> 0x55 0x01 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0xFE
  // Status response      <<< 0x5A 0x01 0xD1 0x02 0x00 0x00 0x00 0x00 0x00 0xE7 0x32 0x00 0x00 0x00 0x00 0x19 0xF9
  //
  // Settings request     >>> 0x55 0x03 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0xFC
  // Settings response    <<< 0x5A 0x01 0xD3 0x02 0xD4 0x30 0x31 0x2F 0x00 0xE7 0x64 0x5A 0x00 0x06 0x37 0x5A 0x89
  //
  // Supported MS51 V2 responses (25 bytes with frame type indicator)
  //
  // Status request       >>> 0x55 0x01 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0xFE
  // Status response      <<< 0x5A 0x19 0x51 0x42 0x00 0xED 0x00 0x00 0x00 0xE3 0x32 0x00 0x00 0x00 0x03 0x16 0x16
  //                          0x20 0x19 0x34 0x00 0x00 0x00 0x1B 0x9A
  //
  // Settings request     >>> 0x55 0x03 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x00 0xFC
  // Settings response    <<< 0x5A 0x17 0xD3 0x42 0xD7 0x18 0x1B 0x19 0x19 0x08 0x24 0x05 0x00 0x0A 0x1A 0x2D 0x00
  //                          0x00 0x00 0x00 0x00 0x00 0x00 0x00 0x15
  //
  if (raw[0] == SOF_MS51_RESPONSE && at >= 1) {
    if (raw[1] == FRAME_TYPE_MS51_V2_SETTINGS || raw[1] == FRAME_TYPE_MS51_V2_STATUS) {
      frame_len = SOF_MS51_V2_RESPONSE_LEN;
    } else {
      frame_len = SOF_MS51_RESPONSE_LEN;
    }
    function_pos = 2;
  }

  // Byte 0...14
  if (at < frame_len - 1)
    return true;

  uint8_t function = raw[function_pos] & 15;

  uint8_t computed_crc = chksum(raw, frame_len - 1);
  uint8_t remote_crc = raw[frame_len - 1];
  if (computed_crc != remote_crc) {
    ESP_LOGW(TAG, "CRC check failed! 0x%02X != 0x%02X", computed_crc, remote_crc);
    return false;
  }

  std::vector<uint8_t> data(this->rx_buffer_.begin(), this->rx_buffer_.begin() + frame_len);

  this->on_soyosource_display_data_(function, data);

  // return false to reset buffer
  return false;
}

void SoyosourceDisplay::on_soyosource_display_data_(const uint8_t &function, const std::vector<uint8_t> &data) {
  if (data.size() != SOF_SOYO_RESPONSE_LEN && data.size() != SOF_MS51_RESPONSE_LEN &&
      data.size() != SOF_MS51_V2_RESPONSE_LEN) {
    ESP_LOGW(TAG, "Invalid frame size!");
    return;
  }

  uint8_t response_source = data[0];
  if (response_source == SOF_SOYO_ENERGY) {
    this->on_soyosource_energy_data_(data);
    return;
  }

  if (response_source == SOF_MS51_RESPONSE) {
    uint8_t frame_type = data[1];

    if (frame_type == FRAME_TYPE_MS51_V2_SETTINGS) {
      this->on_ms51_v2_settings_data_(data);
      return;
    }

    switch (function) {
      case STATUS_COMMAND:
        this->on_ms51_status_data_(data);
        this->send_command(SETTINGS_COMMAND);
        return;
      case SETTINGS_COMMAND:
        if (frame_type == FRAME_TYPE_MS51_V2_STATUS) {
          ESP_LOGW(TAG, "Unexpected settings function (0x03) with status frame type");
        }
        this->on_ms51_settings_data_(data);
        return;
      case 0x00:
        ESP_LOGE(TAG, "No data from the Soyosource inverter received yet. This should never happen if the dongle is "
                      "plugged into the inverter");
        return;
      default:
        break;
    }
  }

  if (response_source == SOF_SOYO_RESPONSE) {
    switch (function) {
      case STATUS_COMMAND:
        this->on_soyosource_status_data_(data);
        if (this->protocol_version_ != SOYOSOURCE_DISPLAY_AND_WIFI_VERSION)
          this->send_command(SETTINGS_COMMAND);
        return;
      case SETTINGS_COMMAND:
        this->on_soyosource_settings_data_(data);
        return;
      default:
        break;
    }
  }

  char hex_buf[format_hex_pretty_size(MAX_HEX_DUMP_BYTES)];
  ESP_LOGW(TAG, "Unhandled response received: %s", format_hex_pretty_to(hex_buf, data, '.'));
}

void SoyosourceDisplay::on_ms51_status_data_(const std::vector<uint8_t> &data) {
  auto soyosource_get_16bit = [&](size_t i) -> uint16_t {
    return (uint16_t(data[i + 0]) << 8) | (uint16_t(data[i + 1]) << 0);
  };

  ESP_LOGI(TAG, "Status frame (MS51, %zu bytes) received", data.size());
  log_hex_chunked(TAG, data.data(), data.size());

  if (soyosource_get_16bit(8) == 0x0000 && data[15] == 0x00) {
    ESP_LOGD(TAG, "Empty status frame rejected");
    return;
  }

  // Soyosource status: 0xA6 0x02 0xEA 0x91 0x40 0x01 0xC5 0x00 0x32 0x00 0xF7 0x64 0x02 0x12 0xDB
  // MS5 status:             0x5A 0x01 0x91 0x40 0x01 0xC5 0x00 0x32 0x00 0xF7 0x32 0x00 0xCA 0x00 0x00 0x17 0x2B

  // Byte Len  Payload                Content              Coeff.      Unit        Example value
  // 0     1   0x5A                   Header
  // 1     1   0x01
  ESP_LOGV(TAG, "Unknown1 (raw): 0x%02X (always 0x01?)", data[1]);

  // 2     1   0x91                   Operation mode (High nibble), Frame function (Low nibble)
  ESP_LOGV(TAG, "Operation mode: %d (0x%02X)", data[2], data[2]);
  uint8_t raw_operation_mode = data[2] >> 4;
  this->publish_state_(this->operation_mode_id_sensor_, raw_operation_mode);
  this->publish_state_(this->operation_mode_text_sensor_,
                       this->wifi_version_operation_mode_to_string_(raw_operation_mode));

  // 3     1   0x40                   Error and status bitmask
  ESP_LOGV(TAG, "Error and status bitmask: %d (0x%02X)", data[3], data[3]);
  uint8_t raw_status_bitmask = data[3] & ~(1 << 6);
  this->publish_state_(this->limiter_connected_binary_sensor_, (bool) (data[3] & (1 << 6)));
  this->publish_state_(this->operation_status_id_sensor_, (raw_status_bitmask == 0x00) ? 0 : 2);
  this->publish_state_(this->operation_status_text_sensor_, (raw_status_bitmask == 0x00) ? "Normal" : "Standby");
  this->publish_state_(this->error_bitmask_sensor_, (float) raw_status_bitmask);
  this->publish_state_(this->errors_text_sensor_, this->error_bits_to_string_(raw_status_bitmask));

  // 4     2   0x01 0xC5              Battery voltage
  uint16_t raw_battery_voltage = soyosource_get_16bit(4);
  float battery_voltage = raw_battery_voltage * 0.1f;
  this->publish_state_(this->battery_voltage_sensor_, battery_voltage);

  // 6     2   0x00 0x32              Battery current
  uint16_t raw_battery_current = soyosource_get_16bit(6);
  float battery_current = raw_battery_current * 0.1f;
  float battery_power = battery_voltage * battery_current;
  this->publish_state_(this->battery_current_sensor_, battery_current);
  this->publish_state_(this->battery_power_sensor_, battery_power);

  // 8     2   0x00 0xF7              Grid voltage
  uint16_t raw_ac_voltage = soyosource_get_16bit(8);
  float ac_voltage = raw_ac_voltage * 1.0f;
  this->publish_state_(this->ac_voltage_sensor_, ac_voltage);

  // 10    1   0x32                   Grid frequency       1.0         Hz          50 Hz
  this->publish_state_(this->ac_frequency_sensor_, data[10]);

  // 11    2   0x00 0xCA              Output Power         1.0         W           202 W
  this->publish_state_(this->output_power_sensor_, soyosource_get_16bit(11) * 1.0f);

  // 13    2   0x00 0x00              Total energy         0.1         kWh         00.0 kWh
  // When this value reaches 6500, it only delivers a sawtooth resetting to 6477 on each hit of 6500.
  // The expected wrap around on 6553.5 to 0 doesn't happen.
  this->publish_state_(this->total_energy_sensor_, soyosource_get_16bit(13) * 0.1f);

  // 15    1   0x17                   Temperature          1.0         °C          23 °C
  uint8_t temperature = data[15];
  this->publish_state_(this->temperature_sensor_, temperature);
  this->publish_state_(this->fan_running_binary_sensor_, (bool) (temperature >= 45.0));
}

void SoyosourceDisplay::on_soyosource_status_data_(const std::vector<uint8_t> &data) {
  auto soyosource_get_16bit = [&](size_t i) -> uint16_t {
    return (uint16_t(data[i + 0]) << 8) | (uint16_t(data[i + 1]) << 0);
  };

  ESP_LOGI(TAG, "Status frame (Soyo, %zu bytes) received", data.size());
  log_hex_chunked(TAG, data.data(), data.size());

  // Byte Len  Payload                Content              Coeff.      Unit        Example value
  // 0     1   0xA6                   Header
  // 1     2   0x00 0x84              Output Power         1.0         W           132 W
  uint16_t raw_battery_voltage = soyosource_get_16bit(5);
  float battery_voltage = raw_battery_voltage * 0.1f;
  uint16_t raw_battery_current = soyosource_get_16bit(7);
  float battery_current = raw_battery_current * 0.1f;
  float battery_power = battery_voltage * battery_current;

  if (this->protocol_version_ == SOYOSOURCE_DISPLAY_VERSION ||
      this->protocol_version_ == SOYOSOURCE_DISPLAY_AND_WIFI_VERSION) {
    // Replicate the behaviour of the display firmware to avoid confusion
    // We are using a constant efficiency of 87% like the display firmware (empirically discovered)
    // See https://github.com/syssi/esphome-soyosource-gtn-virtual-meter/issues/184#issuecomment-2264960366
    this->publish_state_(this->output_power_sensor_, battery_power * 0.86956f);
  } else {
    this->publish_state_(this->output_power_sensor_, soyosource_get_16bit(1) * 1.0f);
  }

  // 3     1   0x91                   Operation mode (High nibble), Frame function (Low nibble)
  //                                                                0x01: Status frame
  ESP_LOGV(TAG, "  Operation mode: %d (0x%02X)", data[3], data[3]);
  uint8_t raw_operation_mode = data[3] >> 4;
  this->publish_state_(this->operation_mode_id_sensor_, raw_operation_mode);
  this->publish_state_(this->operation_mode_text_sensor_,
                       (this->protocol_version_ == SOYOSOURCE_DISPLAY_VERSION)
                           ? this->display_version_operation_mode_to_string_(raw_operation_mode)
                           : this->wifi_version_operation_mode_to_string_(raw_operation_mode));

  // 4     1   0x40                   Error and status bitmask
  ESP_LOGV(TAG, "  Error and status bitmask: %d (0x%02X)", data[4], data[4]);
  uint8_t raw_status_bitmask = data[4] & ~(1 << 6);
  this->publish_state_(this->limiter_connected_binary_sensor_, (bool) (data[4] & (1 << 6)));
  this->publish_state_(this->operation_status_id_sensor_, (raw_status_bitmask == 0x00) ? 0 : 2);
  this->publish_state_(this->operation_status_text_sensor_, (raw_status_bitmask == 0x00) ? "Normal" : "Standby");
  this->publish_state_(this->error_bitmask_sensor_, (float) raw_status_bitmask);
  this->publish_state_(this->errors_text_sensor_, this->error_bits_to_string_(raw_status_bitmask));

  // 5     2   0x01 0xC5              Battery voltage
  this->publish_state_(this->battery_voltage_sensor_, battery_voltage);

  // 7     2   0x00 0xDB              Battery current
  this->publish_state_(this->battery_current_sensor_, battery_current);
  this->publish_state_(this->battery_power_sensor_, battery_power);

  // 9     2   0x00 0xF7              Grid voltage
  uint16_t raw_ac_voltage = soyosource_get_16bit(9);
  float ac_voltage = raw_ac_voltage * 1.0f;
  this->publish_state_(this->ac_voltage_sensor_, ac_voltage);

  // 11     1   0x63                   Grid frequency
  float ac_frequency = data[11] * 0.5f;
  this->publish_state_(this->ac_frequency_sensor_, ac_frequency);

  // 12    2   0x02 0xBC              Temperature
  float temperature = (soyosource_get_16bit(12) - 300) * 0.1f;
  this->publish_state_(this->temperature_sensor_, temperature);
  this->publish_state_(this->fan_running_binary_sensor_, (bool) (temperature >= 45.0));
}

void SoyosourceDisplay::on_soyosource_energy_data_(const std::vector<uint8_t> &data) {
  auto soyosource_get_16bit = [&](size_t i) -> uint16_t {
    return (uint16_t(data[i + 0]) << 8) | (uint16_t(data[i + 1]) << 0);
  };

  ESP_LOGI(TAG, "Energy frame (Soyo, %zu bytes) received", data.size());
  log_hex_chunked(TAG, data.data(), data.size());

  // Byte Len  Payload                Content              Coeff.      Unit        Example value
  // 0     1   0x37                   Header
  // 1     1   0x01
  // 2     2   0x00 0x46              Total energy         1.0         kWh         70 kWh
  // 4     1   0x02                   Total energy         0.1         kWh         0.2 kWh
  // 5     1   0x05                   Total energy         0.01        kWh         0.05 kWh
  this->publish_state_(this->total_energy_sensor_, soyosource_get_16bit(2) + (data[4] * 10 + data[5]) * 0.01f);

  // 6     2   0x00 0x00              Energy today. The scale depends on the model and some models always send zero
  ESP_LOGV(TAG, "  Energy today (raw): 0x%02X 0x%02X", data[6], data[7]);

  // 8     6   0x00...                Unused
  // 14    1   0xB1                   Checksum
}

void SoyosourceDisplay::on_ms51_settings_data_(const std::vector<uint8_t> &data) {
  auto soyosource_get_16bit = [&](size_t i) -> uint16_t {
    return (uint16_t(data[i + 0]) << 8) | (uint16_t(data[i + 1]) << 0);
  };

  // Settings response example   0x5A 0x01 0xD3 0x02 0xD4 0x30 0x31 0x2F 0x00 0xE6 0x64 0x5A 0x00 0x06 0x37 0x5A 0x8A

  ESP_LOGI(TAG, "Settings (MS51, %zu bytes):", data.size());
  log_hex_chunked(TAG, data.data(), data.size());

  if (data[4] == 0x00 && data[5] == 0x00) {
    ESP_LOGD(TAG, "Empty settings frame rejected");
    return;
  }

  // Byte Len  Payload                Content              Coeff.      Unit        Example value
  // 0     1   0x5A                   Header
  // 1     1   0x01
  ESP_LOGV(TAG, "  Unknown (byte 1): 0x%02X", data[1]);

  // 2     1   0xD3                   Operation mode (High nibble), Frame function (Low nibble)
  uint8_t operation_mode_setting = this->operation_mode_to_operation_mode_setting_(data[2] >> 4);
  ESP_LOGI(TAG, "  Operation mode setting: %d (0x%02X)", operation_mode_setting, operation_mode_setting);
  this->current_settings_.OperationMode = operation_mode_setting;
  if (this->operation_mode_select_ != nullptr) {
    for (auto &listener : this->select_listeners_) {
      if (listener.holding_register == 0x0A) {
        listener.on_value(operation_mode_setting);
      }
    }
  }

  // 3     1   0x02                   Operation status bitmask
  // 4     1   0xD4                   Device model
  //                                  0xD4 = 212 -> 220V, 112 -> 110V
  //                                  0xD4 = 212 -> 1200W, 210 -> 1000W
  ESP_LOGI(TAG, "  Device model: %d W, %d V (%d)", (data[4] % 100) * 100, (data[4] > 200) ? 220 : 110, data[4]);

  // 5     1   0x30                   Specs: Battery voltage           V           48 V
  ESP_LOGI(TAG, "  Device type: %s", this->device_type_to_string_(data[5]).c_str());
  ESP_LOGI(TAG, "  Battery voltage: %d V", data[5]);

  // 6     1   0x31                   Starting voltage                 V           49 V
  uint8_t start_voltage = data[6];
  ESP_LOGI(TAG, "  Start voltage: %d V", start_voltage);
  this->current_settings_.StartVoltage = start_voltage;
  this->publish_state_(this->start_voltage_number_, start_voltage);

  // 7     1   0x2F                   Shutdown voltage                 V           47 V
  uint8_t shutdown_voltage = data[7];
  ESP_LOGI(TAG, "  Shutdown voltage: %d V", shutdown_voltage);
  this->current_settings_.ShutdownVoltage = shutdown_voltage;
  this->publish_state_(this->shutdown_voltage_number_, shutdown_voltage);

  // 8     2   0x00 0xE6              Grid voltage                     V           230 V
  ESP_LOGV(TAG, "  Grid voltage: %.0f V", (float) soyosource_get_16bit(8));

  // 10    1   0x64                   Grid frequency         0.5       Hz          100 * 0.5 = 50 Hz
  uint8_t grid_frequency = data[10];
  ESP_LOGV(TAG, "  Grid frequency: %.1f Hz", (float) grid_frequency * 0.5f);
  this->current_settings_.GridFrequency = grid_frequency;

  // 11    1   0x5A                   Battery output power   10        W           90 * 10 = 900 W
  uint8_t output_power_limit = data[11];
  ESP_LOGI(TAG, "  Output power limit: %d W", output_power_limit * 10);
  this->current_settings_.OutputPowerLimit = output_power_limit;
  this->publish_state_(this->output_power_limit_number_, output_power_limit * 10);

  // 12    1   0x00
  ESP_LOGV(TAG, "  Unknown (byte 12): 0x%02X", data[12]);

  // 13    1   0x06                   Delay in seconds                 s           6
  uint8_t start_delay = data[13];
  ESP_LOGI(TAG, "  Start delay: %d s", start_delay);
  this->current_settings_.StartDelay = start_delay;
  this->publish_state_(this->start_delay_number_, start_delay);

  // 14    1   0x37                    Specs: Minimum PV voltage       V           55 V
  ESP_LOGI(TAG, "  Minimum PV voltage: %d V", data[14]);

  // 15    1   0x5A                    Specs: Maximum PV voltage       V           90 V
  ESP_LOGI(TAG, "  Maximum PV voltage: %d V", data[15]);

  // 16    1   0x8A                   Checksum
}

void SoyosourceDisplay::on_ms51_v2_settings_data_(const std::vector<uint8_t> &data) {
  ESP_LOGI(TAG, "V2 Settings (%zu bytes):", data.size());
  log_hex_chunked(TAG, data.data(), data.size());

  if (data[4] == 0x00 && data[5] == 0x00) {
    ESP_LOGD(TAG, "Empty V2 settings frame rejected");
    return;
  }

  // Byte Len  Payload                Content              Coeff.      Unit        Example value
  // 0     1   0x5A                   Header
  // 1     1   0x17                   Frame type
  // 2     1   0xD3                   Operation mode (High nibble), Frame function (Low nibble)
  uint8_t operation_mode_setting = this->operation_mode_to_operation_mode_setting_(data[2] >> 4);
  ESP_LOGI(TAG, "  Operation mode setting: %d (0x%02X)", operation_mode_setting, operation_mode_setting);
  this->current_settings_.OperationMode = operation_mode_setting;
  if (this->operation_mode_select_ != nullptr) {
    for (auto &listener : this->select_listeners_) {
      if (listener.holding_register == 0x0A) {
        listener.on_value(operation_mode_setting);
      }
    }
  }

  // 3     1   0x42                   Operation status bitmask
  // 4     1   0xD7                   Device model
  ESP_LOGI(TAG, "  Device model: %d W (%d)", (data[4] % 100) * 100, data[4]);

  // 5     1   0x18                   Battery system voltage           V           24 V
  ESP_LOGI(TAG, "  Device type: %s", this->device_type_to_string_(data[5]).c_str());
  ESP_LOGI(TAG, "  Battery system voltage: %d V", data[5]);

  // 6     1   0x1B                   Starting voltage                 V           27 V
  uint8_t start_voltage = data[6];
  ESP_LOGI(TAG, "  Start voltage: %d V", start_voltage);
  this->current_settings_.StartVoltage = start_voltage;
  this->publish_state_(this->start_voltage_number_, start_voltage);

  // 7     1   0x19                   Shutdown voltage                 V           25 V
  uint8_t shutdown_voltage = data[7];
  ESP_LOGI(TAG, "  Shutdown voltage: %d V", shutdown_voltage);
  this->current_settings_.ShutdownVoltage = shutdown_voltage;
  this->publish_state_(this->shutdown_voltage_number_, shutdown_voltage);

  // 8     1   0x19                   Unknown
  ESP_LOGV(TAG, "  Unknown (byte 8): 0x%02X", data[8]);

  // 9     1   0x08                   Unknown (possibly grid voltage high byte)
  ESP_LOGV(TAG, "  Unknown (byte 9): 0x%02X", data[9]);

  // 10    1   0x24                   Grid frequency?      0.5?      Hz          36 (meaning unclear)
  ESP_LOGV(TAG, "  Unknown (byte 10): 0x%02X", data[10]);

  // 11    1   0x05                   Battery output power   10        W           5 * 10 = 50 W
  uint8_t output_power_limit = data[11];
  ESP_LOGI(TAG, "  Output power limit: %d W", output_power_limit * 10);
  this->current_settings_.OutputPowerLimit = output_power_limit;
  this->publish_state_(this->output_power_limit_number_, output_power_limit * 10);

  // 12    1   0x00                   Unknown
  ESP_LOGV(TAG, "  Unknown (byte 12): 0x%02X", data[12]);

  // 13    1   0x0A                   Delay in seconds                 s           10 s
  uint8_t start_delay = data[13];
  ESP_LOGI(TAG, "  Start delay: %d s", start_delay);
  this->current_settings_.StartDelay = start_delay;
  this->publish_state_(this->start_delay_number_, start_delay);

  // 14    1   0x1A                   Unknown
  ESP_LOGV(TAG, "  Unknown (byte 14): 0x%02X", data[14]);

  // 15    1   0x2D                   Unknown
  ESP_LOGV(TAG, "  Unknown (byte 15): 0x%02X", data[15]);

  // 16-23     0x00...                V2 data (8 bytes, all zeros in samples)
  char hex_buf[format_hex_pretty_size(MAX_HEX_DUMP_BYTES)];
  ESP_LOGV(TAG, "  V2 data: %s", format_hex_pretty_to(hex_buf, &data[16], 8, '.'));

  // 24    1   0x15                   Checksum
}

void SoyosourceDisplay::on_soyosource_settings_data_(const std::vector<uint8_t> &data) {
  auto soyosource_get_16bit = [&](size_t i) -> uint16_t {
    return (uint16_t(data[i + 0]) << 8) | (uint16_t(data[i + 1]) << 0);
  };

  ESP_LOGI(TAG, "Settings (Soyo, %zu bytes):", data.size());
  log_hex_chunked(TAG, data.data(), data.size());

  // Byte Len  Payload                Content              Coeff.      Unit        Example value
  // 0     1   0xA6                   Header
  // 1     1   0x00                   Unknown
  ESP_LOGV(TAG, "  Unknown (byte 1): 0x%02X", data[1]);

  // 2     1   0x72
  ESP_LOGV(TAG, "  Unknown (byte 2): 0x%02X", data[2]);

  // 3     1   0x93                   Operation mode (High nibble), Frame function (Low nibble)
  uint8_t operation_mode_setting = this->operation_mode_to_operation_mode_setting_(data[3] >> 4);
  ESP_LOGI(TAG, "  Operation mode setting: %d (0x%02X)", operation_mode_setting, operation_mode_setting);
  this->current_settings_.OperationMode = operation_mode_setting;
  if (this->operation_mode_select_ != nullptr) {
    for (auto &listener : this->select_listeners_) {
      if (listener.holding_register == 0x0A) {
        listener.on_value(operation_mode_setting);
      }
    }
  }

  // 4     1   0x40                   Operation status bitmask

  // 5     1   0xD4                   Device model
  ESP_LOGI(TAG, "  Device model: %d W (%d)", (data[5] % 100) * 100, data[5]);

  // 6     1   0x30                   Device type
  ESP_LOGI(TAG, "  Device type: %s (%d)", this->device_type_to_string_(data[6]).c_str(), data[6]);

  // 7     1   0x2C                   Starting voltage                 V           44
  uint8_t start_voltage = data[7];
  ESP_LOGI(TAG, "  Start voltage: %d V", start_voltage);
  this->current_settings_.StartVoltage = start_voltage;
  this->publish_state_(this->start_voltage_number_, start_voltage);

  // 8     1   0x2B                   Shutdown voltage                 V           43
  uint8_t shutdown_voltage = data[8];
  ESP_LOGI(TAG, "  Shutdown voltage: %d V", shutdown_voltage);
  this->current_settings_.ShutdownVoltage = shutdown_voltage;
  this->publish_state_(this->shutdown_voltage_number_, shutdown_voltage);

  // 9     2   0x00 0xFA              Grid voltage                     V           250
  ESP_LOGV(TAG, "  Grid voltage: %.0f V", (float) soyosource_get_16bit(9));

  // 11     1   0x64                   Grid frequency        0.5       Hz          100
  uint8_t grid_frequency = data[11];
  ESP_LOGV(TAG, "  Grid frequency: %.1f Hz", (float) grid_frequency * 0.5f);
  this->current_settings_.GridFrequency = grid_frequency;

  // 12    1   0x5A                   Battery output power   10        W           90
  uint8_t output_power_limit = data[12];
  ESP_LOGI(TAG, "  Output power limit: %d W", output_power_limit * 10);
  this->current_settings_.OutputPowerLimit = output_power_limit;
  this->publish_state_(this->output_power_limit_number_, output_power_limit * 10);

  // 13    1   0x03                   Delay in seconds                 s           3
  uint8_t start_delay = data[13];
  ESP_LOGI(TAG, "  Start delay: %d s", start_delay);
  this->current_settings_.StartDelay = start_delay;
  this->publish_state_(this->start_delay_number_, start_delay);
}

void SoyosourceDisplay::dump_config() {
  ESP_LOGCONFIG(TAG, "SoyosourceDisplay:");
  LOG_SENSOR("", "Error bitmask", this->error_bitmask_sensor_);
  LOG_TEXT_SENSOR("", "Errors", this->errors_text_sensor_);
  LOG_SENSOR("", "Operation Mode ID", this->operation_mode_id_sensor_);
  LOG_TEXT_SENSOR("", "Operation Mode", this->operation_mode_text_sensor_);
  LOG_SENSOR("", "Operation Status ID", this->operation_status_id_sensor_);
  LOG_TEXT_SENSOR("", "Operation Status", this->operation_status_text_sensor_);
  LOG_SENSOR("", "Battery Voltage", this->battery_voltage_sensor_);
  LOG_SENSOR("", "Battery Current", this->battery_current_sensor_);
  LOG_SENSOR("", "Battery Power", this->battery_power_sensor_);
  LOG_SENSOR("", "AC Voltage", this->ac_voltage_sensor_);
  LOG_SENSOR("", "AC Frequency", this->ac_frequency_sensor_);
  LOG_SENSOR("", "Temperature", this->temperature_sensor_);
  LOG_SENSOR("", "Total Energy", this->total_energy_sensor_);
  LOG_BINARY_SENSOR("", "Fan Running", this->fan_running_binary_sensor_);
  LOG_BINARY_SENSOR("", "Limiter Connected", this->limiter_connected_binary_sensor_);
}

float SoyosourceDisplay::get_setup_priority() const {
  // After UART bus
  return setup_priority::BUS - 1.0f;
}

void SoyosourceDisplay::update() { this->send_command(STATUS_COMMAND); }

void SoyosourceDisplay::send_command(uint8_t function) {
  uint8_t frame[12];

  if (this->protocol_version_ == SOYOSOURCE_DISPLAY_VERSION) {
    this->display_version_send_command(function, 0x00, 0x00, 0x00);
    return;
  }

  frame[0] = SOF_REQUEST;
  frame[1] = function;
  frame[2] = 0x00;
  frame[3] = 0x00;
  frame[4] = 0x00;
  frame[5] = 0x00;
  frame[6] = 0x00;
  frame[7] = 0x00;
  frame[8] = 0x00;
  frame[9] = 0x00;
  frame[10] = 0x00;
  frame[11] = chksum(frame, 11);

  char hex_buf[format_hex_pretty_size(MAX_HEX_DUMP_BYTES)];
  ESP_LOGD(TAG, "Send command: %s", format_hex_pretty_to(hex_buf, frame, sizeof(frame), '.'));

  this->write_array(frame, 12);
  this->flush();
}

void SoyosourceDisplay::display_version_send_command(uint8_t function, uint8_t value1, uint8_t value2, uint8_t value3) {
  uint8_t frame[6];

  frame[0] = SOF_REQUEST;
  frame[1] = function;
  frame[2] = value1;
  frame[3] = value2;
  frame[4] = value3;
  frame[5] = chksum(frame, 5);

  char hex_buf[format_hex_pretty_size(MAX_HEX_DUMP_BYTES)];
  ESP_LOGD(TAG, "Send command: %s", format_hex_pretty_to(hex_buf, frame, sizeof(frame), '.'));

  this->write_array(frame, 6);
  this->flush();
}

void SoyosourceDisplay::update_setting(uint8_t holding_register, float value) {
  SoyosourceSettingsFrameT new_settings = this->current_settings_;

  switch (holding_register) {
    case 0x02:
      new_settings.StartVoltage = (uint8_t) value;
      break;
    case 0x03:
      new_settings.ShutdownVoltage = (uint8_t) value;
      break;
    case 0x04:
      new_settings.OutputPowerLimit = (uint8_t) (value * 0.1);
      break;
    case 0x09:
      new_settings.StartDelay = (uint8_t) value;
      break;
    case 0x0A:
      new_settings.OperationMode = (uint8_t) value;
      break;
    default:
      ESP_LOGE(TAG, "Unknown settings register. Aborting write settings");
      return;
  }

  if (new_settings.OperationMode == 0x00) {
    ESP_LOGE(TAG, "Cannot update settings because the current settings are unknown");
    return;
  }

  if (this->protocol_version_ == SOYOSOURCE_DISPLAY_VERSION) {
    this->display_version_write_settings_(holding_register, &new_settings);
    return;
  }

  this->write_settings_(&new_settings);
}

void SoyosourceDisplay::display_version_write_settings_(const uint8_t &holding_register,
                                                        SoyosourceSettingsFrameT *new_settings) {
  char hex_buf[format_hex_pretty_size(MAX_HEX_DUMP_BYTES)];
  ESP_LOGVV(TAG, "Settings frame (raw): %s", format_hex_pretty_to(hex_buf, (const uint8_t *) new_settings, 12, '.'));

  switch (holding_register) {
    case 0x02:
    case 0x03:
      // Set start/stop voltage command
      //
      // 0x55 SOF
      // 0x0B Function
      // 0x17 Start voltage
      // 0x16 Stop voltage
      // 0x00
      // 0xC7 CRC
      //
      this->display_version_send_command(0x0B, new_settings->StartVoltage, new_settings->ShutdownVoltage, 0x00);
      break;
    case 0x04:
      // Set output power limit
      //
      // 0x55 SOF
      // 0x13 Function
      // 0x23 Output power limit
      // 0x64 Grid frequency
      // 0x00
      // 0x65 CRC
      //
      this->display_version_send_command(0x13, new_settings->OutputPowerLimit, new_settings->GridFrequency, 0x00);
      break;
    case 0x09:
      // Set start delay
      //
      // 0x55 SOF
      // 0x83 Function
      // 0x3B Start delay
      // 0x00
      // 0x00
      // 0x41 CRC
      //
      this->display_version_send_command(0x83, new_settings->StartDelay, 0x00, 0x00);
      break;
    case 0x0A:
      // Set operation mode
      //
      // 0x55 SOF
      // 0x03 Function
      // 0x00
      // 0x00
      // 0x10 Operation mode (0x01: PV, 0x02: BatCP, 0x10: Bat Limit)
      // 0xEC CRC
      //
      this->display_version_send_command(0x03, 0x00, 0x00, new_settings->OperationMode);
      break;
    default:
      ESP_LOGE(TAG, "Unknown settings register. Aborting write settings");
      return;
  }
}

void SoyosourceDisplay::write_settings_(SoyosourceSettingsFrameT *settings_frame) {
  settings_frame->Header = SOF_REQUEST;
  settings_frame->Function = WRITE_SETTINGS_COMMAND;
  settings_frame->Checksum = chksum((const uint8_t *) settings_frame, 11);

  this->write_array((const uint8_t *) settings_frame, 12);
  this->flush();
}

std::string SoyosourceDisplay::wifi_version_operation_mode_to_string_(const uint8_t &operation_mode) {
  // 0x01: 0001   Battery
  // 0x05: 0101   Battery + Standby
  //
  // 0x02: 0010   PV
  // 0x06: 0110   PV + Standby
  //
  // 0x09: 1001   Battery + Limiter
  // 0x0D: 1101   Battery + Limiter + Standby
  //
  // 0x0A: 1010   PV + Limiter
  // 0x0E: 1110   PV + Limiter + Standby
  //       ||||
  //       |||Battery mode bit
  //       |||
  //       ||PV mode bit
  //       ||
  //       |Standby bit
  //       |
  //       Limiter bit
  //
  switch (operation_mode) {
    case 0x01:
    case 0x05:
      return "Battery Constant Power";
    case 0x02:
    case 0x06:
      return "PV";
    case 0x09:
    case 0x0D:
      return "Battery Limit";
    case 0x0A:
    case 0x0E:
      return "PV Limit";
    default:
      break;
  }

  ESP_LOGW(TAG, "  Operation mode: Unknown (%d)", operation_mode);
  return format_unknown_hex(operation_mode);
}

std::string SoyosourceDisplay::display_version_operation_mode_to_string_(const uint8_t &operation_mode) {
  // 0x01: 0001 BatCP Mode + Operation
  // 0x02: 0010 PV Mode + Operation
  // 0x05: 0101 BatCP Mode + Standby
  // 0x06: 0110 PV Mode + Standby
  // 0x08: 1000 Bat Limit + Operation
  // 0x09: 1001 Bat Limit + (BatCP Mode) + Operation
  // 0x0C: 1100 Bat limit + Standby
  // 0x0D: 1101 Bat Limit + (BatCP Mode) + Standby
  //       ||||
  //       |||BatCP Mode bit
  //       |||
  //       ||PV Mode bit
  //       ||
  //       |Standby bit
  //       |
  //       Bat Limit bit
  //
  switch (operation_mode) {
    case 0x01:
    case 0x05:
      return "Battery Constant Power";
    case 0x02:
    case 0x06:
      return "PV";
    case 0x08:
    case 0x09:
    case 0x0C:
    case 0x0D:
      return "Battery Limit";
    default:
      break;
  }

  ESP_LOGW(TAG, "  Operation mode: Unknown (%d)", operation_mode);
  return format_unknown_hex(operation_mode);
}

uint8_t SoyosourceDisplay::operation_mode_to_operation_mode_setting_(const uint8_t &operation_mode) {
  switch (operation_mode) {
    case 0x01:
    case 0x05:
      return 0x02;  // Battery Constant Power
    case 0x02:
    case 0x06:
      return 0x01;  // PV
    case 0x08:
    case 0x09:
    case 0x0C:
    case 0x0D:
      return (this->protocol_version_ == SOYOSOURCE_DISPLAY_VERSION) ? 0x10 : 0x12;  // Battery Limit
    case 0x0A:
    case 0x0E:
      return 0x11;  // PV Limit
    default:
      break;
  }

  return 0x00;
}

std::string SoyosourceDisplay::device_type_to_string_(const uint8_t &device_type) {
  switch (device_type) {
    case 0x18:
      return "PV 26-56V / BAT 24V";
    case 0x24:
      return "PV 39-62V / BAT 36V";
    case 0x30:
      return "PV 55-90V / BAT 48V";
    case 0x48:
      return "PV 85-130V / BAT 72V";
    case 0x60:
      return "PV 120-180V / BAT 96V";
    default:
      break;
  }

  ESP_LOGW(TAG, "  Device type: Unknown (%d)", device_type);
  return format_unknown_hex(device_type);
}

std::string SoyosourceDisplay::error_bits_to_string_(const uint8_t &mask) {
  std::string values;
  if (mask) {
    for (int i = 0; i < ERRORS_SIZE; i++) {
      if (mask & (1 << i)) {
        values.append(ERRORS[i]);
        values.append(";");
      }
    }
    if (!values.empty()) {
      values.pop_back();
    }
  }
  return values;
}

void SoyosourceDisplay::register_select_listener(uint8_t holding_register, const std::function<void(uint8_t)> &func) {
  auto select_listener = SoyosourceSelectListener{
      .holding_register = holding_register,
      .on_value = func,
  };
  this->select_listeners_.push_back(select_listener);
}

void SoyosourceDisplay::publish_state_(binary_sensor::BinarySensor *binary_sensor, const bool &state) {
  if (binary_sensor == nullptr)
    return;

  binary_sensor->publish_state(state);
}

void SoyosourceDisplay::publish_state_(number::Number *number, float value) {
  if (number == nullptr)
    return;

  number->publish_state(value);
}

void SoyosourceDisplay::publish_state_(sensor::Sensor *sensor, float value) {
  if (sensor == nullptr)
    return;

  sensor->publish_state(value);
}

void SoyosourceDisplay::publish_state_(text_sensor::TextSensor *text_sensor, const std::string &state) {
  if (text_sensor == nullptr)
    return;

  text_sensor->publish_state(state);
}

}  // namespace esphome::soyosource_display
