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

// Resynchronization on the frame header

static std::vector<uint8_t> concat(std::initializer_list<std::vector<uint8_t>> parts) {
  std::vector<uint8_t> result;
  for (const auto &part : parts)
    result.insert(result.end(), part.begin(), part.end());
  return result;
}

TEST(SoyosourceModbusResyncTest, FrameAfterGarbageOfAnyLengthDispatched) {
  // The header used to be checked in 4-byte chunks, so a frame was found only if the
  // garbage in front of it had a length divisible by 4
  for (size_t garbage_len = 1; garbage_len <= 8; garbage_len++) {
    TestableSoyosourceModbus modbus;
    MockSoyosourceModbusDevice device;
    device.set_address(0x23);
    modbus.register_device(&device);

    modbus.feed(concat({std::vector<uint8_t>(garbage_len, 0xFF), MODBUS_FRAME}));

    EXPECT_EQ(device.call_count, 1) << "Garbage length " << garbage_len;
    EXPECT_EQ(device.received_data, MODBUS_FRAME_DATA) << "Garbage length " << garbage_len;
  }
}

TEST(SoyosourceModbusResyncTest, FrameAfterTruncatedFrameDispatched) {
  // Every possible tail of a frame whose start was lost, followed by a complete frame
  for (size_t offset = 1; offset < MODBUS_FRAME.size(); offset++) {
    TestableSoyosourceModbus modbus;
    MockSoyosourceModbusDevice device;
    device.set_address(0x23);
    modbus.register_device(&device);

    std::vector<uint8_t> tail(MODBUS_FRAME.begin() + offset, MODBUS_FRAME.end());
    modbus.feed(concat({tail, MODBUS_FRAME}));

    EXPECT_EQ(device.call_count, 1) << "Tail starting at offset " << offset;
    EXPECT_EQ(device.received_data, MODBUS_FRAME_DATA) << "Tail starting at offset " << offset;
  }
}

TEST(SoyosourceModbusResyncTest, AlternatingTruncatedAndCompleteFramesDispatched) {
  TestableSoyosourceModbus modbus;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  modbus.register_device(&device);

  // Byte stream from a field log: frame tails (AC voltage, frequency, temperature, CRC) mixed with line
  // noise. The first byte is cut off: the captured 20 bytes happen to be a multiple of 4.
  std::vector<uint8_t> noise = {0xFF, 0x00, 0x00, 0x00, 0xEB, 0x64, 0x01, 0xDB, 0xFD, 0xBF,
                                0xFF, 0xFF, 0xFF, 0x4F, 0x00, 0xEC, 0x64, 0x01, 0xD0};
  modbus.feed(concat({noise, MODBUS_FRAME, noise, MODBUS_FRAME}));

  EXPECT_EQ(device.call_count, 2);
}

// Receive timeout in loop()

TEST(SoyosourceModbusLoopTest, PartialFrameKeptWhenLoopRunsLate) {
  TestableSoyosourceModbus dut;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  dut.register_device(&device);

  // loop() runs 200ms late, the rest of the frame is already waiting in the UART
  dut.receive({MODBUS_FRAME.begin(), MODBUS_FRAME.begin() + 6}, 1000);
  dut.receive({MODBUS_FRAME.begin() + 6, MODBUS_FRAME.end()}, 1200);

  EXPECT_EQ(device.call_count, 1);
  EXPECT_EQ(device.received_data, MODBUS_FRAME_DATA);
}

TEST(SoyosourceModbusLoopTest, PartialFrameKeptWithinTimeout) {
  TestableSoyosourceModbus dut;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  dut.register_device(&device);

  dut.receive({MODBUS_FRAME.begin(), MODBUS_FRAME.begin() + 6}, 1000);
  dut.receive({}, 1040);
  dut.receive({MODBUS_FRAME.begin() + 6, MODBUS_FRAME.end()}, 1045);

  EXPECT_EQ(device.call_count, 1);
  EXPECT_EQ(device.received_data, MODBUS_FRAME_DATA);
}

