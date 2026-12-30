// Render-only decals (feedback 2026-12-16: authored damage / scorch / dirt / signage on imported levels): one textured
// quad, continuous UVs, no collision, replaced by a reload.
#include "core/ChunkStreamingManager.h"
#include "core/Decals.h"
#include "core/GameDefinitionLoader.h"
#include "core/KinematicVoxelManager.h"
#include "core/MaterialRegistry.h"

#include <gtest/gtest.h>

using namespace Phyxel;
using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
void ensureMaterials() {
    auto& r = MaterialRegistry::instance();
    if (!r.hasMaterial("Stone")) r.loadFromJson("resources/materials.json");
}
json scorch() {
    return {{"id", "scorch"}, {"material", "Stone"}, {"position", {{"x", 4.0}, {"y", 2.0}, {"z", 6.0}}},
            {"normal", {{"x", 1.0}, {"y", 0.0}, {"z", 0.0}}}, {"size", {{"w", 2.0}, {"h", 1.0}}},
            {"uv", {{"offset", {0.25, 0.0}}, {"scale", {0.5, 1.0}}}}, {"tint", "#ff8040"}};
}
}  // namespace

TEST(Decals, ParsesTheGameJsonShape) {
    DecalDef d;
    std::string err;
    ASSERT_TRUE(parseDecal(scorch(), d, err)) << err;
    EXPECT_EQ(d.id, "scorch");
    EXPECT_EQ(d.size, glm::vec2(2.0f, 1.0f));
    EXPECT_EQ(d.uvOffset, glm::vec2(0.25f, 0.0f));
    EXPECT_EQ(d.uvScale, glm::vec2(0.5f, 1.0f));
    EXPECT_EQ(d.tint, 0xff8040u);
    EXPECT_NEAR(d.depthBias, 0.004f, 1e-6f);
}

TEST(Decals, MalformedEntriesSayWhichField) {
    auto refused = [](json j, const std::string& word) {
        DecalDef d;
        std::string err;
        EXPECT_FALSE(parseDecal(j, d, err)) << j.dump();
        EXPECT_NE(err.find(word), std::string::npos) << err;
    };
    json j = scorch();
    j.erase("id");
    refused(j, "id");
    j = scorch();
    j.erase("material");
    refused(j, "material");
    j = scorch();
    j["normal"] = {{"x", 0}, {"y", 0}, {"z", 0}};
    refused(j, "normal");
    j = scorch();
    j["size"] = {{"w", -1}, {"h", 1}};
    refused(j, "size");
    j = scorch();
    j["tint"] = "orange";
    refused(j, "tint");
    j = scorch();
    j["uv"] = {{"scale", {0, 1}}};
    refused(j, "uv.scale");
    j = scorch();
    j["depthBias"] = 2.0;
    refused(j, "depthBias");
}

TEST(Decals, TheQuadFacesItsNormalAndSitsJustOffTheSurface) {
    for (const glm::vec3 n : {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, -1),
                              glm::normalize(glm::vec3(1, 1, 0))}) {
        for (float spin : {0.0f, 37.0f}) {
            DecalDef d;
            d.position = {4, 2, 6};
            d.normal = n;
            d.spinDegrees = spin;
            const glm::mat4 m = decalTransform(d);
            const glm::vec3 x(m[0]), y(m[1]), z(m[2]);
            EXPECT_NEAR(glm::length(z - n), 0.0f, 1e-5f) << "local +Z must be the normal";
            EXPECT_NEAR(glm::dot(x, y), 0.0f, 1e-5f);
            EXPECT_NEAR(glm::length(glm::cross(x, y) - z), 0.0f, 1e-5f) << "right-handed (winding preserved)";
            EXPECT_NEAR(glm::length(glm::vec3(m[3]) - (d.position + n * d.depthBias)), 0.0f, 1e-5f);
        }
    }
    DecalDef wall;
    wall.normal = {1, 0, 0};
    EXPECT_NEAR(glm::vec3(decalTransform(wall)[1]).y, 1.0f, 1e-5f) << "a wall decal's image is upright";
}

