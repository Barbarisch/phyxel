// Merge miss 6a (docs/archive/VoxFoundMerge.md section 6): the switched world's grass chunks are culled like main's chunk grass
// was -- by the padded grass radius AND the camera frustum. The rule before the fix was distance only, so a grass
// chunk right behind the camera was drawn (CharacterTestbed: Grass 3.83 ms merged vs 1.38 ms main, same frame).
#include "graphics/VoxFoundGrassCull.h"
#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>

using namespace Phyxel;

namespace {
// The camera at (16, 20, 16) looking down -Z, 70 degree vertical FOV (GL convention, as FrustumTest builds it).
const glm::vec3 kCam(16.0f, 20.0f, 16.0f);
Utils::Frustum viewFrustum() {
    const glm::mat4 proj = glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    const glm::mat4 view = glm::lookAt(kCam, kCam + glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
    Utils::Frustum f;
    f.extractFromMatrix(proj * view, Utils::Frustum::ClipConvention::ForwardNegOneToOne);
    return f;
}
constexpr float kPadded = 100.0f + 27.8f;   // grass radius 100 + the caller's half-diagonal pad
}  // namespace

TEST(VoxFoundGrassCull, ChunkInFrontIsDrawn) {
    const auto f = viewFrustum();
    float d = -1.0f;
    EXPECT_TRUE(Graphics::voxFoundGrassChunkInView(glm::vec3(0, 0, -64), kCam, kPadded, &f, &d));
    EXPECT_NEAR(d, glm::length(glm::vec3(16, 16, -48) - kCam), 1e-3f);
}

TEST(VoxFoundGrassCull, ChunkBehindTheCameraIsNotDrawn) {   // the red: distance only drew it
    const auto f = viewFrustum();
    EXPECT_FALSE(Graphics::voxFoundGrassChunkInView(glm::vec3(0, 0, 64), kCam, kPadded, &f));
    EXPECT_FALSE(Graphics::voxFoundGrassChunkInView(glm::vec3(0, 0, 96), kCam, kPadded, &f));
}

TEST(VoxFoundGrassCull, ChunkTheCameraStandsInIsDrawn) {   // the camera's own chunk always intersects its frustum
    const auto f = viewFrustum();
    EXPECT_TRUE(Graphics::voxFoundGrassChunkInView(glm::vec3(0, 0, 0), kCam, kPadded, &f));
}

TEST(VoxFoundGrassCull, ChunkStraddlingTheViewEdgeIsDrawn) {   // conservative: any overlap keeps the chunk
    const auto f = viewFrustum();
    // Directly left of the view axis at 40 m depth the half-width is ~50 m; a chunk whose box spans x -64..-32 at
    // z -56..-24 reaches inside (its inner edge x -32 is 48 m left of the camera at a depth of up to 40 m).
    EXPECT_TRUE(Graphics::voxFoundGrassChunkInView(glm::vec3(-64, 0, -56), kCam, kPadded, &f));
}

TEST(VoxFoundGrassCull, BeyondTheRadiusIsNotDrawnEvenInView) {
    const auto f = viewFrustum();
    EXPECT_FALSE(Graphics::voxFoundGrassChunkInView(glm::vec3(0, 0, -320), kCam, kPadded, &f));
}

TEST(VoxFoundGrassCull, ControlWithoutAFrustumDistanceOnly) {   // null frustum keeps the distance rule
    EXPECT_TRUE(Graphics::voxFoundGrassChunkInView(glm::vec3(0, 0, 64), kCam, kPadded, nullptr));
    EXPECT_FALSE(Graphics::voxFoundGrassChunkInView(glm::vec3(0, 0, 320), kCam, kPadded, nullptr));
}
