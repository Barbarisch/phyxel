#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include "core/voxfound/PortalVisibility.h"

using namespace Phyxel::Core::VoxFound;

namespace {

PortalVisibility corridor() {
    PortalVisibility v;
    v.rooms = {
        {"bridge", {-4.0f, -2.0f, -2.0f}, {4.0f, 2.0f, 2.0f}},
        {"hall", {-4.0f, -2.0f, -12.0f}, {4.0f, 2.0f, -2.0f}},
        {"engine", {-4.0f, -2.0f, -22.0f}, {4.0f, 2.0f, -12.0f}},
        {"sealed", {8.0f, -2.0f, -12.0f}, {16.0f, 2.0f, -2.0f}},
    };
    v.portals = {
        {"bridge", "hall", {-1.0f, -1.0f, -2.1f}, {1.0f, 1.0f, -1.9f}, true},
        {"hall", "engine", {-1.0f, -1.0f, -12.1f}, {1.0f, 1.0f, -11.9f}, true},
        {"hall", "sealed", {3.9f, -1.0f, -8.0f}, {4.1f, 1.0f, -6.0f}, false},
    };
    return v;
}

TEST(PortalVisibility, TraversesOnlyOpenAperturesVisibleThroughTheChain) {
    const PortalVisibility v = corridor();
    const glm::vec3 camera(0.0f, 0.0f, 0.0f);
    const glm::mat4 view = glm::lookAt(camera, camera + glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
    const glm::mat4 projection = glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.05f, 100.0f);
    const auto visible = v.visibleRooms(camera, projection * view);
    ASSERT_EQ(visible.size(), 4u);
    EXPECT_TRUE(visible[0]);
    EXPECT_TRUE(visible[1]);
    EXPECT_TRUE(visible[2]);
    EXPECT_FALSE(visible[3]);
}

TEST(PortalVisibility, ExteriorCameraAndUnclassifiedHullAreConservative) {
    const PortalVisibility v = corridor();
    const auto visible = v.visibleRooms({100.0f, 20.0f, 50.0f}, glm::mat4(1.0f));
    EXPECT_TRUE(std::all_of(visible.begin(), visible.end(), [](char x) { return x != 0; }));
    EXPECT_TRUE(v.clusterVisible({40.0f, 40.0f, 40.0f}, {41.0f, 41.0f, 41.0f}, visible));
}

TEST(PortalVisibility, ClustersInHiddenRoomsAreRejectedAtSubChunkGranularity) {
    const PortalVisibility v = corridor();
    const std::vector<char> onlyBridge{1, 0, 0, 0};
    EXPECT_TRUE(v.clusterVisible({-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, onlyBridge));
    EXPECT_FALSE(v.clusterVisible({9.0f, -1.0f, -8.0f}, {10.0f, 1.0f, -7.0f}, onlyBridge));
}

TEST(PortalVisibility, DeepCorridorHasNoHiddenRoomCountLimit) {
    PortalVisibility v;
    constexpr int kRooms = 100;
    for (int i = 0; i < kRooms; ++i) {
        const float nearZ = -2.0f * i + 1.0f;
        const float farZ = nearZ - 2.0f;
        v.rooms.push_back({"r" + std::to_string(i), {-2.0f, -2.0f, farZ}, {2.0f, 2.0f, nearZ}});
        if (i) {
            const float z = nearZ;
            v.portals.push_back({"r" + std::to_string(i - 1), "r" + std::to_string(i),
                                 {-0.75f, -1.0f, z - 0.01f}, {0.75f, 1.0f, z + 0.01f}, true});
        }
    }
    const glm::vec3 camera(0.0f, 0.0f, 0.0f);
    const glm::mat4 view = glm::lookAt(camera, camera + glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
    const glm::mat4 projection = glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.05f, 1000.0f);
    const auto visible = v.visibleRooms(camera, projection * view);
    EXPECT_EQ(std::count(visible.begin(), visible.end(), char(1)), kRooms);
}

// Feedback 2026-12-29 LOTR_FOFTR: from inside a sealed room the whole exterior terrain was drawn. A portal to the
// reserved room "outside" makes the exterior cullable: drawn through an open door, hidden behind a closed one, always
// drawn from outside. Without such a portal nothing changes (above).
TEST(PortalVisibility, TheOutsideIsCulledFromASealedRoomAndSeenThroughAnOpenDoor) {
    PortalVisibility v;
    v.rooms = {{"room", {-4.0f, -2.0f, -4.0f}, {4.0f, 2.0f, 4.0f}}};
    v.portals = {{"room", PortalVisibility::kOutside, {-1.0f, -1.0f, -4.1f}, {1.0f, 1.0f, -3.9f}, false}};
    ASSERT_TRUE(v.exteriorCulled());
    const glm::vec3 camera(0.0f, 0.0f, 0.0f);
    const glm::mat4 view = glm::lookAt(camera, camera + glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
    const glm::mat4 projection = glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.05f, 500.0f);
    const glm::vec3 terrainLo(-50.0f, -10.0f, -60.0f), terrainHi(-40.0f, -5.0f, -50.0f);   // in no room

    auto sealed = v.visibleRooms(camera, projection * view);
    ASSERT_EQ(sealed.size(), 2u);
    EXPECT_TRUE(sealed[0]);
    EXPECT_FALSE(v.clusterVisible(terrainLo, terrainHi, sealed)) << "a closed door hides the exterior";
    EXPECT_TRUE(v.clusterVisible({-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, sealed)) << "the room itself is drawn";

    v.portals[0].open = true;
    auto open = v.visibleRooms(camera, projection * view);
    EXPECT_TRUE(v.clusterVisible(terrainLo, terrainHi, open)) << "an open door in view shows the exterior";

    const glm::mat4 away = glm::lookAt(camera, camera + glm::vec3(0, 0, 1), glm::vec3(0, 1, 0));
    auto behind = v.visibleRooms(camera, projection * away);
    EXPECT_FALSE(v.clusterVisible(terrainLo, terrainHi, behind)) << "an open door behind the camera shows nothing";

    auto fromOutside = v.visibleRooms({100.0f, 0.0f, 100.0f}, projection * view);
    EXPECT_TRUE(std::all_of(fromOutside.begin(), fromOutside.end(), [](char x) { return x != 0; }));
    EXPECT_TRUE(v.clusterVisible(terrainLo, terrainHi, fromOutside));
}

} // namespace
