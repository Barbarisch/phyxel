#include <gtest/gtest.h>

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
