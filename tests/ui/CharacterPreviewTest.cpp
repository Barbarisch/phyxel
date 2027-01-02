// A live 3D character in a menu image (feedback 2026-12-30 EndarSpire2): the preview loads a voxel rig, draws it
// into an image, turns with yaw, plays a clip, and an update that fails keeps the old rig.
#include <gtest/gtest.h>
#include "ui/CharacterPreview.h"
#include "core/AssetManager.h"

using namespace Phyxel::UI;

namespace {
const char* kRig = "resources/animated_characters/character_wolf.anim";

int covered(const std::vector<unsigned char>& rgba) {
    int n = 0;
    for (size_t i = 3; i < rgba.size(); i += 4) n += rgba[i] == 255;
    return n;
}
// mean x of drawn pixels in the left/right halves' weighted sense: centre of mass
float centreX(const std::vector<unsigned char>& rgba, int w) {
    double sx = 0, n = 0;
    for (size_t i = 0; i < rgba.size() / 4; ++i) if (rgba[i * 4 + 3] == 255) { sx += (double)(i % w); n += 1; }
    return n > 0 ? (float)(sx / n) : -1.0f;
}
}  // namespace

TEST(CharacterPreview, DrawsTheRigIntoTheImage) {
    clearCharacterPreviews();
    std::string err;
    ASSERT_TRUE(setCharacterPreview("t", {{"anim", kRig}, {"clip", "idle"}}, &err)) << err;
    std::vector<unsigned char> px;
    ASSERT_TRUE(renderCharacterPreview("t", 0.0f, 128, 128, px));
    ASSERT_EQ(px.size(), 128u * 128u * 4u);
    const int n = covered(px);
    EXPECT_GT(n, 128 * 128 / 20) << "the rig covers a real share of the frame";
    EXPECT_LT(n, 128 * 128) << "and is framed with a margin";
    const auto st = characterPreviewState();
    ASSERT_EQ(st.size(), 1u);
    EXPECT_GT(st[0]["boxes"].get<int>(), 0);
    clearCharacterPreviews();
}

TEST(CharacterPreview, YawTurnsTheCharacter) {
    clearCharacterPreviews();
    std::string err;
    ASSERT_TRUE(setCharacterPreview("t", {{"anim", kRig}, {"yaw", 90}}, &err)) << err;
    std::vector<unsigned char> a, b;
    ASSERT_TRUE(renderCharacterPreview("t", 0.0f, 128, 128, a));
    ASSERT_TRUE(setCharacterPreview("t", {{"yaw", -90}}, &err)) << err;
    ASSERT_TRUE(renderCharacterPreview("t", 0.0f, 128, 128, b));
    EXPECT_NE(a, b) << "a quadruped side-on from the left and from the right differ";
    // side-on views mirror each other: the body's centre of mass moves to the other side of the centre line
    EXPECT_NEAR(centreX(a, 128) - 64.0f, -(centreX(b, 128) - 64.0f), 6.0f);
    clearCharacterPreviews();
}

TEST(CharacterPreview, TheClipAnimates) {
    clearCharacterPreviews();
    std::string err;
    ASSERT_TRUE(setCharacterPreview("t", {{"anim", kRig}, {"clip", "walk"}}, &err)) << err;
    ASSERT_FALSE(characterPreviewState()[0]["clip"].is_null()) << "the wolf has a walk clip";
    std::vector<unsigned char> a, b;
    ASSERT_TRUE(renderCharacterPreview("t", 0.0f, 128, 128, a));
    ASSERT_TRUE(renderCharacterPreview("t", 0.3f, 128, 128, b));
    EXPECT_NE(a, b) << "0.3 s into a walk the legs have moved";
    clearCharacterPreviews();
}

