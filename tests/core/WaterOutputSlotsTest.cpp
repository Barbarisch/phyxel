#include <gtest/gtest.h>

#include "core/water/WaterOutputSlots.h"

namespace {

using Phyxel::Core::Water::WaterOutputSlots;
using Phyxel::Core::Water::WaterFrameSync;

TEST(WaterOutputSlotsTest, ProducerNeverOverwritesTheDrawnOrGpuBusySlot) {
    WaterOutputSlots slots(3);

    const int first = slots.beginProduce(0);
    ASSERT_EQ(first, 0);
    EXPECT_EQ(slots.current(), -1);
    EXPECT_FALSE(slots.promoteReady());

    slots.finishProduce(first, 1);
    ASSERT_TRUE(slots.promoteReady());
    ASSERT_EQ(slots.current(), first);
    slots.markCurrentGraphicsUse(10);

    const int second = slots.beginProduce(9);
    ASSERT_EQ(second, 1);
    slots.finishProduce(second, 2);
    ASSERT_TRUE(slots.promoteReady());
    ASSERT_EQ(slots.current(), second);
    slots.markCurrentGraphicsUse(11);

    // Slot zero is no longer current, but graphics serial 10 still owns it.
    // The third slot must be used until that serial completes.
    EXPECT_EQ(slots.beginProduce(9), 2);
}

TEST(WaterOutputSlotsTest, RetiredSlotBecomesReusableOnlyAfterItsGraphicsSerialCompletes) {
    WaterOutputSlots slots(2);
    const int first = slots.beginProduce(0);
    slots.finishProduce(first, 1);
    ASSERT_TRUE(slots.promoteReady());
    slots.markCurrentGraphicsUse(10);

    const int second = slots.beginProduce(0);
    slots.finishProduce(second, 2);
    ASSERT_TRUE(slots.promoteReady());
    slots.markCurrentGraphicsUse(11);

    EXPECT_EQ(slots.beginProduce(9), -1);
    EXPECT_EQ(slots.beginProduce(10), first);
}

TEST(WaterFrameSyncTest, ThirdPressureSlotAvoidsBothInFlightGraphicsFrames) {
    WaterFrameSync sync;

    sync.beginFrame(0, 10);
    EXPECT_EQ(sync.pressureWriteSlot(), 0u);
    EXPECT_EQ(sync.graphicsValueBeforePressureWrite(), 0u);
    sync.recordPressureWrite(20, 101);

    // Graphics serial 11 consumes slot zero. Water can write slot one without
    // waiting for that graphics submission.
    sync.beginFrame(0, 11);
    EXPECT_EQ(sync.pressureReadSlot(), 0u);
    EXPECT_EQ(sync.pressureWriteSlot(), 1u);
    EXPECT_EQ(sync.graphicsValueBeforePressureWrite(), 0u);
    sync.recordPressureWrite(23, 102);

    // Graphics serial 12 consumes slot one while serial 11 is still pending.
    // The spare slot keeps water independent of both submissions.
    sync.beginFrame(0, 12);
    EXPECT_EQ(sync.pressureReadSlot(), 1u);
    EXPECT_EQ(sync.pressureWriteSlot(), 2u);
    EXPECT_EQ(sync.graphicsValueBeforePressureWrite(), 0u);
}

TEST(WaterFrameSyncTest, GraphicsWaitsForCurrentPressureAndSurfaceOutputsOnly) {
    WaterFrameSync sync;

    sync.beginFrame(0, 10);
    sync.recordPressureWrite(20, 101);
    sync.recordPressureWrite(23, 101);  // a later water volume writing the same future frame slot
    EXPECT_EQ(sync.graphicsValueBeforeWaterRead(17), 17u);
    EXPECT_EQ(sync.pressureReadTag(), 0u);

    // The next frame consumes the completed pressure output prepared by the
    // preceding frame, with that output's tag and timeline value.
    sync.beginFrame(0, 11);
    EXPECT_EQ(sync.graphicsValueBeforeWaterRead(17), 23u);
    EXPECT_EQ(sync.pressureReadTag(), 101u);

    sync.recordPressureWrite(29, 102);
    EXPECT_EQ(sync.graphicsValueBeforeWaterRead(31), 31u);

    sync.beginFrame(0, 12);
    EXPECT_EQ(sync.graphicsValueBeforeWaterRead(17), 29u);
    EXPECT_EQ(sync.pressureReadTag(), 102u);
}

TEST(WaterFrameSyncTest, ReuseWaitsOnlyWhenAllSparePressureSlotsAreStillOwnedByGraphics) {
    WaterFrameSync sync;

    sync.beginFrame(0, 10); sync.recordPressureWrite(20, 101);
    sync.beginFrame(0, 11); sync.recordPressureWrite(21, 102);
    sync.beginFrame(0, 12); sync.recordPressureWrite(22, 103);

    // Slot two is the current read. Slots zero and one are still owned by
    // graphics serials 11 and 12, so the oldest is selected with one exact wait.
    sync.beginFrame(10, 13);
    EXPECT_EQ(sync.pressureReadSlot(), 2u);
    EXPECT_EQ(sync.pressureWriteSlot(), 0u);
    EXPECT_EQ(sync.graphicsValueBeforePressureWrite(), 11u);
}

}  // namespace
