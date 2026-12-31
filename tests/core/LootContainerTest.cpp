#include <gtest/gtest.h>

#include "core/InteractionManager.h"
#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "core/LootContainerManager.h"
#include "core/PlacedObjectManager.h"
#include "core/PlayerProfile.h"
#include "core/interactions/LootContainerInteractionHandler.h"

using namespace Phyxel::Core;

namespace {

LootContainerDefinition footlocker(const std::string& id = "opening_footlocker") {
    LootContainerDefinition def;
    def.id = id;
    def.displayName = "Footlocker";
    def.capacity = 6;
    def.contents = {ItemStack{"short_sword", 1, 1},
                    ItemStack{"medpack", 2, 10}};
    def.openEvent = "opening_footlocker_opened";
    def.emptyEvent = "opening_footlocker_emptied";
    return def;
}

} // namespace

TEST(LootContainerTest, LockedContainerUsesAuthoredKeyAndCanConsumeIt) {
    LootContainerManager containers;
    auto def = footlocker();
    def.locked = true;
    def.keyItemId = "locker_key";
    def.consumeKey = true;
    ASSERT_TRUE(containers.registerContainer(def, "crate_runtime_1"));

    Inventory player;
    EXPECT_EQ(containers.interactByObject("crate_runtime_1", player),
              LootContainerInteractionResult::Locked);
    ASSERT_EQ(player.addItem("locker_key", 1), 0);
    EXPECT_EQ(containers.interactByObject("crate_runtime_1", player),
              LootContainerInteractionResult::Opened);
    EXPECT_FALSE(player.hasItem("locker_key"));
    ASSERT_NE(containers.get("opening_footlocker"), nullptr);
    EXPECT_FALSE(containers.get("opening_footlocker")->locked);
    EXPECT_TRUE(containers.get("opening_footlocker")->open);
}

TEST(LootContainerTest, TransfersBothDirectionsAndFiresOpenAndEmptyOnce) {
    LootContainerManager containers;
    std::vector<std::string> events;
    containers.setEventSink([&](const std::string& event, const nlohmann::json&) {
        events.push_back(event);
    });
    ASSERT_TRUE(containers.registerContainer(footlocker(), "crate_runtime_1"));

    Inventory player;
    EXPECT_EQ(containers.interactByObject("crate_runtime_1", player),
              LootContainerInteractionResult::Opened);
    EXPECT_EQ(containers.transferAllToPlayer("opening_footlocker", player), 3);
    EXPECT_TRUE(player.hasItem("short_sword"));
    EXPECT_EQ(player.countItem("medpack"), 2);
    EXPECT_TRUE(containers.get("opening_footlocker")->empty());
    EXPECT_EQ(events, (std::vector<std::string>{
        "opening_footlocker_opened", "opening_footlocker_emptied"}));
    // Take All that empties it closes it (EndarSpire2 2026-12-31: the empty loot window came back over gameplay
    // after the party-select screen its emptied event opened was closed).
    EXPECT_FALSE(containers.get("opening_footlocker")->open);
    EXPECT_EQ(containers.activeContainer(), nullptr);
    ASSERT_EQ(containers.interactByObject("crate_runtime_1", player), LootContainerInteractionResult::Opened);

    ASSERT_EQ(containers.transferFromPlayer("opening_footlocker", 0, 1, player), 1);
    EXPECT_FALSE(containers.get("opening_footlocker")->empty());
    EXPECT_EQ(containers.transferAllToPlayer("opening_footlocker", player), 1);
    EXPECT_EQ(events.size(), 2u) << "empty is a persistent one-shot event";
}

TEST(LootContainerTest, StableIdentityAndContentsRoundTripWithoutDuplication) {
    LootContainerManager original;
    ASSERT_TRUE(original.registerContainer(footlocker(), "runtime_before_save"));
    Inventory player;
    ASSERT_EQ(original.interactByObject("runtime_before_save", player),
              LootContainerInteractionResult::Opened);
    ASSERT_EQ(original.transferToPlayer("opening_footlocker", 0, 1, player), 1);
    const auto saved = original.toJson();

    LootContainerManager restored;
    ASSERT_TRUE(restored.registerContainer(footlocker(), "runtime_after_load"));
    restored.fromJson(saved);
    const auto* state = restored.get("opening_footlocker");
    ASSERT_NE(state, nullptr);
    EXPECT_EQ(state->objectId, "runtime_after_load");
    EXPECT_TRUE(state->open);
    EXPECT_TRUE(state->openedOnce);
    EXPECT_EQ(state->inventory.countItem("short_sword"), 0);
    EXPECT_EQ(state->inventory.countItem("medpack"), 2);

    PlayerProfile profile;
    profile.containerData = saved;
    profile.equippedMainHand = "short_sword";
    PlayerProfile profileCopy;
    profileCopy.fromJson(profile.toJson());
    EXPECT_EQ(profileCopy.containerData, saved);
    EXPECT_EQ(profileCopy.equippedMainHand, "short_sword");
}