TEST(SoyosourceModbusLoopTest, PartialFrameDroppedAfterPauseOnWire) {
  TestableSoyosourceModbus dut;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  dut.register_device(&device);

  // loop() sees the UART empty for more than 50ms, so the truncated frame is dropped
  dut.receive({MODBUS_FRAME.begin(), MODBUS_FRAME.begin() + 6}, 1000);
  dut.receive({}, 1060);
  dut.receive(MODBUS_FRAME, 1100);

  EXPECT_EQ(device.call_count, 1);
  EXPECT_EQ(device.received_data, MODBUS_FRAME_DATA);
}

// Bus access: the power demands set the pace, status requests follow them

TEST(SoyosourceModbusBusTest, StatusRequestSentImmediatelyWithoutDemands) {
  TestableSoyosourceModbus dut;

  dut.at(1000);
  dut.query_status();

  EXPECT_EQ(dut.uart.tx, STATUS_REQUEST);
}

TEST(SoyosourceModbusBusTest, StatusRequestFollowsNextDemand) {
  TestableSoyosourceModbus dut;

  dut.at(1000);
  dut.send(0x24, 40);
  dut.at(2000);
  dut.query_status();
  dut.receive({}, 2500);
  EXPECT_EQ(dut.uart.tx, DEMAND_40W);

  dut.at(3000);
  dut.send(0x24, 80);

  EXPECT_EQ(dut.uart.tx, concat({DEMAND_40W, DEMAND_80W, STATUS_REQUEST}));
}

TEST(SoyosourceModbusBusTest, DemandsNeverDelayedByStatusRequests) {
  TestableSoyosourceModbus dut;

  // An inverter that never answers the status request
  dut.at(1000);
  dut.send(0x24, 40);
  dut.query_status();
  dut.at(1010);
  dut.send(0x24, 40);
  dut.at(1020);
  dut.send(0x24, 80);

  EXPECT_EQ(dut.uart.tx, concat({DEMAND_40W, DEMAND_40W, STATUS_REQUEST, DEMAND_80W}));
}

TEST(SoyosourceModbusBusTest, StatusAnswerReceivedBetweenDemands) {
  TestableSoyosourceModbus dut;
  MockSoyosourceModbusDevice device;
  device.set_address(0x23);
  dut.register_device(&device);

  dut.at(1000);
  dut.send(0x24, 40);
  dut.query_status();
  dut.at(3000);
  dut.send(0x24, 40);
  dut.receive(MODBUS_FRAME, 3040);

  EXPECT_EQ(device.call_count, 1);
  EXPECT_EQ(dut.uart.tx, concat({DEMAND_40W, DEMAND_40W, STATUS_REQUEST}));
}

TEST(SoyosourceModbusBusTest, PendingStatusRequestsMerged) {
  TestableSoyosourceModbus dut;

  dut.at(1000);
  dut.send(0x24, 40);
  dut.at(1100);
  dut.query_status();
  dut.at(1200);
  dut.query_status();
  dut.at(2000);
  dut.send(0x24, 40);

  EXPECT_EQ(dut.uart.tx, concat({DEMAND_40W, DEMAND_40W, STATUS_REQUEST}));
}

TEST(SoyosourceModbusBusTest, PendingStatusRequestSentWhenDemandsStop) {
  TestableSoyosourceModbus dut;

  dut.at(1000);
  dut.send(0x24, 40);
  dut.at(2000);
  dut.query_status();

  dut.receive({}, 11000);
  EXPECT_EQ(dut.uart.tx, DEMAND_40W);

  dut.receive({}, 11001);
  EXPECT_EQ(dut.uart.tx, concat({DEMAND_40W, STATUS_REQUEST}));

  // Sent once
  dut.receive({}, 12000);
  EXPECT_EQ(dut.uart.tx, concat({DEMAND_40W, STATUS_REQUEST}));
}

TEST(SoyosourceModbusBusTest, StatusRequestSentImmediatelyAfterDemandsStopped) {
  TestableSoyosourceModbus dut;

  dut.at(1000);
  dut.send(0x24, 40);
  dut.at(11001);
  dut.query_status();

  EXPECT_EQ(dut.uart.tx, concat({DEMAND_40W, STATUS_REQUEST}));
}

}  // namespace esphome::soyosource_modbus::testing
