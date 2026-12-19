// Dialogue choice costs (feedback 2026-12-18 EndarSpire2): a choice priced in items, with the count derived from
// a skill (story variable or sheet), interpolated into the text, required to be held, and consumed atomically.
#include "ui/DialogueSystem.h"
#include <gtest/gtest.h>
#include <map>

using namespace Phyxel;
using namespace Phyxel::UI;
using json = nlohmann::json;

namespace {
DialogueTree tree(const json& choices) {
    json j = {{"id", "t"}, {"startNodeId", "start"},
              {"nodes", {{{"id", "start"}, {"speaker", "Terminal"}, {"text", "Locked."}, {"choices", choices}},
                         {{"id", "open"}, {"speaker", "Terminal"}, {"text", "Opened."}},
                         {{"id", "leave"}, {"speaker", "Terminal"}, {"text", "Bye."}}}}};
    return DialogueTree::fromJson(j);
}
struct Rig {
    DialogueSystem d;
    std::map<std::string, int> inv;
    std::map<std::string, json> vars;
    std::vector<std::pair<std::string, json>> events;
    Rig() {
        d.setInventoryHooks([this](const std::string& i) { return inv[i]; },
                            [this](const std::string& i, int n) {
                                if (inv[i] < n) return false;
                                inv[i] -= n;
                                return true;
                            });
        d.setVariableResolver([this](const std::string& n) -> std::optional<json> {
            auto it = vars.find(n);
            if (it == vars.end()) return std::nullopt;
            return it->second;
        });
        d.setEventSink([this](const std::string& e, const json& p) { events.push_back({e, p}); });
    }
    void open(DialogueTree& t) {
        ASSERT_TRUE(d.startConversation("Terminal", &t));
        d.advanceDialogue();   // finish typing -> choices
        ASSERT_EQ(d.getState(), DialogueState::ChoiceSelection);
    }
    std::vector<std::string> texts() const {
        std::vector<std::string> out;
        for (const auto& c : d.getAvailableChoices()) out.push_back(c.text);
        return out;
    }
};
const json kSpike = {{"text", "Slice it ({cost} {item}, you have {have})"}, {"nextNodeId", "open"},
                     {"cost", {{"item", "computer_spike"}, {"dc", 20}, {"skill_variable", "computer_use"},
                               {"divisor", 4}, {"minimum", 1}}}};
const json kLeave = {{"text", "Leave"}, {"nextNodeId", "leave"}};
} // namespace

TEST(DialogueCost, SkillDerivedCountIsInterpolatedAndConsumedAtomically) {
    Rig r;
    r.inv["computer_spike"] = 5;
    r.vars["computer_use"] = 8;   // ceil((20 - 8) / 4) = 3
    auto t = tree(json::array({kSpike, kLeave}));
    r.open(t);
    ASSERT_EQ(r.texts().size(), 2u);
    EXPECT_EQ(r.texts()[0], "Slice it (3 computer_spike, you have 5)");
    r.d.selectChoice(0);
    EXPECT_EQ(r.inv["computer_spike"], 2);
    EXPECT_EQ(r.d.getCurrentNodeId(), "open");
    ASSERT_FALSE(r.events.empty());
    bool paid = false;
    for (const auto& [e, p] : r.events)
        if (e == "dialogue_cost_paid") paid = p["count"] == 3 && p["item"] == "computer_spike";
    EXPECT_TRUE(paid);
}

TEST(DialogueCost, MinimumAndMaximumClampTheCount) {
    Rig r;
    r.inv["computer_spike"] = 9;
    r.vars["computer_use"] = 30;   // ceil(-10/4) = -2 -> minimum 1
    auto t = tree(json::array({kSpike, kLeave}));
    r.open(t);
    EXPECT_EQ(r.texts()[0], "Slice it (1 computer_spike, you have 9)");
    r.d.endConversation();
    json capped = kSpike;
    capped["cost"]["maximum"] = 2;
    r.vars["computer_use"] = 0;   // ceil(20/4) = 5 -> maximum 2
    auto t2 = tree(json::array({capped, kLeave}));
    r.open(t2);
    EXPECT_EQ(r.texts()[0], "Slice it (2 computer_spike, you have 9)");
}

TEST(DialogueCost, UnaffordableIsHiddenOrRefusedWithoutConsumingAnything) {
    Rig r;
    r.inv["computer_spike"] = 2;
    r.vars["computer_use"] = 8;   // needs 3
    auto t = tree(json::array({kSpike, kLeave}));
    r.open(t);
    EXPECT_EQ(r.texts(), std::vector<std::string>({"Leave"}));
    r.d.endConversation();
    // shown anyway: picking it is refused, nothing consumed, the node stays
    json shown = kSpike;
    shown["cost"]["show_unaffordable"] = true;
    auto t2 = tree(json::array({shown, kLeave}));
    r.open(t2);
    ASSERT_EQ(r.texts().size(), 2u);
    r.d.selectChoice(0);
    EXPECT_EQ(r.inv["computer_spike"], 2);
    EXPECT_EQ(r.d.getCurrentNodeId(), "start");
    EXPECT_EQ(r.d.getState(), DialogueState::ChoiceSelection);
    EXPECT_EQ(r.events.back().first, "dialogue_cost_refused");
}