TEST(CharacterPreview, ABadUpdateKeepsTheOldRig) {
    clearCharacterPreviews();
    std::string err;
    ASSERT_TRUE(setCharacterPreview("t", {{"anim", kRig}}, &err)) << err;
    EXPECT_FALSE(setCharacterPreview("t", {{"anim", "resources/animated_characters/no_such_rig.anim"}}, &err));
    EXPECT_NE(err.find("no_such_rig"), std::string::npos) << err;
    const auto st = characterPreviewState();
    ASSERT_EQ(st.size(), 1u);
    EXPECT_EQ(st[0]["anim"].get<std::string>(), kRig);
    EXPECT_TRUE(st[0]["loaded"].get<bool>());
    EXPECT_FALSE(setCharacterPreview("t", {{"yaw", "left"}}, &err));
    EXPECT_FALSE(setCharacterPreview("", {{"anim", kRig}}, &err));
    clearCharacterPreviews();
}

// EndarSpire2 2027-01-02: a character-record screen shows the live actor, not a fixed rig.
TEST(CharacterPreview, AnEntityPreviewFollowsTheLiveActorsRigAndClip) {
    clearCharacterPreviews();
    std::string rig = kRig, clip = "idle";
    setCharacterPreviewSourceResolver([&](const std::string& id) -> std::optional<PreviewSource> {
        if (id != "player") return std::nullopt;
        return PreviewSource{rig, clip};
    });
    std::string err;
    ASSERT_TRUE(setCharacterPreview("rec", {{"entity", "player"}}, &err)) << err << " (no anim: the actor supplies it)";
    std::vector<unsigned char> px;
    ASSERT_TRUE(renderCharacterPreview("rec", 0.0f, 96, 96, px));
    EXPECT_GT(covered(px), 0) << "drew the actor's rig";
    auto st = characterPreviewState();
    EXPECT_EQ(st[0]["entity"], "player");
    EXPECT_TRUE(st[0]["loaded"].get<bool>());

    rig = "resources/animated_characters/bull.anim";   // the actor changed appearance
    ASSERT_TRUE(renderCharacterPreview("rec", 0.0f, 96, 96, px));
    st = characterPreviewState();
    EXPECT_EQ(st[0]["anim"], rig);
    setCharacterPreviewSourceResolver(nullptr);
    clearCharacterPreviews();
}

// EndarSpire2 2027-01-02: the record shows what the actor carries (held weapon), on its bone.
TEST(CharacterPreview, AnEntityPreviewDrawsTheActorsCarriedItems) {
    clearCharacterPreviews();
    std::vector<PreviewAttachment> carried;
    setCharacterPreviewSourceResolver([&](const std::string&) -> std::optional<PreviewSource> {
        return PreviewSource{kRig, "idle", carried};
    });
    std::string err;
    ASSERT_TRUE(setCharacterPreview("rec", {{"entity", "player"}}, &err)) << err;
    std::vector<unsigned char> bare, armed;
    ASSERT_TRUE(renderCharacterPreview("rec", 0.0f, 128, 128, bare));
    PreviewAttachment sword;
    sword.bone = 0;
    sword.itemInBone = glm::mat4(1.0f);
    sword.boxes.push_back({glm::vec3(0.0f, 0.0f, 0.6f), glm::vec3(0.1f, 0.1f, 1.2f), glm::vec3(0.2f, 0.9f, 0.2f)});
    carried = {sword};
    ASSERT_TRUE(renderCharacterPreview("rec", 0.0f, 128, 128, armed));
    int green = 0;
    for (size_t i = 0; i < armed.size(); i += 4)
        if (armed[i + 3] == 255 && armed[i + 1] > armed[i] + 60 && armed[i + 1] > armed[i + 2] + 60) ++green;
    EXPECT_GT(green, 20) << "the carried item is drawn in its own colour";
    EXPECT_EQ(characterPreviewState()[0]["attachments"].get<int>(), 1);
    setCharacterPreviewSourceResolver(nullptr);
    clearCharacterPreviews();
}