TEST(Decals, AddListReplaceRemove) {
    ensureMaterials();
    KinematicVoxelManager kvm;
    DecalDef d;
    std::string err;
    ASSERT_TRUE(parseDecal(scorch(), d, err)) << err;
    ASSERT_TRUE(addDecal(kvm, d, err)) << err;
    ASSERT_TRUE(addDecal(kvm, d, err)) << err;   // same id again: replaces, never doubles
    json list = listDecals(kvm);
    ASSERT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0]["id"], "scorch");
    EXPECT_FLOAT_EQ(list[0]["size"]["w"].get<float>(), 2.0f);
    const auto& obj = kvm.getObjects().begin()->second;
    ASSERT_EQ(obj.faces.size(), 1u);
    EXPECT_TRUE(obj.voxels.empty()) << "a decal is no voxels";
    EXPECT_FALSE(obj.blocksCharacters);
    EXPECT_FALSE(obj.pushesDebris);
    EXPECT_EQ(obj.faces[0].uvOffset, glm::vec2(0.25f, 0.0f));
    EXPECT_EQ(obj.faces[0].uvScale, glm::vec2(0.5f, 1.0f));
    EXPECT_EQ(obj.faces[0].textureIndex, MaterialRegistry::instance().getTextureIndex("Stone", 0));
    EXPECT_EQ((obj.faces[0].faceId >> 3) & 0xFFFFFFu, 0xff8040u);

    d.material = "NoSuchMaterial";
    EXPECT_FALSE(addDecal(kvm, d, err));
    EXPECT_NE(err.find("unknown material"), std::string::npos);
    EXPECT_TRUE(removeDecal(kvm, "scorch"));
    EXPECT_FALSE(removeDecal(kvm, "scorch"));
    EXPECT_EQ(kvm.count(), 0u);

    const json r = decalCommand(nullptr, "list", json::object());
    EXPECT_FALSE(r.value("success", true));
}

TEST(Decals, TheLoaderPlacesValidatesAndAReloadReplaces) {
    ensureMaterials();
    KinematicVoxelManager kvm;
    kvm.add("door_leaf", {KinematicVoxel{}});   // something else in the manager: a reload must not touch it
    GameSubsystems sub;
    sub.kinematicVoxelManager = &kvm;
    json def = {{"name", "DecalTest"}, {"decals", json::array({scorch()})}};
    auto r = GameDefinitionLoader::load(def, sub);
    ASSERT_TRUE(r.success) << r.error;
    EXPECT_EQ(r.decalsPlaced, 1);
    json second = scorch();
    second["id"] = "dirt";
    def["decals"] = json::array({second});
    r = GameDefinitionLoader::load(def, sub);
    ASSERT_TRUE(r.success) << r.error;
    const json list = listDecals(kvm);
    ASSERT_EQ(list.size(), 1u) << "the reload must replace the earlier set";
    EXPECT_EQ(list[0]["id"], "dirt");
    EXPECT_EQ(kvm.count(), 2u) << "the non-decal object survives";

    // Feedback 2026-12-28 (EndarSpire2): set_npc_active / spawn_npc load {"npcs":[...]} through the same loader; that
    // partial load wiped every scene decal. It must leave them alone.
    GameDefinitionLoader::load({{"npcs", json::array()}}, sub);   // no NPC manager here: only what survives matters
    EXPECT_EQ(listDecals(kvm).size(), 1u) << "a partial (npcs-only) load must not clear the level's decals";

    def["decals"] = json::array({scorch(), scorch()});
    auto v = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(v.first);
    EXPECT_NE(v.second.find("duplicate id"), std::string::npos) << v.second;
}

