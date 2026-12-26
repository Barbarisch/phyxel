// See-through faces on kinematic objects (held items, doors, props) -- feedback 2026-12-25 (energy blades).
// A material with alpha < 0.99 must (1) mark its faces see-through (face word bits 28-31, drawn only by the OIT
// pass) and (2) not hide the faces of an opaque voxel it encloses: a glowing core inside a translucent shell keeps
// the faces you see it through.
#include <gtest/gtest.h>
#include "core/KinematicVoxelManager.h"
#include "core/MaterialRegistry.h"

using namespace Phyxel::Core;

namespace {

bool loadMaterials() {
    for (const char* p : {"resources/materials.json", "../resources/materials.json", "../../resources/materials.json"})
        if (MaterialRegistry::instance().loadFromJson(p)) return true;
    return false;
}

// a 3x3x3 block of cubes (1 m): the centre in `core`, the 26 around it in `shell`
std::vector<KinematicVoxel> cored(const std::string& core, const std::string& shell) {
    std::vector<KinematicVoxel> vs;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            for (int z = -1; z <= 1; ++z) {
                KinematicVoxel v;
                v.localPos = glm::vec3(x, y, z);
                v.materialName = (x == 0 && y == 0 && z == 0) ? core : shell;
                vs.push_back(v);
            }
    return vs;
}

struct Counts { int coreFaces = 0, clearFaces = 0, opaqueFaces = 0; uint32_t alpha4 = 0; };

Counts countFaces(const KinematicVoxelObject& o) {
    Counts c;
    for (const auto& f : o.faces) {
        const uint32_t a = f.faceId >> KINEMATIC_FACE_ALPHA_SHIFT;
        if (a) { ++c.clearFaces; c.alpha4 = a; } else ++c.opaqueFaces;
        if (glm::length(f.localPosition) < 1e-4f) ++c.coreFaces;
    }
    return c;
}

}  // namespace

TEST(KinematicSeeThroughFaces, AlphaQuantisation) {
    EXPECT_EQ(kinematicFaceAlpha4(1.0f), 0u);    // opaque
    EXPECT_EQ(kinematicFaceAlpha4(0.995f), 0u);
    EXPECT_EQ(kinematicFaceAlpha4(0.32f), 5u);   // round(5.12)
    EXPECT_EQ(kinematicFaceAlpha4(0.02f), 1u);   // never 0 for a see-through material
    EXPECT_EQ(kinematicFaceAlpha4(0.98f), 15u);
}

TEST(KinematicSeeThroughFaces, CoreInsideGlassShellKeepsItsFaces) {
    ASSERT_TRUE(loadMaterials());
    ASSERT_NE(MaterialRegistry::instance().getMaterial("Glass"), nullptr);
    KinematicVoxelManager kin;
    // prediction: shell = 26 cubes whose outer surface is 6 x 9 = 54 faces (inner shell/shell and shell/core faces
    // culled); the opaque core's 6 faces all kept, because only opaque cells cover an opaque face.
    const std::string id = kin.add("blade", cored("Stone", "Glass"));
    const Counts c = countFaces(kin.getObjects().at(id));
    EXPECT_EQ(c.coreFaces, 6);
    EXPECT_EQ(c.opaqueFaces, 6);
    EXPECT_EQ(c.clearFaces, 54);
    EXPECT_EQ(c.alpha4, kinematicFaceAlpha4(MaterialRegistry::instance().getMaterial("Glass")->alpha));
}

TEST(KinematicSeeThroughFaces, AllOpaqueBlockIsUnchanged) {
    ASSERT_TRUE(loadMaterials());
    KinematicVoxelManager kin;
    // control: the same block all opaque -- 54 outer faces, the core fully culled, nothing see-through
    const std::string id = kin.add("block", cored("Stone", "Stone"));
    const Counts c = countFaces(kin.getObjects().at(id));
    EXPECT_EQ(c.coreFaces, 0);
    EXPECT_EQ(c.opaqueFaces, 54);
    EXPECT_EQ(c.clearFaces, 0);
}
