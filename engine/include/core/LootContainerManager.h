#pragma once

#include "core/Inventory.h"
#include "core/DiceSystem.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel::Core {

class PlacedObjectManager;

enum class LootContainerInteractionResult {
    Missing,
    Locked,
    Opened,
    Closed,
};

struct LootContainerDefinition {
    std::string id;
    std::string displayName = "Container";
    int capacity = 18;
    bool locked = false;
    std::string keyItemId;
    bool consumeKey = false;
    std::vector<ItemStack> contents;
    std::string lootTableId;
    std::string openEvent = "container_opened";
    std::string emptyEvent = "container_emptied";
    std::string openAnimation;
    std::string closeAnimation;
    std::string openSound;
    std::string closeSound;
    float interactionRadius = 2.0f;
    float viewAngleHalf = 90.0f;
};

struct LootContainerState {
    LootContainerDefinition definition;
    std::string objectId;
    Inventory inventory;
    bool locked = false;
    bool open = false;
    bool generated = false;
    bool openedOnce = false;
    bool emptiedOnce = false;

    LootContainerState() = default;
    explicit LootContainerState(const LootContainerDefinition& def)
        : definition(def), inventory(def.capacity), locked(def.locked) {}

    bool empty() const;
};

/// Persistent, authored world-container state independent of any particular game.
/// Stable definition IDs are serialized; runtime placed-object IDs are rebound each load.
class LootContainerManager {
public:
    using EventSink = std::function<void(const std::string&, const nlohmann::json&)>;

    bool registerContainer(const LootContainerDefinition& definition,
                           const std::string& objectId = {});
    std::string registerWorldContainer(const LootContainerDefinition& definition,
                                       PlacedObjectManager& placedObjects,
                                       const glm::vec3& interactionPosition,
                                       int rotation = 0);
    int loadDefinitions(const nlohmann::json& definitions,
                        PlacedObjectManager& placedObjects);
    bool bindObject(const std::string& containerId, const std::string& objectId);

    LootContainerState* get(const std::string& containerId);
    const LootContainerState* get(const std::string& containerId) const;
    LootContainerState* getByObject(const std::string& objectId);
    const LootContainerState* getByObject(const std::string& objectId) const;
    std::vector<std::string> containerIds() const;

    LootContainerInteractionResult interactByObject(const std::string& objectId,
                                                     Inventory& playerInventory);
    void closeActive();
    const std::string& activeContainerId() const { return m_activeContainerId; }
    LootContainerState* activeContainer() { return get(m_activeContainerId); }
    const LootContainerState* activeContainer() const { return get(m_activeContainerId); }
    std::string promptForObject(const std::string& objectId) const;

    int transferToPlayer(const std::string& containerId, int containerSlot,
                         int count, Inventory& playerInventory);
    int transferFromPlayer(const std::string& containerId, int playerSlot,
                           int count, Inventory& playerInventory);
    int transferAllToPlayer(const std::string& containerId,
                            Inventory& playerInventory);

    void setEventSink(EventSink sink) { m_eventSink = std::move(sink); }
    nlohmann::json toJson() const;
    void fromJson(const nlohmann::json& data);
    void resetAll();
    void clear();

private:
    void generateLoot(LootContainerState& state);
    void emitOnce(LootContainerState& state, bool emptyEvent);
    static int transferSlot(Inventory& source, int sourceSlot, int count,
                            Inventory& destination);

    std::unordered_map<std::string, LootContainerState> m_containers;
    std::unordered_map<std::string, std::string> m_objectToContainer;
    std::string m_activeContainerId;
    EventSink m_eventSink;
    DiceSystem m_dice;
};

} // namespace Phyxel::Core
