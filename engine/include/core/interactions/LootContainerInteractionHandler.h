#pragma once

#include "core/InteractionHandler.h"
#include "core/LootContainerManager.h"

namespace Phyxel::Core {

class Inventory;

class LootContainerInteractionHandler : public InteractionHandler {
public:
    using ResultCallback = std::function<void(const std::string&,
                                               LootContainerInteractionResult)>;

    LootContainerInteractionHandler(LootContainerManager* containers,
                                    Inventory* playerInventory)
        : m_containers(containers), m_playerInventory(playerInventory) {}

    const char* getType() const override { return "loot_container"; }
    float getDefaultRadius() const override { return 2.0f; }
    const char* getDefaultPrompt() const override { return "Open Container"; }
    int getPriority() const override { return 25; }
    std::string getPrompt(const InteractionContext& ctx) const override;
    void execute(const InteractionContext& ctx) override;

    void setResultCallback(ResultCallback callback) { m_callback = std::move(callback); }

private:
    LootContainerManager* m_containers = nullptr;
    Inventory* m_playerInventory = nullptr;
    ResultCallback m_callback;
};

} // namespace Phyxel::Core
