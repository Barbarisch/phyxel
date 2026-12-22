#pragma once

#include "core/InteractionHandler.h"
#include "core/WorldFixtures.h"

namespace Phyxel::Core {

/// The player's E/F press on a game.json fixture (core/WorldFixtures.h). An unusable fixture
/// (disabled, its enabled_if false, single-use and used) is not offered at all.
class FixtureInteractionHandler : public InteractionHandler {
public:
    explicit FixtureInteractionHandler(WorldFixtures* fixtures) : m_fixtures(fixtures) {}

    const char* getType() const override { return "fixture"; }
    float getDefaultRadius() const override { return 1.8f; }
    const char* getDefaultPrompt() const override { return "Use"; }
    int getPriority() const override { return 20; }

    std::string getPrompt(const InteractionContext& ctx) const override {
        if (!m_fixtures) return getDefaultPrompt();
        const std::string p = m_fixtures->promptFor(m_fixtures->idForObject(ctx.objectId));
        return p.empty() ? std::string(getDefaultPrompt()) : p;
    }
    bool isAvailable(const InteractionContext& ctx) const override {
        return m_fixtures && m_fixtures->available(m_fixtures->idForObject(ctx.objectId));
    }
    void execute(const InteractionContext& ctx) override {
        if (m_fixtures) m_fixtures->use(m_fixtures->idForObject(ctx.objectId));
    }

private:
    WorldFixtures* m_fixtures = nullptr;
};

} // namespace Phyxel::Core