// Feedback 2026-12-17: a decal half a voxel below a template's top face reported success and never showed. With the
// host's solid read set, a buried quad is refused and the error points at the face; one on the face is placed.
TEST(Decals, ABuriedQuadIsRefusedAndNamesTheSurface) {
    ensureMaterials();
    // A 1/8 m slab: the voxel row y in [30.75, 30.875) is solid.
    setDecalSolidQuery([](const glm::vec3& p) { return p.y >= 30.75f && p.y < 30.875f; });
    KinematicVoxelManager kvm;
    DecalDef d;
    std::string err;
    ASSERT_TRUE(parseDecal({{"id", "cursor"}, {"material", "Stone"},
                            {"position", {{"x", 32.125}, {"y", 30.8125}, {"z", 21.125}}},
                            {"normal", {{"x", 0}, {"y", 1}, {"z", 0}}}, {"depthBias", 0.02}},
                           d, err)) << err;
    EXPECT_FALSE(addDecal(kvm, d, err));
    EXPECT_NE(err.find("inside solid geometry"), std::string::npos) << err;
    EXPECT_NE(err.find("30.8"), std::string::npos) << "names the surface point: " << err;
    EXPECT_TRUE(listDecals(kvm).empty()) << "nothing is left behind";

    d.position.y = 30.875f;   // on the top face (+ the 4 mm default bias would also clear it)
    d.depthBias = 0.004f;
    EXPECT_TRUE(addDecal(kvm, d, err)) << err;
    EXPECT_EQ(listDecals(kvm).size(), 1u);
    setDecalSolidQuery({});
}

// Feedback 2026-12-19 (EndarSpire2): on a cold boot the switched world is not up when the definition loads, so the
// structures are deferred and the decal check sees empty space - a project-file decal inside the floor loaded as
// visible while the live add refused the same placement. Once the deferred structures are in, project decals are
// checked again: a buried one is removed and reported, one on the face stays.
TEST(Decals, ProjectDecalsAreCheckedAgainstTheDeferredStructures) {
    ensureMaterials();
    bool floorPlaced = false;   // the 1/8 m slab y in [30.75, 30.875) exists once the structures are applied
    setDecalSolidQuery([&](const glm::vec3& p) { return floorPlaced && p.y >= 30.75f && p.y < 30.875f; });
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(true);
    GameDefinitionLoader::setSwitchedReady(false);
    GameDefinitionLoader::setSwitchedEdit([&](const std::string&, const json&, json& response) {
        response = {{"success", true}};
        return true;
    });
    KinematicVoxelManager kvm;
    GameSubsystems sub;
    sub.kinematicVoxelManager = &kvm;
    const json up = {{"x", 0}, {"y", 1}, {"z", 0}};
    const json def = {
        {"name", "DeferredDecals"},
        {"structures", json::array({{{"type", "fill"}, {"material", "Stone"}, {"units", "voxel"},
                                     {"from", {{"x", 0}, {"y", 246}, {"z", 0}}},
                                     {"to", {{"x", 63}, {"y", 246}, {"z", 63}}}}})},
        {"decals", json::array({{{"id", "buried"}, {"material", "Stone"}, {"normal", up}, {"depthBias", 0.006},
                                 {"position", {{"x", 4.0}, {"y", 30.8075}, {"z", 4.0}}}},
                                {{"id", "on_face"}, {"material", "Stone"}, {"normal", up},
                                 {"position", {{"x", 5.0}, {"y", 30.875}, {"z", 5.0}}}}})}};
    const auto r = GameDefinitionLoader::load(def, sub);
    ASSERT_TRUE(r.success) << r.error;
    EXPECT_EQ(listDecals(kvm).size(), 2u) << "before the world is in, nothing can be checked";
    floorPlaced = true;   // the world comes up: the deferred structures' cells are in the store
    GameDefinitionLoader::setSwitchedReady(true);
    const json applied = GameDefinitionLoader::applyDeferred();
    GameDefinitionLoader::setSwitchedReady(false);
    GameDefinitionLoader::setSwitchedEdit({});
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(false);
    setDecalSolidQuery({});
    const json list = listDecals(kvm);
    ASSERT_EQ(list.size(), 1u) << applied.dump();
    EXPECT_EQ(list[0]["id"], "on_face");
    EXPECT_EQ(applied.value("decals_removed", 0), 1) << applied.dump();
    EXPECT_NE(applied["warnings"].dump().find("buried"), std::string::npos) << applied.dump();
    EXPECT_NE(applied["warnings"].dump().find("inside solid geometry"), std::string::npos) << applied.dump();
}

