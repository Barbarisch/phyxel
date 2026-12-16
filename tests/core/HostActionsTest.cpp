#include <gtest/gtest.h>

#include "core/HostActions.h"
#include "core/NPCManager.h"
#include "core/SoundRegistry.h"
#include "ui/DialogueSystem.h"

using namespace Phyxel;
using namespace Phyxel::Core;

// Feedback 2026-12-16 (EndarSpire2): start_dialogue and play_sound were "Unknown trigger action type" in the editor
// while fire_trigger still reported them executed. Core::HostActions is the one implementation both hosts call; every
// failure comes back as false + a reason (the host logs it and emits "trigger_action_failed"). The success paths
// (an NPC's attached tree starts, a Voice-channel file plays) are exercised live in the engine.

TEST(HostActionsTest, StartDialogueRefusesWithAReason) {
    NPCManager npcs;
    UI::DialogueSystem dialogue;
    std::string err;
    EXPECT_FALSE(HostActions::startNpcDialogue({{"type", "start_dialogue"}}, &npcs, &dialogue, &err));
    EXPECT_NE(err.find("missing 'npc'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::startNpcDialogue({{"npc", "npc_Guide"}}, &npcs, &dialogue, &err));
    EXPECT_NE(err.find("no NPC named 'Guide'"), std::string::npos) << "the npc_ prefix is accepted: " << err;
    EXPECT_FALSE(HostActions::startNpcDialogue({{"npc", "Guide"}}, nullptr, &dialogue, &err));
    EXPECT_FALSE(dialogue.isActive());
}

TEST(HostActionsTest, PlaySoundRefusesWithAReason) {
    SoundRegistry registry;
    std::string err;
    EXPECT_FALSE(HostActions::playSound({{"type", "play_sound"}}, nullptr, &registry, &err));
    EXPECT_NE(err.find("'file' or 'event'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playSound({{"event", "no.such.event"}}, nullptr, &registry, &err));
    EXPECT_NE(err.find("unknown sound event 'no.such.event'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playSound({{"file", "voices/line_001.wav"}}, nullptr, &registry, &err));
    EXPECT_NE(err.find("no audio system"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playSound({{"event", "x"}, {"position", {{"x", 1}}}}, nullptr, &registry, &err));
    EXPECT_NE(err.find("needs x, y and z"), std::string::npos) << err;
}
