#include <gtest/gtest.h>
#include "graphics/AnimationSystem.h"

#include <cstdio>
#include <fstream>

using namespace Phyxel;

// EndarSpire2 2026-12-27: an imported character's glTF metallic/roughness must survive into the .anim. A Box line
// may carry "roughness metallic" after its "r g b"; boxes without them keep the appearance's surface (unset).
TEST(AnimBoxSurface, BoxLinesCarryOptionalRoughnessAndMetallic) {
    const char* path = "anim_box_surface_test.anim";
    {
        std::ofstream f(path);
        f << "SKELETON\nBoneCount 1\nBone 0 Root -1 0 0 0 0 0 0 1 1 1 1\n"
             "MODEL\nBoxCount 3\n"
             "Box 0 0.1 0.1 0.1 0 0 0\n"
             "Box 0 0.1 0.1 0.1 0 0.1 0 0.8 0.1 0.1\n"
             "Box 0 0.1 0.1 0.1 0 0.2 0 0.8 0.1 0.1 0.28 0.9\n";
    }
    Skeleton skeleton;
    std::vector<AnimationClip> clips;
    VoxelModel model;
    AnimationSystem anim;
    ASSERT_TRUE(anim.loadFromFile(path, skeleton, clips, model));
    std::remove(path);
    ASSERT_EQ(model.shapes.size(), 3u);
    EXPECT_LT(model.shapes[0].surface.x, 0.0f);   // no colour, no surface
    EXPECT_LT(model.shapes[1].surface.x, 0.0f);   // colour only
    EXPECT_GT(model.shapes[1].color.a, 0.0f);
    EXPECT_FLOAT_EQ(model.shapes[2].surface.x, 0.28f);
    EXPECT_FLOAT_EQ(model.shapes[2].surface.y, 0.9f);
}
