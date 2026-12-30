#include <gtest/gtest.h>
#include <chrono>
#include <thread>

#include "core/APICommandQueue.h"

using namespace Phyxel::Core;

TEST(APICommandLifecycle, ExpiryWinsBeforeDispatch) {
    auto state = std::make_shared<APIRequestState>();
    APICommand cmd;
    cmd.requestState = state;

    EXPECT_TRUE(state->expireIfPending());
    EXPECT_TRUE(cmd.isExpired());
    EXPECT_FALSE(cmd.tryBeginExecution());
}

TEST(APICommandLifecycle, DispatchClaimPreventsTimeoutResponse) {
    auto state = std::make_shared<APIRequestState>();
    APICommand cmd;
    cmd.requestState = state;

    EXPECT_TRUE(cmd.tryBeginExecution());
    EXPECT_FALSE(state->expireIfPending());
    state->markCompleted();
    EXPECT_FALSE(cmd.isExpired());
}

TEST(APICommandQueue, DrainDropsExpiredRequests) {
    APICommandQueue queue;
    APICommand expired;
    expired.action = "stale_camera";
    expired.requestState = std::make_shared<APIRequestState>();
    ASSERT_TRUE(expired.requestState->expireIfPending());
    queue.push(std::move(expired));

    APICommand live;
    live.action = "live_edit";
    queue.push(std::move(live));

    std::vector<APICommand> drained;
    EXPECT_EQ(queue.drainCommands(drained), 1u);
    ASSERT_EQ(drained.size(), 1u);
    EXPECT_EQ(drained.front().action, "live_edit");
}

// Feedback 2026-12-29 skytest: "ready" was reported while game-loop calls expired. The queue now records when the game
// loop last drained it, so /api/status (answered off the loop) can say whether the loop is taking calls right now.
TEST(APICommandQueueTest, HeartbeatTracksTheGameLoopsDrains) {
    Phyxel::Core::APICommandQueue q;
    EXPECT_EQ(q.msSinceLastDrain(), -1);   // never drained
    std::vector<Phyxel::Core::APICommand> out;
    q.drainCommands(out);
    EXPECT_GE(q.msSinceLastDrain(), 0);
    EXPECT_LT(q.msSinceLastDrain(), 1000);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    EXPECT_GE(q.msSinceLastDrain(), 50);   // a stalled loop shows as a growing time since the last drain
    q.drainCommands(out);
    EXPECT_GE(q.lastDrainGapMs(), 50);     // ...and, once it drains again, as the gap it took
    EXPECT_LT(q.msSinceLastDrain(), 50);
    EXPECT_TRUE(q.responsive());           // short gaps: no stall recorded
    EXPECT_EQ(q.msSinceLastStall(), -1);
}
