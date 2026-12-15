#include "core/interactions/LootContainerInteractionHandler.h"

#include "core/Inventory.h"

namespace Phyxel::Core {

std::string LootContainerInteractionHandler::getPrompt(
    const InteractionContext& ctx) const {
    return m_containers ? m_containers->promptForObject(ctx.objectId)
                        : getDefaultPrompt();
}

void LootContainerInteractionHandler::execute(const InteractionContext& ctx) {
    if (!m_containers || !m_playerInventory || ctx.objectId.empty()) return;
    const auto result = m_containers->interactByObject(ctx.objectId, *m_playerInventory);
    if (m_callback) m_callback(ctx.objectId, result);
}

} // namespace Phyxel::Core
