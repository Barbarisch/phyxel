#include "ui/PartyQueueHud.h"

#include "core/Party.h"
#include "core/PartyCommandController.h"
#include "ui/HudDataContext.h"

#include <algorithm>
#include <memory>

namespace Phyxel {
namespace UI {

namespace {
using PCC = Core::PartyCommandController;

std::string nameOf(const PartyQueueHudHost& h, const std::string& id) {
    if (id.empty()) return {};
    if (h.displayName) {
        std::string n = h.displayName(id);
        if (!n.empty()) return n;
    }
    return id;
}

std::string labelOf(const PartyQueueHudHost& h, const PCC::Command& c) {
    std::string verb;
    switch (c.type) {
        case PCC::ActionType::Attack:  verb = "Attack"; break;
        case PCC::ActionType::Ability: verb = c.actionId.empty() ? "Ability" : c.actionId; break;
        case PCC::ActionType::Item:    verb = c.actionId.empty() ? "Use item" : "Use " + c.actionId; break;
    }
    const std::string target = nameOf(h, c.targetId);
    return target.empty() ? verb : verb + " " + target;
}

std::string iconKeyOf(const PCC::Command& c) {
    const std::string type = PCC::actionTypeName(c.type);
    return c.actionId.empty() ? type : type + ":" + c.actionId;
}

std::string iconOf(const PCC* p, const PCC::Command& c) {
    return p ? p->roundOptions().iconFor(PCC::actionTypeName(c.type), c.actionId) : std::string();
}

HudRecord recordOf(const PartyQueueHudHost& h, const PCC* p, const PCC::Command& c, int slot) {
    HudRecord r;
    r.texts["iconKey"] = iconKeyOf(c);
    r.texts["icon"] = iconOf(p, c);
    r.texts["sequence"] = std::to_string(c.sequence);
    r.texts["type"] = PCC::actionTypeName(c.type);
    r.texts["action"] = c.actionId;
    r.texts["target"] = c.targetId;
    r.texts["targetName"] = nameOf(h, c.targetId);
    r.texts["label"] = labelOf(h, c);
    r.floats["slot"] = static_cast<float>(slot);
    r.floats["default"] = c.isDefault ? 1.0f : 0.0f;
    return r;
}

const PCC::Command* running(const PCC& pc, const std::string& id) {
    const auto& q = pc.queue(id);
    return (!q.empty() && q.front().started) ? &q.front() : nullptr;
}
}  // namespace

void registerPartyQueueHud(HudDataContext& hud, PartyQueueHudHost host) {
    auto h = std::make_shared<PartyQueueHudHost>(std::move(host));
    auto pc = [h]() -> PCC* { return h->commands ? h->commands() : nullptr; };

    hud.setFloat("combat.paused", [h] { return (h->paused && h->paused()) ? 1.0f : 0.0f; });
    hud.setFloat("combat.round", [pc] { PCC* p = pc(); return p ? static_cast<float>(p->round()) : 0.0f; });
    hud.setFloat("combat.roundTime", [pc] { PCC* p = pc(); return p ? p->timeInRound() : 0.0f; });
    hud.setFloat("combat.roundSeconds", [pc] { PCC* p = pc(); return p ? p->roundOptions().roundSeconds : 0.0f; });
    hud.setFloat("combat.roundProgress", [pc] {
        PCC* p = pc();
        if (!p || p->roundOptions().roundSeconds <= 0.0f) return 0.0f;
        return std::clamp(p->timeInRound() / p->roundOptions().roundSeconds, 0.0f, 1.0f);
    });

    hud.setText("party.selected.id", [pc] { PCC* p = pc(); return p ? p->selectedMember() : std::string(); });
    hud.setText("party.selected.name", [pc, h] { PCC* p = pc(); return p ? nameOf(*h, p->selectedMember()) : std::string(); });
    hud.setText("party.selected.policy", [pc] {
        PCC* p = pc();
        return (p && !p->selectedMember().empty()) ? std::string(PCC::aiPolicyName(p->aiPolicy(p->selectedMember())))
                                                   : std::string();
    });
    hud.setText("party.selected.current", [pc, h] {
        PCC* p = pc();
        if (!p) return std::string();
        const PCC::Command* c = running(*p, p->selectedMember());
        return c ? labelOf(*h, *c) : std::string();
    });
    hud.setText("party.selected.currentIcon", [pc] {
        PCC* p = pc();
        if (!p) return std::string();
        const PCC::Command* c = running(*p, p->selectedMember());
        return c ? iconOf(p, *c) : std::string();
    });
    hud.setText("party.selected.currentIconKey", [pc] {
        PCC* p = pc();
        if (!p) return std::string();
        const PCC::Command* c = running(*p, p->selectedMember());
        return c ? iconKeyOf(*c) : std::string();
    });
    hud.setFloat("party.selected.hasCurrent", [pc] {
        PCC* p = pc();
        return (p && running(*p, p->selectedMember())) ? 1.0f : 0.0f;
    });
    hud.setFloat("party.selected.queueCount", [pc] {
        PCC* p = pc();
        if (!p) return 0.0f;
        const auto& q = p->queue(p->selectedMember());
        size_t n = q.size();
        if (!q.empty() && q.front().started) --n;
        return static_cast<float>(n);
    });
    hud.setList("party.selected.queue", [pc, h] {
        std::vector<HudRecord> rows;
        PCC* p = pc();
        if (!p) return rows;
        int slot = 0;
        for (const auto& c : p->queue(p->selectedMember()))
            if (!c.started) rows.push_back(recordOf(*h, p, c, ++slot));
        return rows;
    });
    hud.setList("party.members", [pc, h] {
        std::vector<HudRecord> rows;
        PCC* p = pc();
        if (!p || !p->party()) return rows;
        for (const auto& m : p->party()->getMembers()) {
            HudRecord r;
            r.texts["id"] = m.entityId;
            r.texts["name"] = m.name.empty() ? nameOf(*h, m.entityId) : m.name;
            const PCC::Command* c = running(*p, m.entityId);
            r.texts["current"] = c ? labelOf(*h, *c) : std::string();
            r.texts["currentIcon"] = c ? iconOf(p, *c) : std::string();
            r.texts["policy"] = PCC::aiPolicyName(p->aiPolicy(m.entityId));
            r.floats["selected"] = m.entityId == p->selectedMember() ? 1.0f : 0.0f;
            r.floats["alive"] = m.isAlive ? 1.0f : 0.0f;
            const auto& q = p->queue(m.entityId);
            r.floats["queued"] = static_cast<float>(q.size() - ((!q.empty() && q.front().started) ? 1 : 0));
            rows.push_back(std::move(r));
        }
        return rows;
    });

    auto seqOf = [](const HudRecord& r) -> uint64_t {
        auto it = r.texts.find("sequence");
        if (it == r.texts.end() || it->second.empty()) return 0;
        try { return std::stoull(it->second); } catch (...) { return 0; }
    };
    hud.setAction("party.select", [pc](const HudRecord& r) {
        PCC* p = pc();
        auto it = r.texts.find("id");
        if (p && it != r.texts.end()) p->selectMember(it->second);
    });
    hud.setAction("party.next", [pc](const HudRecord&) { if (PCC* p = pc()) p->selectNext(1); });
    hud.setAction("party.previous", [pc](const HudRecord&) { if (PCC* p = pc()) p->selectNext(-1); });
    hud.setAction("party.clearNewest", [pc](const HudRecord&) {
        if (PCC* p = pc()) p->cancelNewest(p->selectedMember(), "Cancelled by player");
    });
    hud.setAction("party.cancel", [pc, seqOf](const HudRecord& r) {
        PCC* p = pc();
        const uint64_t s = seqOf(r);
        if (p && s) p->cancelAction(s, "Cancelled by player");
    });
    hud.setAction("party.promote", [pc, seqOf](const HudRecord& r) {
        PCC* p = pc();
        const uint64_t s = seqOf(r);
        if (p && s) p->reorderAction(s, 0);   // the running action keeps slot 0; this becomes the next to start
    });
    hud.setAction("combat.pause", [h](const HudRecord&) { if (h->setPaused) h->setPaused(true); });
    hud.setAction("combat.resume", [h](const HudRecord&) { if (h->setPaused) h->setPaused(false); });
    hud.setAction("combat.togglePause", [h](const HudRecord&) {
        if (h->setPaused && h->paused) h->setPaused(!h->paused());
    });
}

}  // namespace UI
}  // namespace Phyxel
