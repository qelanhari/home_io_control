/// @file zone_transfer_test.cpp
/// @brief The frames of a Zone Control read and write, and how each ends.

#include "zone_transfer.h"

#include "proto_constants.h"

#include <gtest/gtest.h>

using namespace esphome::home_io_control;
using namespace esphome::home_io_zone_control;

namespace {

using Bytes = std::vector<uint8_t>;
constexpr uint8_t OWN[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
constexpr uint8_t UNIT[NODE_ID_SIZE] = {0xA1, 0xB2, 0xC3};

/// Command and data of the next request; empty when the transfer sends nothing more.
Bytes next(ZoneTransfer &transfer) {
  IoFrame request;
  if (!transfer.next_request(OWN, UNIT, request))
    return {};
  Bytes bytes{request.cmd};
  bytes.insert(bytes.end(), request.data, request.data + request.data_len);
  return bytes;
}

void answer(ZoneTransfer &transfer, uint8_t cmd, const Bytes &data) {
  IoFrame reply{};
  ASSERT_TRUE(set_cmd(reply, cmd, data.data(), static_cast<uint8_t>(data.size())));
  transfer.on_answer(RecordedAnswer::REPLY, reply);
}

}  // namespace

TEST(ZoneTransfer, AWholeTableIsReadInTwoBlocks) {
  ZoneTransfer transfer({false, 0x01E4, {}});
  EXPECT_EQ(next(transfer), (Bytes{0x46, 0x08, 0x0C, 0x00, 0x10, 0x01, 0x01, 0xE4, 0x00, 0x00}));
  answer(transfer, 0x47, {0x00, 0x00, 0x00, 0x00});
  EXPECT_EQ(transfer.gap_ms(), 450u);
  EXPECT_EQ(next(transfer), (Bytes{0x46, 0x08, 0x0C, 0x00, 0x10, 0x02, 0x01, 0xE4, 0x00, 0x00}));
  answer(transfer, 0x47, {0x0D, 0x01, 0x00, 33});
  EXPECT_EQ(transfer.gap_ms(), 60u);
  EXPECT_EQ(next(transfer), (Bytes{0x4A, 0x0D, 0x00, 0x02}));
  Bytes block(3 + 18, 0xFF);
  block[0] = 0x0D, block[1] = 0, block[2] = 2, block[3] = 0x80;
  answer(transfer, 0x4B, block);
  EXPECT_EQ(next(transfer), (Bytes{0x4A, 0x0D, 0x00, 0x01}));
  block.resize(3 + 15);
  block[2] = 1;
  answer(transfer, 0x4B, block);
  EXPECT_EQ(next(transfer), (Bytes{0x4A, 0x0D, 0x00, 0x00})) << "the close";
  answer(transfer, 0x4B, {0x0D, 0x00, 0x00});
  EXPECT_TRUE(transfer.done());
  EXPECT_EQ(transfer.outcome(), Outcome::OK);
  EXPECT_EQ(transfer.value().size(), 33u);
}

TEST(ZoneTransfer, ATargetIsWrittenAsTheRecordedFrames) {
  ZoneTransfer transfer({true, 0x01E8, {0x00, 0xC8}});
  EXPECT_EQ(next(transfer), (Bytes{0x48, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x01, 0xE8, 0x00, 0x02}));
  answer(transfer, 0x49, {0x4F, 0x00, 0x00, 0x02});
  EXPECT_EQ(next(transfer), (Bytes{0x4A, 0x4F, 0x00, 0x01, 0x00, 0xC8}));
  answer(transfer, 0x4B, {0x4F, 0x00, 0x01});
  EXPECT_EQ(next(transfer), (Bytes{0x4A, 0x4F, 0x00, 0x00}));
  answer(transfer, 0x4B, {0x4F, 0x00, 0x00});
  EXPECT_EQ(transfer.outcome(), Outcome::OK);
}

TEST(ZoneTransfer, TheModeAndTheSwitchesAreWrittenAsOneByte) {
  for (const uint16_t offset : {0x0027, 0x01BC, 0x01D4}) {
    ZoneTransfer transfer({true, offset, {0x01}});
    const Bytes open = next(transfer);
    ASSERT_EQ(open.size(), 10u) << offset;
    EXPECT_EQ(open.back(), 1);
  }
}

TEST(ZoneTransfer, NothingIsSentForAnEntryOrAValueOutsideTheWriteTable) {
  for (const Operation &operation : {Operation{true, 0x018A, {0x00, 0xC8}}, Operation{true, 0x01E8, {0x01, 0x40}},
                                     Operation{true, 0x0027, {0x03}}, Operation{true, 0x01ED, {0x00, 0xC8}}}) {
    ZoneTransfer transfer(operation);
    EXPECT_TRUE(next(transfer).empty()) << operation.offset;
    EXPECT_EQ(transfer.outcome(), Outcome::FAILED);
  }
}

TEST(ZoneTransfer, ABusyUnitDeclines) {
  ZoneTransfer reading({false, 0x01CD, {}});
  next(reading);
  answer(reading, 0x47, {0x00, 0x06, 0x00, 0x00});
  next(reading);
  answer(reading, 0x47, {0x00, 0x06, 0x00, 0x00});
  EXPECT_EQ(reading.outcome(), Outcome::DECLINED);
  EXPECT_EQ(reading.status(), 6);
  ZoneTransfer writing({true, 0x0027, {0x01}});
  next(writing);
  answer(writing, 0x49, {0x00, 0x06, 0x00, 0x01});
  EXPECT_EQ(writing.outcome(), Outcome::DECLINED);
}

TEST(ZoneTransfer, ASilentUnitGetsOneOpenOnly) {
  ZoneTransfer transfer({false, 0x01BB, {}});
  next(transfer);
  transfer.on_answer(RecordedAnswer::SILENT, IoFrame{});
  EXPECT_TRUE(transfer.done());
  EXPECT_TRUE(next(transfer).empty());
  EXPECT_EQ(transfer.outcome(), Outcome::NO_ANSWER);
}

TEST(ZoneTransfer, AnAbandonedTransferIsClosedOnlyOnceTheUnitOpenedIt) {
  ZoneTransfer unopened({true, 0x0027, {0x01}});
  next(unopened);
  unopened.abandon();
  EXPECT_TRUE(unopened.done());
  ZoneTransfer opened({true, 0x0027, {0x01}});
  next(opened);
  answer(opened, 0x49, {0x4F, 0x00, 0x00, 0x01});
  opened.abandon();
  EXPECT_EQ(next(opened), (Bytes{0x4A, 0x4F, 0x00, 0x00}));
  answer(opened, 0x4B, {0x4F, 0x00, 0x00});
  EXPECT_EQ(opened.outcome(), Outcome::FAILED);
}
