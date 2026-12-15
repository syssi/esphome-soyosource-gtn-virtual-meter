#include <gtest/gtest.h>
#include "common.h"

namespace esphome::soyosource_modbus::testing {

// Frame parsing and device dispatch

TEST(SoyosourceModbusParseTest, ValidFrameDispatchedToDevice) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  modbus.register_device(&device);

  modbus.feed(MODBUS_FRAME);

  EXPECT_EQ(device.call_count, 1);
  EXPECT_EQ(device.received_data, MODBUS_FRAME_DATA);
}

TEST(SoyosourceModbusParseTest, TwoFramesDispatchedTwice) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  modbus.register_device(&device);

  modbus.feed(MODBUS_FRAME);
  modbus.feed(MODBUS_FRAME);

  EXPECT_EQ(device.call_count, 2);
}

TEST(SoyosourceModbusParseTest, InvalidHeaderRejected) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  modbus.register_device(&device);

  // Second header byte must be 0x01 -- replace with 0xFF to trigger reject
  std::vector<uint8_t> bad_frame = MODBUS_FRAME;
  bad_frame[1] = 0xFF;
  modbus.feed(bad_frame);

  EXPECT_EQ(device.call_count, 0);
}

TEST(SoyosourceModbusParseTest, UnknownAddressLogsWarning) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x99);  // different address
  modbus.register_device(&device);

  modbus.feed(MODBUS_FRAME);  // address in frame is 0x23

  EXPECT_EQ(device.call_count, 0);
}

TEST(SoyosourceModbusParseTest, FrameWithoutRegisteredDeviceDoesNotCrash) {
  TestableSoyosourceModbus modbus;
  modbus.feed(MODBUS_FRAME);
}

TEST(SoyosourceModbusParseTest, PartialFrameDoesNotDispatch) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  modbus.register_device(&device);

  // Feed only the first 10 bytes of a 15-byte frame
  for (size_t i = 0; i < 10; i++)
    modbus.parse_soyosource_modbus_byte_(MODBUS_FRAME[i]);

  EXPECT_EQ(device.call_count, 0);
}

TEST(SoyosourceModbusParseTest, DataBytesMatchFrameSlice) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  modbus.register_device(&device);

  modbus.feed(MODBUS_FRAME);

  ASSERT_EQ(device.received_data.size(), 10u);
  for (size_t i = 0; i < 10; i++)
    EXPECT_EQ(device.received_data[i], MODBUS_FRAME[4 + i]) << "Mismatch at index " << i;
}

TEST(SoyosourceModbusParseTest, InvalidCrcRejected) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  modbus.register_device(&device);

  // Additive 0xFF - sum(bytes[1..13]) gives 0xB3 instead of 0xB5 on MODBUS_FRAME
  std::vector<uint8_t> bad_frame = MODBUS_FRAME;
  bad_frame[14] = 0xB3;
  modbus.feed(bad_frame);

  EXPECT_EQ(device.call_count, 0);

  // Buffer resets after CRC failure so a subsequent valid frame dispatches
  modbus.feed(MODBUS_FRAME);
  EXPECT_EQ(device.call_count, 1);
  EXPECT_EQ(device.received_data, MODBUS_FRAME_DATA);
}

TEST(SoyosourceModbusParseTest, CapturedStatusFramesAccepted) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  modbus.register_device(&device);

  // Hardware captures from soyosource_inverter tests where s1 & s2 != 0:
  // Normal operation (s1=0xDE, s2=0xAE -> 0xFF - 0xFE = 0x01)
  modbus.feed({0x23, 0x01, 0x01, 0x00, 0x00, 0x01, 0xDB, 0x00, 0xA1, 0x00, 0xDD, 0x64, 0x02, 0xCA, 0x01});
  // Error / battery mode (s1=0xC5, s2=0xDE -> 0xFF - 0xDF = 0x20)
  modbus.feed({0x23, 0x01, 0x01, 0x00, 0x04, 0x02, 0xBD, 0x00, 0x46, 0x00, 0xEF, 0x64, 0x02, 0x43, 0x20});
  // Startup state (s1=0x27, s2=0x57 -> 0xFF - 0x77 = 0x88)
  modbus.feed({0x23, 0x01, 0x01, 0x00, 0x01, 0x02, 0x22, 0x00, 0x00, 0x00, 0xEC, 0x64, 0x02, 0x05, 0x88});

  EXPECT_EQ(device.call_count, 3);
}

}  // namespace esphome::soyosource_modbus::testing
