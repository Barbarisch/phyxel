#include "core/ItemRegistry.h"
#include "core/LootContainerManager.h"

#include "core/LootTable.h"
#include "core/PlacedObjectManager.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cmath>

namespace Phyxel::Core {

bool LootContainerState::empty() const {
    for (int i = 0; i < inventory.size(); ++i)
        if (inventory.getSlot(i).has_value()) return false;
    return true;
}

bool LootContainerManager::registerContainer(const LootContainerDefinition& definition,
                                             const std::string& objectId) {
    if (definition.id.empty() || definition.capacity <= 0) return false;
    auto [it, inserted] = m_containers.try_emplace(definition.id, definition);
    if (!inserted) {
        const std::string previousObject = it->second.objectId;
        it->second.definition = definition;
        it->second.objectId = objectId.empty() ? previousObject : objectId;
        it->second.locked = definition.locked;
        it->second.inventory = Inventory(definition.capacity);
        it->second.generated = false;
        it->second.open = false;
        it->second.openedOnce = false;
        it->second.emptiedOnce = false;
    } else {
        it->second.objectId = objectId;
    }

    auto& state = it->second;
    for (const auto& stack : definition.contents) {
        if (stack.count <= 0 || stack.itemId.empty()) continue;
        if (!state.inventory.addItemStack(stack)) {
            m_containers.erase(it);
            return false;
        }
    }
    state.generated = definition.lootTableId.empty();
    if (!state.objectId.empty()) {
        m_objectToContainer[state.objectId] = definition.id;
    }
    return true;
}

std::string LootContainerManager::registerWorldContainer(
    const LootContainerDefinition& definition, PlacedObjectManager& placedObjects,
    const glm::vec3& interactionPosition, int rotation) {
    if (definition.id.empty()) return {};
    const std::string anchorTemplate = "loot_container_anchor_" + definition.id;
    InteractionPointDef point;
    point.pointId = "loot";
    point.type = "loot_container";
    point.interactionRadius = definition.interactionRadius;
    point.viewAngleHalf = definition.viewAngleHalf;
    placedObjects.registerTemplateDefs(anchorTemplate, {point});
    const glm::ivec3 bmin = glm::ivec3(glm::floor(interactionPosition - glm::vec3(0.5f)));
    const glm::ivec3 bmax = glm::ivec3(glm::ceil(interactionPosition + glm::vec3(0.5f)));
    const std::string objectId = placedObjects.registerFixture(
        anchorTemplate, interactionPosition, rotation, bmin, bmax);
    if (objectId.empty() || !registerContainer(definition, objectId)) return {};
    placedObjects.setMetadata(objectId, "loot_container_id", definition.id);
    return objectId;
}

int LootContainerManager::loadDefinitions(const nlohmann::json& definitions,
                                          PlacedObjectManager& placedObjects) {
    if (!definitions.is_array()) return 0;
    int loaded = 0;
    for (const auto& entry : definitions) {
        if (!entry.is_object() || !entry.contains("position")) continue;
        LootContainerDefinition def;
        def.id = entry.value("id", std::string());
        def.displayName = entry.value("name", entry.value("display_name", std::string("Container")));
        def.capacity = entry.value("capacity", 18);
        def.locked = entry.value("locked", false);
        def.keyItemId = entry.value("key_item", std::string());
        def.consumeKey = entry.value("consume_key", false);
        def.lootTableId = entry.value("loot_table", std::string());
        def.openEvent = entry.value("open_event", std::string("container_opened"));
        def.emptyEvent = entry.value("empty_event", std::string("container_emptied"));
        def.openAnimation = entry.value("open_animation", std::string());
        def.closeAnimation = entry.value("close_animation", std::string());
        def.openSound = entry.value("open_sound", std::string());
        def.closeSound = entry.value("close_sound", std::string());
        def.interactionRadius = entry.value("interaction_radius", 2.0f);
        def.viewAngleHalf = entry.value("view_angle_half", 90.0f);
        if (entry.contains("contents") && entry["contents"].is_array()) {
            for (const auto& item : entry["contents"]) {
                const std::string itemId = item.value("item", item.value("id", std::string()));
                const int count = item.value("count", 1);
                if (itemId.empty() || count <= 0) continue;
                // The item's own stack size is the limit: an authored "max_stack" can lower it but never
                // raise it, and a count above the limit becomes several stacks (feedback 2026-12-17: 7
                // repair_parts sat in ONE slot that reported max_stack 1).
                const int itemMax = Inventory::stackSizeFor(itemId);
                const int limit = std::max(1, std::min(itemMax, item.value("max_stack", itemMax)));
                if (count > limit)
                    LOG_WARN("LootContainer", "Container '{}': {} x '{}' exceeds its stack size {} - split into {} stacks{}",
                             def.id, count, itemId, limit, (count + limit - 1) / limit,
                             ItemRegistry::instance().hasItem(itemId) ? std::string()
                                 : std::string(" (unknown item: define it in game.json \"items\" to set its stack size)"));
                for (int left = count, k = 0; left > 0; ++k) {
                    const int n = std::min(left, limit);
                    ItemStack stack{itemId, n, limit};
                    stack.durability = item.value("durability", -1);
                    if (k == 0) stack.instanceUuid = item.value("uuid", std::string());
                    def.contents.push_back(std::move(stack));
                    left -= n;
                }
            }
        }
        const auto& p = entry["position"];
        const glm::vec3 position(p.value("x", 0.0f), p.value("y", 0.0f),
                                 p.value("z", 0.0f));
        if (!registerWorldContainer(def, placedObjects, position,
                                    entry.value("rotation", 0)).empty())
            ++loaded;
    }
    return loaded;
}

bool LootContainerManager::bindObject(const std::string& containerId,
                                      const std::string& objectId) {
    auto* state = get(containerId);
    if (!state || objectId.empty()) return false;
    if (!state->objectId.empty()) m_objectToContainer.erase(state->objectId);
    state->objectId = objectId;
    m_objectToContainer[objectId] = containerId;
    return true;
}

LootContainerState* LootContainerManager::get(const std::string& containerId) {
    auto it = m_containers.find(containerId);
    return it == m_containers.end() ? nullptr : &it->second;
}

const LootContainerState* LootContainerManager::get(const std::string& containerId) const {
    auto it = m_containers.find(containerId);
    return it == m_containers.end() ? nullptr : &it->second;
}

LootContainerState* LootContainerManager::getByObject(const std::string& objectId) {
    auto it = m_objectToContainer.find(objectId);
    return it == m_objectToContainer.end() ? nullptr : get(it->second);
}

const LootContainerState* LootContainerManager::getByObject(const std::string& objectId) const {
    auto it = m_objectToContainer.find(objectId);
    return it == m_objectToContainer.end() ? nullptr : get(it->second);
}

std::vector<std::string> LootContainerManager::containerIds() const {
    std::vector<std::string> ids;
    ids.reserve(m_containers.size());
    for (const auto& [id, _] : m_containers) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    return ids;
}

void LootContainerManager::generateLoot(LootContainerState& state) {
    if (state.generated) return;
    state.generated = true;
    if (state.definition.lootTableId.empty()) return;
    for (const auto& result : LootTableRegistry::instance().rollTable(
             state.definition.lootTableId, m_dice)) {
        ItemStack stack{result.itemId, result.count,
                        Inventory::stackSizeFor(result.itemId)};
        state.inventory.addItemStack(stack);
    }
}

void LootContainerManager::emitOnce(LootContainerState& state, bool emptyEvent) {
    bool& sent = emptyEvent ? state.emptiedOnce : state.openedOnce;
    if (sent) return;
    sent = true;
    const std::string& event = emptyEvent
        ? state.definition.emptyEvent : state.definition.openEvent;
    if (!m_eventSink || event.empty()) return;
    m_eventSink(event, {
        {"container_id", state.definition.id},
        {"object_id", state.objectId},
        {"name", state.definition.displayName},
        {"empty", state.empty()},
        {"animation", emptyEvent ? std::string() : state.definition.openAnimation},
        {"sound", emptyEvent ? std::string() : state.definition.openSound},
    });
}

LootContainerInteractionResult LootContainerManager::interactByObject(
    const std::string& objectId, Inventory& playerInventory) {
    auto* state = getByObject(objectId);
    if (!state) return LootContainerInteractionResult::Missing;
    if (state->locked) {
        if (state->definition.keyItemId.empty() ||
            !playerInventory.hasItem(state->definition.keyItemId))
            return LootContainerInteractionResult::Locked;
        state->locked = false;
        if (state->definition.consumeKey)
            playerInventory.removeItem(state->definition.keyItemId, 1);
    }
    if (state->open) {
        state->open = false;
        if (m_activeContainerId == state->definition.id) m_activeContainerId.clear();
        return LootContainerInteractionResult::Closed;
    }
    generateLoot(*state);
    state->open = true;
    m_activeContainerId = state->definition.id;
    emitOnce(*state, false);
    if (state->empty()) emitOnce(*state, true);
    return LootContainerInteractionResult::Opened;
}

void LootContainerManager::closeActive() {
    if (auto* state = activeContainer()) state->open = false;
    m_activeContainerId.clear();
}

std::string LootContainerManager::promptForObject(const std::string& objectId) const {
    const auto* state = getByObject(objectId);
    if (!state) return "Open Container";
    if (state->locked) return "Unlock " + state->definition.displayName;
    if (state->open) return "Close " + state->definition.displayName;
    if (state->empty()) return "Empty " + state->definition.displayName;
    return "Open " + state->definition.displayName;
}

int LootContainerManager::transferSlot(Inventory& source, int sourceSlot, int count,
                                       Inventory& destination) {
    const auto stack = source.getSlot(sourceSlot);
    if (!stack || count <= 0) return 0;
    ItemStack moving = *stack;
    moving.count = std::min(count, stack->count);
    const int before = destination.countItem(moving.itemId);
    destination.addItemStack(moving);
    const int added = destination.countItem(moving.itemId) - before;
    if (added <= 0) return 0;
    ItemStack remaining = *stack;
    remaining.count -= added;
    if (remaining.count <= 0) source.clearSlot(sourceSlot);
    else source.setSlot(sourceSlot, remaining);
    return added;
}

int LootContainerManager::transferToPlayer(const std::string& containerId,
                                           int containerSlot, int count,
                                           Inventory& playerInventory) {
    auto* state = get(containerId);
    if (!state || !state->open) return 0;
    const int moved = transferSlot(state->inventory, containerSlot, count, playerInventory);
    if (state->empty()) emitOnce(*state, true);
    return moved;
}

int LootContainerManager::transferFromPlayer(const std::string& containerId,
                                             int playerSlot, int count,
                                             Inventory& playerInventory) {
    auto* state = get(containerId);
    if (!state || !state->open) return 0;
    return transferSlot(playerInventory, playerSlot, count, state->inventory);
}

int LootContainerManager::transferAllToPlayer(const std::string& containerId,
                                              Inventory& playerInventory) {
    auto* state = get(containerId);
    if (!state || !state->open) return 0;
    int moved = 0;
    for (int i = 0; i < state->inventory.size(); ++i) {
        const auto stack = state->inventory.getSlot(i);
        if (stack) moved += transferSlot(state->inventory, i, stack->count, playerInventory);
    }
    if (state->empty()) {
        // Take All that empties the container closes it, so its window cannot come back over gameplay after a
        // screen its "emptied" event opened (party select -> tutorial) closes (EndarSpire2 2026-12-31). Closed
        // BEFORE the event, so the event's own screens find the loot window already gone.
        state->open = false;
        if (m_activeContainerId == containerId) m_activeContainerId.clear();
        emitOnce(*state, true);
    }
    return moved;
}

nlohmann::json LootContainerManager::toJson() const {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& id : containerIds()) {
        const auto& state = m_containers.at(id);
        out.push_back({
            {"id", id}, {"locked", state.locked}, {"open", state.open},
            {"generated", state.generated}, {"opened_once", state.openedOnce},
            {"emptied_once", state.emptiedOnce}, {"inventory", state.inventory.toJson()},
        });
    }
    return out;
}

void LootContainerManager::fromJson(const nlohmann::json& data) {
    if (!data.is_array()) return;
    for (const auto& saved : data) {
        auto* state = get(saved.value("id", std::string()));
        if (!state) continue;
        state->locked = saved.value("locked", state->locked);
        state->open = saved.value("open", false);
        state->generated = saved.value("generated", state->generated);
        state->openedOnce = saved.value("opened_once", false);
        state->emptiedOnce = saved.value("emptied_once", false);
        if (saved.contains("inventory")) state->inventory.fromJson(saved["inventory"]);
        if (state->open) m_activeContainerId = state->definition.id;
    }
}

void LootContainerManager::resetAll() {
    for (auto& [_, state] : m_containers) {
        const auto def = state.definition;
        const auto objectId = state.objectId;
        state = LootContainerState(def);
        state.objectId = objectId;
        for (const auto& stack : def.contents) state.inventory.addItemStack(stack);
        state.generated = def.lootTableId.empty();
    }
    m_activeContainerId.clear();
}

void LootContainerManager::clear() {
    m_containers.clear();
    m_objectToContainer.clear();
    m_activeContainerId.clear();
}

} // namespace Phyxel::Core
