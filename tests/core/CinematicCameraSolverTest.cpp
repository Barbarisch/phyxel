#include <gtest/gtest.h>

#include "core/CinematicCameraSolver.h"

#include <unordered_set>

using Phyxel::Core::CinematicCameraSolver;

namespace {
CinematicCameraSolver::Request baseRequest() {
    CinematicCameraSolver::Request request;
    request.position = {0.0f, 1.5f, 0.0f};
    request.aimAtTarget = true;
    request.target = {0.0f, 1.0f, 5.0f};
    request.actors.push_back({"pair", {-0.5f, 0.0f, 4.5f},
                                      {0.5f, 2.0f, 5.5f}});
    return request;
}
}

TEST(CinematicCameraSolverTest, ValidatesVisibleFramedPerspectivePose) {
    const auto result = CinematicCameraSolver::validate(baseRequest());
    EXPECT_TRUE(result.valid);
    EXPECT_TRUE(result.cameraClear);
    EXPECT_TRUE(result.targetVisible);
    EXPECT_TRUE(result.actorsFramed);
    EXPECT_NEAR(result.yaw, 90.0f, 0.01f);
}

TEST(CinematicCameraSolverTest, ReportsProjectionCollisionOcclusionAndFraming) {
    auto request = baseRequest();
    request.fovY = 2.0f;
    const auto occupied = [](const glm::vec3& point) {
        const glm::ivec3 cell(glm::floor(point));
        return cell == glm::ivec3(0, 1, 0) || cell == glm::ivec3(0, 1, 2);
    };
    const auto result = CinematicCameraSolver::validate(request, occupied);
    EXPECT_FALSE(result.valid);
    EXPECT_FALSE(result.projectionValid);
    EXPECT_FALSE(result.cameraClear);
    EXPECT_FALSE(result.targetVisible);
    EXPECT_FALSE(result.actorsFramed);
}

TEST(CinematicCameraSolverTest, DeterministicallyMovesLensAroundBlockingCell) {
    auto request = baseRequest();
    request.maxAdjustment = 1.0f;
    request.adjustmentStep = 0.5f;
    const auto occupied = [](const glm::vec3& point) {
        const glm::ivec3 cell(glm::floor(point));
        return cell == glm::ivec3(0, 1, 0);
    };
    const auto result = CinematicCameraSolver::solve(request, occupied);
    ASSERT_TRUE(result.valid);
    EXPECT_TRUE(result.solved);
    EXPECT_NEAR(result.adjustment, 0.5f, 0.01f);
    EXPECT_NE(result.position, request.position);
}

TEST(CinematicCameraSolverTest, WidensPerspectiveOnlyWhenActorBoundsNeedIt) {
    auto request = baseRequest();
    request.fovY = 20.0f;
    request.maxFovY = 60.0f;
    request.actors = {{"wide", {-2.0f, 0.0f, 4.5f}, {2.0f, 2.0f, 5.5f}}};
    const auto result = CinematicCameraSolver::solve(request);
    ASSERT_TRUE(result.valid);
    EXPECT_TRUE(result.solved);
    EXPECT_GT(result.fovY, request.fovY);
    EXPECT_LE(result.fovY, request.maxFovY);
}

TEST(CinematicCameraSolverTest, OrthographicFramingUsesAuthoredHalfHeight) {
    auto request = baseRequest();
    request.projection = CinematicCameraSolver::Projection::Orthographic;
    request.orthoHalfHeight = 0.25f;
    EXPECT_FALSE(CinematicCameraSolver::validate(request).actorsFramed);
    request.orthoHalfHeight = 2.0f;
    EXPECT_TRUE(CinematicCameraSolver::validate(request).valid);
}

// Feedback 2026-12-30 LOTR_FOFTR: an actor too big for the lens moved the camera (below the eyes, tilted up) before a
// wider lens was ever tried where it stood. A clear authored position keeps its place and widens the lens.
TEST(CinematicCameraSolverTest, WidensTheLensInPlaceBeforeMovingTheCamera) {
    auto request = baseRequest();
    request.fovY = 20.0f;
    request.maxFovY = 60.0f;
    request.actors = {{"wide", {-2.0f, 0.0f, 4.5f}, {2.0f, 2.0f, 5.5f}}};
    const auto result = CinematicCameraSolver::solve(request);
    ASSERT_TRUE(result.valid);
    EXPECT_FLOAT_EQ(result.adjustment, 0.0f);
    EXPECT_EQ(result.position, request.position);
    EXPECT_GT(result.fovY, request.fovY);
}
