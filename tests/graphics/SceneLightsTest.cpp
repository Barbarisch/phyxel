// game.json "lights" (feedback 2026-12-16): authored, persistent point / spot lights with stable ids.
#include <gtest/gtest.h>

#include "core/GameDefinitionLoader.h"
#include "graphics/LightManager.h"
#include "graphics/SceneLights.h"

#include <cmath>

using namespace Phyxel;
using namespace Phyxel::Graphics;
using json = nlohmann::json;

namespace {
json lamp(const std::string& id, float x = 1) {
    return {{"id", id}, {"position", {{"x", x}, {"y", 2}, {"z", 3}}}, {"color", json::array({1.0, 0.5, 0.25})},
            {"intensity", 4}, {"radius", 6}};
}
json spot(const std::string& id) {
    return {{"id", id}, {"type", "spot"}, {"position", {{"x", 0}, {"y", 5}, {"z", 0}}},
            {"direction", {{"x", 0}, {"y", -2}, {"z", 0}}}, {"innerConeDeg", 20}, {"outerConeDeg", 30}};
}
}  // namespace

TEST(SceneLights, PlacesNamedPointAndSpotLights) {
    LightManager lm;
    std::string err;
    ASSERT_EQ(SceneLights::apply(json::array({lamp("bridge_lamp"), spot("hangar_spot")}), lm, &err), 2) << err;
    ASSERT_EQ(lm.getPointLightCount(), 1u);
    ASSERT_EQ(lm.getSpotLightCount(), 1u);
    const PointLight p = lm.getPointLights()[0];
    EXPECT_EQ(p.name, "bridge_lamp");
    EXPECT_FLOAT_EQ(p.color.g, 0.5f);
    EXPECT_FLOAT_EQ(p.intensity, 4.0f);
    EXPECT_FLOAT_EQ(p.radius, 6.0f);
    const SpotLight s = lm.getSpotLights()[0];
    EXPECT_EQ(s.name, "hangar_spot");
    EXPECT_FLOAT_EQ(s.direction.y, -1.0f);   // normalized
    EXPECT_NEAR(s.innerCone, std::cos(20.0f * 3.14159265f / 180.0f), 1e-5f);
    EXPECT_NEAR(s.outerCone, std::cos(30.0f * 3.14159265f / 180.0f), 1e-5f);
    SceneLights::apply(json::array(), lm, nullptr);
}

TEST(SceneLights, AReloadReplacesThemAndLeavesOtherLightsAlone) {
    LightManager lm;
    const int other = lm.addPointLight(LightSource::Api, glm::vec3(9.0f));
    SceneLights::apply(json::array({lamp("a"), lamp("b")}), lm, nullptr);
    ASSERT_EQ(lm.getPointLightCount(), 3u);
    SceneLights::apply(json::array({lamp("a", 7)}), lm, nullptr);   // reload with one light, moved
    ASSERT_EQ(lm.getPointLightCount(), 2u);
    ASSERT_NE(lm.getPointLight(other), nullptr);
    ASSERT_EQ(SceneLights::appliedIds().size(), 1u);
    EXPECT_FLOAT_EQ(lm.getPointLight(SceneLights::appliedIds()[0])->position.x, 7.0f);
    SceneLights::apply(json(), lm, nullptr);                          // no "lights" = none
    EXPECT_EQ(lm.getPointLightCount(), 1u);
}

TEST(SceneLights, BadDefinitionsAreRefusedWithAReason) {
    using Core::GameDefinitionLoader;
    EXPECT_EQ(GameDefinitionLoader::validateLights(json::array({lamp("a"), spot("b")})), "");
    auto refuse = [](const json& lights, const std::string& expect) {
        const std::string why = GameDefinitionLoader::validateLights(lights);
        EXPECT_NE(why.find(expect), std::string::npos) << "got: " << why;
        EXPECT_FALSE(GameDefinitionLoader::validate({{"lights", lights}}).first);
    };
    refuse(json::array({lamp("a"), lamp("a")}), "duplicate id 'a'");
    refuse(json::array({{{"id", "x"}}}), "position");
    refuse(json::array({{{"position", {{"x", 0}, {"y", 0}, {"z", 0}}}}}), "id");
    json badType = lamp("t"); badType["type"] = "area";
    refuse(json::array({badType}), "type");
    json noShadow = lamp("s"); noShadow["castShadows"] = false;
    refuse(json::array({noShadow}), "castShadows");
    json cones = spot("c"); cones["innerConeDeg"] = 40;
    refuse(json::array({cones}), "innerConeDeg");
    refuse(json::object(), "array");

    LightManager lm;   // an invalid array places nothing and says why
    std::string err;
    EXPECT_EQ(SceneLights::apply(json::array({lamp("a"), lamp("a")}), lm, &err), 0);
    EXPECT_NE(err.find("duplicate"), std::string::npos);
    EXPECT_EQ(lm.getPointLightCount(), 0u);
}
