// WorldEditorRoutingTest -- docs/VoxelFoundationPlan.md F7.4 E1 (prediction: docs/evidence/voxfound_f7_prediction.txt):
// With an IWorldEditor set, hover, break, and place operate on exactly one 1/8-m voxel.
// Headless: no window, so the hover is the camera's forward ray.

#include <gtest/gtest.h>

#include <vector>

#include "core/ChunkManager.h"
#include "scene/IWorldEditor.h"
#include "scene/VoxelInteractionSystem.h"

using namespace Phyxel;

namespace {

struct Call {
    glm::ivec3 voxel;
    int size;
    std::string material;
};

class FakeEditor : public IWorldEditor {
public:
    WorldEditHit next;
    mutable int picks = 0;
    mutable glm::vec3 lastOrigin{0.0f}, lastDir{0.0f};
    mutable float lastMaxMetres = 0.0f;
    std::vector<Call> calls;
    WorldEditHit pick(const glm::vec3& origin, const glm::vec3& dir, float maxMetres) const override {
        ++picks;
        lastOrigin = origin;
        lastDir = dir;
        lastMaxMetres = maxMetres;
        return next;
    }
    size_t brush(const glm::ivec3& voxel, int size, const std::string& material) override {
        calls.push_back({voxel, size, material});
        return size_t(size) * size * size;
    }
};

}  // namespace

TEST(WorldEditorRouting, HoverBreakAndPlaceGoToTheEditor) {
    ChunkManager cm;
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    VoxelInteractionSystem vis(&cm, nullptr, nullptr, nullptr);
    FakeEditor ed;
    ed.next.hit = true;
    ed.next.voxel = {-100, 50, 200};
    ed.next.normal = {0, 1, 0};
    ed.next.hitPoint = {-12.25f, 6.25f, 25.5f};
    ed.next.material = "Dirt";
    std::vector<glm::ivec3> changed;
    vis.setVoxelChangeCallback([&](const glm::ivec3& c) { changed.push_back(c); });
    vis.setMaterialProvider([] { return std::string("Bricks"); });
    vis.setWorldEditor(&ed);
    const glm::vec3 cam(1.0f, 2.0f, 3.0f), front(0.0f, -1.0f, 0.0f), up(0.0f, 0.0f, 1.0f);
    auto hover = [&] { vis.updateMouseHover(cam, front, up, 400.0, 300.0, false); };

    hover();
    EXPECT_EQ(ed.picks, 1);
    EXPECT_EQ(ed.lastOrigin, cam);
    EXPECT_EQ(ed.lastDir, front) << "no window: the camera's forward ray";
    EXPECT_FLOAT_EQ(ed.lastMaxMetres, 400.0f) << "editor hover must retain the old long-distance reach";
    EXPECT_TRUE(vis.hasHoveredCube());
    ASSERT_TRUE(vis.getCurrentHoveredLocation().isValid());
    EXPECT_EQ(vis.getCurrentHoveredLocation().worldPos, glm::ivec3(-13, 6, 25));
    EXPECT_EQ(vis.getCurrentHoveredLocation().localPos, glm::ivec3(4, 2, 0));
    EXPECT_EQ(vis.getCurrentHoveredLocation().hitNormal, glm::vec3(0, 1, 0));
    EXPECT_EQ(vis.getCurrentHoveredLocation().hitPoint, ed.next.hitPoint);

    glm::vec3 boxMin, boxMax;
    ASSERT_TRUE(vis.getHoveredVoxelBounds(boxMin, boxMax));
    EXPECT_EQ(boxMin, glm::vec3(-12.5f, 6.25f, 25.0f));
    EXPECT_EQ(boxMax, glm::vec3(-12.375f, 6.375f, 25.125f));

    vis.breakHoveredVoxel();
    hover(); vis.placeVoxelAtHover();
    ASSERT_EQ(ed.calls.size(), 2u);
    const glm::ivec3 hit(-100, 50, 200), front1(-100, 51, 200);
    EXPECT_EQ(ed.calls[0].size, 1);
    EXPECT_EQ(ed.calls[0].voxel, hit);
    EXPECT_EQ(ed.calls[0].material, "");
    EXPECT_EQ(ed.calls[1].size, 1);
    EXPECT_EQ(ed.calls[1].voxel, front1);
    EXPECT_EQ(ed.calls[1].material, "Bricks");
    ASSERT_EQ(changed.size(), 2u);
    EXPECT_EQ(changed[0], glm::ivec3(-13, 6, 25)) << "the edit's cube (floor division: x -100 -> -13)";
    EXPECT_EQ(vis.lastEditVoxels(), 1u);

    // nothing hovered: no brush
    ed.next.hit = false;
    hover();
    vis.breakHoveredVoxel();
    EXPECT_EQ(ed.calls.size(), 2u);
    EXPECT_FALSE(vis.hasHoveredCube());
    EXPECT_FALSE(vis.getCurrentHoveredLocation().isValid());
    EXPECT_FALSE(vis.getHoveredVoxelBounds(boxMin, boxMax));

    // the control: no editor -> today's path, the editor is never called
    vis.setWorldEditor(nullptr);
    EXPECT_FALSE(vis.hasHoveredCube());
    ed.next.hit = true;
    const int picks = ed.picks;
    hover();
    vis.breakHoveredVoxel();
    vis.placeVoxelAtHover();
    EXPECT_EQ(ed.picks, picks);
    EXPECT_EQ(ed.calls.size(), 2u);
}
