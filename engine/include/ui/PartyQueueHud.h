#pragma once

#include <functional>
#include <string>

namespace Phyxel {
namespace Core { class PartyCommandController; }
namespace UI {

class HudDataContext;

/// The real-time-with-pause party queue as HUD data and button actions, shared by the editor and packaged games
/// (feedback EndarSpire2 2026-12-31: a project HUD could not show or drive queue cells in the editor).
struct PartyQueueHudHost {
    std::function<Core::PartyCommandController*()> commands;
    std::function<bool()> paused;                  ///< tactical pause state
    std::function<void(bool)> setPaused;           ///< engage / release the tactical pause
    std::function<std::string(const std::string&)> displayName;   ///< entity id -> shown name (optional)
};

/// Publishes
///   floats: combat.paused, combat.round, combat.roundTime, combat.roundSeconds, combat.roundProgress (0..1),
///           party.selected.queueCount, party.selected.hasCurrent
///   texts:  party.selected.id, party.selected.name, party.selected.current (running action label or ""),
///           party.selected.policy
///   lists:  party.members  {id, name, current, policy; selected, alive, queued}
///           party.selected.queue (the WAITING actions, oldest first)
///                          {sequence, type, action, target, targetName, label, icon, iconKey; slot (1-based), default}
///           (icon = combat.queue_icons["<type>:<action>"] or ["<type>"]; iconKey = "<type>[:<action>]")
///   texts:  party.selected.currentIcon, party.selected.currentIconKey; party.members rows also carry currentIcon
///   actions (actionBind): party.select (record texts.id), party.next, party.previous, party.clearNewest,
///           party.cancel (record texts.sequence), party.promote (record texts.sequence -> first waiting slot),
///           combat.pause, combat.resume, combat.togglePause
void registerPartyQueueHud(HudDataContext& hud, PartyQueueHudHost host);

} // namespace UI
} // namespace Phyxel