// Feedback EndarSpire2 2026-12-27: a decal of a see-through material (Glass, alpha 0.02) must carry the material
// alpha on its face, like every other kinematic face, so it is drawn soft in the see-through pass. Decal faces
// never set these bits, so every decal was alpha-masked whatever its material.
TEST(Decals, ASeeThroughMaterialMakesASoftDecalFace) {
    ensureMaterials();
    KinematicVoxelManager kvm;
    std::string err;
    DecalDef soft;
    ASSERT_TRUE(parseDecal({{"id", "soft"}, {"material", "Glass"}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}}}, soft, err)) << err;
    ASSERT_TRUE(addDecal(kvm, soft, err)) << err;
    DecalDef hard;
    ASSERT_TRUE(parseDecal({{"id", "hard"}, {"material", "Stone"}, {"position", {{"x", 5}, {"y", 0}, {"z", 0}}}}, hard, err)) << err;
    ASSERT_TRUE(addDecal(kvm, hard, err)) << err;
    for (const auto& [id, obj] : kvm.getObjects()) {
        ASSERT_EQ(obj.faces.size(), 1u);
        const uint32_t alpha4 = obj.faces[0].faceId >> KINEMATIC_FACE_ALPHA_SHIFT;
        if (id.find("soft") != std::string::npos) EXPECT_NE(alpha4, 0u) << id;
        else                                      EXPECT_EQ(alpha4, 0u) << id;
    }
}

// Multiply decals (feedback EndarSpire2 2026-12-27/29): "blend": "multiply" + "opacity" mark the object for the
// multiply step only, with the opacity in the face's coverage bits; bad values are refused by field.
TEST(Decals, AMultiplyDecalCarriesItsOpacityAndIsMarkedForTheMultiplyStep) {
    ensureMaterials();
    KinematicVoxelManager kvm;
    std::string err;
    DecalDef wear;
    ASSERT_TRUE(parseDecal({{"id", "wear"}, {"material", "Glass"}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}},
                            {"blend", "multiply"}, {"opacity", 0.5}}, wear, err)) << err;
    EXPECT_TRUE(wear.multiply);
    ASSERT_TRUE(addDecal(kvm, wear, err)) << err;
    DecalDef full;
    ASSERT_TRUE(parseDecal({{"id", "full"}, {"material", "Stone"}, {"position", {{"x", 5}, {"y", 0}, {"z", 0}}},
                            {"blend", "multiply"}}, full, err)) << err;
    ASSERT_TRUE(addDecal(kvm, full, err)) << err;
    DecalDef plain;
    ASSERT_TRUE(parseDecal({{"id", "plain"}, {"material", "Stone"}, {"position", {{"x", 9}, {"y", 0}, {"z", 0}}}}, plain, err));
    ASSERT_TRUE(addDecal(kvm, plain, err)) << err;
    for (const auto& [id, obj] : kvm.getObjects()) {
        const uint32_t alpha4 = obj.faces[0].faceId >> KINEMATIC_FACE_ALPHA_SHIFT;
        if (id.find("wear") != std::string::npos) {
            EXPECT_TRUE(obj.multiplyBlend);
            EXPECT_EQ(alpha4, 8u) << "opacity 0.5 = 8/16 (the see-through material's alpha does not apply)";
        } else if (id.find("full") != std::string::npos) {
            EXPECT_TRUE(obj.multiplyBlend);
            EXPECT_EQ(alpha4, 0u) << "opacity 1 = full strength";
        } else {
            EXPECT_FALSE(obj.multiplyBlend) << id;
        }
    }
    DecalDef bad;
    EXPECT_FALSE(parseDecal({{"id", "b"}, {"material", "Stone"}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}},
                             {"blend", "overlay"}}, bad, err));
    EXPECT_NE(err.find("'blend'"), std::string::npos) << err;
    EXPECT_FALSE(parseDecal({{"id", "b"}, {"material", "Stone"}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}},
                             {"blend", "multiply"}, {"opacity", 1.5}}, bad, err));
    EXPECT_FALSE(parseDecal({{"id", "b"}, {"material", "Stone"}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}},
                             {"opacity", 0.5}}, bad, err)) << "opacity needs multiply";
    EXPECT_NE(err.find("multiply"), std::string::npos) << err;
}