TEST(DialogueCost, TheInventoryIsReadAgainAtSelection) {
    Rig r;
    r.inv["computer_spike"] = 3;
    r.vars["computer_use"] = 8;
    auto t = tree(json::array({kSpike, kLeave}));
    r.open(t);
    ASSERT_EQ(r.texts().size(), 2u);
    r.inv["computer_spike"] = 1;   // spent elsewhere while the choice was open
    r.d.selectChoice(0);
    EXPECT_EQ(r.inv["computer_spike"], 1);
    EXPECT_EQ(r.d.getCurrentNodeId(), "start");
}

TEST(DialogueCost, FixedCountItemConditionsAndFailClosed) {
    Rig r;
    r.inv["medpac"] = 2;
    json fixed = {{"text", "Heal him ({cost})"}, {"nextNodeId", "open"}, {"cost", {{"item", "medpac"}, {"count", 2}}}};
    json gated = {{"text", "I have a medpac"}, {"nextNodeId", "open"}, {"condition", {{"item", "medpac"}, {"gte", 1}}}};
    json missingVar = kSpike;   // computer_use not set -> not evaluable -> hidden
    auto t = tree(json::array({fixed, gated, missingVar, kLeave}));
    r.open(t);
    EXPECT_EQ(r.texts(), std::vector<std::string>({"Heal him (2)", "I have a medpac", "Leave"}));
    r.d.selectChoice(0);
    EXPECT_EQ(r.inv["medpac"], 0);
    r.d.endConversation();
    r.open(t);
    EXPECT_EQ(r.texts(), std::vector<std::string>({"Leave"}));
    // no hooks wired: a cost choice is never offered
    DialogueSystem bare;
    auto t2 = tree(json::array({fixed, kLeave}));
    ASSERT_TRUE(bare.startConversation("T", &t2));
    bare.advanceDialogue();
    EXPECT_EQ(bare.getAvailableChoices().size(), 1u);
}

TEST(DialogueCost, CostAndSkillCheckRoundTripThroughJson) {
    json sc = {{"text", "Persuade"}, {"nextNodeId", "open"}, {"skillCheck", {{"skill", "Persuasion"}, {"dc", 12}}},
               {"failNodeId", "leave"}};
    auto t = tree(json::array({kSpike, sc}));
    const json back = t.toJson();
    const auto t2 = DialogueTree::fromJson(back);
    const auto* n = t2.getNode("start");
    ASSERT_NE(n, nullptr);
    ASSERT_EQ(n->choices.size(), 2u);
    EXPECT_EQ(n->choices[0].costJson, kSpike["cost"]);
    EXPECT_TRUE(n->choices[1].skillCheckJson.is_object());
    EXPECT_EQ(n->choices[1].failNodeId, "leave");
}

// Feedback 2026-12-19 (EndarSpire2): a persistent trigger on dialogue_choice / conversation_ended never fired - the
// two events reached only the event log, not the host sink TriggerSystem listens on. Every lifecycle event reaches
// the sink now, with the data a trigger matches on (npc, tree, choice_index, choice_text).
TEST(DialogueLifecycleEvents, ChoiceStartAndEndReachTheTriggerSink) {
    Rig r;
    DialogueTree t = tree(json::array({{{"text", "[Use the escape pod.]"}, {"targetNodeId", "leave"}}}));
    r.open(t);
    r.d.selectChoice(0);
    r.d.endConversation();
    auto find = [&](const std::string& type) -> const json* {
        for (const auto& [e, p] : r.events)
            if (e == type) return &p;
        return nullptr;
    };
    const json* started = find("conversation_started");
    const json* choice = find("dialogue_choice");
    const json* ended = find("conversation_ended");
    ASSERT_NE(started, nullptr) << "conversation_started reaches the sink";
    ASSERT_NE(choice, nullptr) << "dialogue_choice reaches the sink";
    ASSERT_NE(ended, nullptr) << "conversation_ended reaches the sink";
    EXPECT_EQ((*choice)["npc"], "Terminal");
    EXPECT_EQ((*choice)["choice_index"], 0);
    EXPECT_EQ((*choice)["choice_text"], "[Use the escape pod.]");
    EXPECT_EQ((*choice)["tree"], "t");
    EXPECT_EQ((*ended)["npc"], "Terminal");
    EXPECT_EQ((*ended)["tree"], "t");
}