TEST(LootContainerTest, WorldAnchorParticipatesInStableInteractionTargeting) {
    PlacedObjectManager placed(nullptr, nullptr, nullptr);
    LootContainerManager containers;
    auto def = footlocker();
    def.interactionRadius = 2.5f;
    const std::string objectId = containers.registerWorldContainer(
        def, placed, glm::vec3(0.0f, 0.0f, 1.5f), 0);
    ASSERT_FALSE(objectId.empty());

    Inventory player;
    int opened = 0;
    InteractionHandlerRegistry handlers;
    auto handler = std::make_unique<LootContainerInteractionHandler>(&containers, &player);
    handler->setResultCallback([&](const std::string&, LootContainerInteractionResult result) {
        if (result == LootContainerInteractionResult::Opened) ++opened;
    });
    handlers.registerHandler("loot_container", std::move(handler));

    InteractionManager interactions;
    interactions.setPlacedObjectManager(&placed);
    interactions.setHandlerRegistry(&handlers);
    interactions.update(0.016f, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    EXPECT_EQ(interactions.getSelectedTargetType(), "loot_container");
    EXPECT_EQ(interactions.getSelectedTargetId(), objectId);
    EXPECT_EQ(interactions.getActivePromptText(), "Open Footlocker");
    interactions.tryInteract(nullptr);
    EXPECT_EQ(opened, 1);
    EXPECT_EQ(containers.activeContainerId(), "opening_footlocker");
}

// Feedback 2026-12-17 (EndarSpire2): an authored container held 7 of an item with stack size 1 in ONE slot that
// reported max_stack 1, and take_all kept the 7-in-one-slot stack in the player's inventory.
TEST(LootContainerTest, AuthoredCountAboveStackSizeNeverMakesAnOversizedStack) {
    ItemRegistry::instance().applyProjectItems(nlohmann::json());  // no project items: unknown ids stack to 1
    PlacedObjectManager placed(nullptr, nullptr, nullptr);
    LootContainerManager containers;
    const nlohmann::json defs = nlohmann::json::parse(R"([{
        "id": "parts_crate", "name": "Crate", "capacity": 20, "position": {"x": 0, "y": 0, "z": 1.5},
        "contents": [{"item": "test_repair_parts", "count": 7}]}])");
    ASSERT_EQ(containers.loadDefinitions(defs, placed), 1);
    const auto* st = containers.get("parts_crate");
    ASSERT_NE(st, nullptr);
    int total = 0;
    for (int i = 0; i < st->inventory.size(); ++i)
        if (const auto& s = st->inventory.getSlot(i)) {
            EXPECT_LE(s->count, s->maxStack) << "slot " << i;
            total += s->count;
        }
    EXPECT_EQ(total, 7);

    Inventory player;
    ASSERT_EQ(containers.interactByObject(st->objectId, player), LootContainerInteractionResult::Opened);
    EXPECT_EQ(containers.transferAllToPlayer("parts_crate", player), 7);
    EXPECT_EQ(player.countItem("test_repair_parts"), 7);
    for (int i = 0; i < player.size(); ++i)
        if (const auto& s = player.getSlot(i)) EXPECT_LE(s->count, s->maxStack) << "player slot " << i;
}

// A project item definition (game.json "items") sets the stack size; a reload replaces the layer.
TEST(LootContainerTest, ProjectItemDefinitionSetsStackSizeAndReloadReplacesIt) {
    auto& reg = ItemRegistry::instance();
    ASSERT_EQ(reg.applyProjectItems(nlohmann::json::parse(
        R"([{"id": "test_repair_parts", "name": "Repair Parts", "stackable": true, "maxStack": 10}])")), 1);
    EXPECT_EQ(Inventory::stackSizeFor("test_repair_parts"), 10);
    PlacedObjectManager placed(nullptr, nullptr, nullptr);
    LootContainerManager containers;
    const nlohmann::json defs = nlohmann::json::parse(R"([{
        "id": "parts_crate", "position": {"x": 0, "y": 0, "z": 1.5},
        "contents": [{"item": "test_repair_parts", "count": 7}]}])");
    ASSERT_EQ(containers.loadDefinitions(defs, placed), 1);
    int used = 0;
    const auto* st = containers.get("parts_crate");
    for (int i = 0; i < st->inventory.size(); ++i)
        if (const auto& s = st->inventory.getSlot(i)) { ++used; EXPECT_EQ(s->count, 7); EXPECT_EQ(s->maxStack, 10); }
    EXPECT_EQ(used, 1);
    reg.applyProjectItems(nlohmann::json());
    EXPECT_FALSE(reg.hasItem("test_repair_parts"));
}
