#include <gtest/gtest.h>
#include <set>
#include "ui/DialogueData.h"
#include "ui/DialogueSystem.h"
#include "ui/SpeechBubbleManager.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <filesystem>

using namespace Phyxel;
using namespace Phyxel::UI;

// ============================================================================
// DialogueTree Tests
// ============================================================================

class DialogueTreeTest : public ::testing::Test {
protected:
    DialogueTree makeSimpleTree() {
        DialogueTree tree;
        tree.id = "test_tree";
        tree.startNodeId = "start";

        DialogueNode startNode;
        startNode.id = "start";
        startNode.speaker = "Guard";
        startNode.text = "Halt! Who goes there?";
        startNode.nextNodeId = "response";
        tree.nodes["start"] = startNode;

        DialogueNode responseNode;
        responseNode.id = "response";
        responseNode.speaker = "Guard";
        responseNode.text = "Move along then.";
        // No nextNodeId = end of conversation
        tree.nodes["response"] = responseNode;

        return tree;
    }

    DialogueTree makeChoiceTree() {
        DialogueTree tree;
        tree.id = "choice_tree";
        tree.startNodeId = "start";

        DialogueNode startNode;
        startNode.id = "start";
        startNode.speaker = "Merchant";
        startNode.text = "What do you want to buy?";
        startNode.choices.push_back({"Sword", "buy_sword"});
        startNode.choices.push_back({"Shield", "buy_shield"});
        startNode.choices.push_back({"Nothing", "goodbye"});
        tree.nodes["start"] = startNode;

        DialogueNode swordNode;
        swordNode.id = "buy_sword";
        swordNode.speaker = "Merchant";
        swordNode.text = "A fine choice!";
        tree.nodes["buy_sword"] = swordNode;

        DialogueNode shieldNode;
        shieldNode.id = "buy_shield";
        shieldNode.speaker = "Merchant";
        shieldNode.text = "Solid protection!";
        tree.nodes["buy_shield"] = shieldNode;

        DialogueNode goodbyeNode;
        goodbyeNode.id = "goodbye";
        goodbyeNode.speaker = "Merchant";
        goodbyeNode.text = "Come back anytime!";
        tree.nodes["goodbye"] = goodbyeNode;

        return tree;
    }
};

TEST_F(DialogueTreeTest, GetNode) {
    auto tree = makeSimpleTree();
    auto* node = tree.getNode("start");
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->speaker, "Guard");
    EXPECT_EQ(node->text, "Halt! Who goes there?");
}

TEST_F(DialogueTreeTest, GetNodeNotFound) {
    auto tree = makeSimpleTree();
    EXPECT_EQ(tree.getNode("nonexistent"), nullptr);
}

TEST_F(DialogueTreeTest, HasNode) {
    auto tree = makeSimpleTree();
    EXPECT_TRUE(tree.hasNode("start"));
    EXPECT_TRUE(tree.hasNode("response"));
    EXPECT_FALSE(tree.hasNode("missing"));
}

TEST_F(DialogueTreeTest, JsonRoundTrip) {
    auto original = makeChoiceTree();
    auto json = original.toJson();
    auto deserialized = DialogueTree::fromJson(json);

    EXPECT_EQ(deserialized.id, original.id);
    EXPECT_EQ(deserialized.startNodeId, original.startNodeId);
    EXPECT_EQ(deserialized.nodes.size(), original.nodes.size());

    auto* startNode = deserialized.getNode("start");
    ASSERT_NE(startNode, nullptr);
    EXPECT_EQ(startNode->speaker, "Merchant");
    EXPECT_EQ(startNode->choices.size(), 3u);
    EXPECT_EQ(startNode->choices[0].text, "Sword");
    EXPECT_EQ(startNode->choices[0].targetNodeId, "buy_sword");
}

TEST_F(DialogueTreeTest, JsonFromScratch) {
    nlohmann::json j = {
        {"id", "json_tree"},
        {"startNodeId", "n1"},
        {"nodes", nlohmann::json::array({
            {{"id", "n1"}, {"speaker", "NPC"}, {"text", "Hello"}, {"nextNodeId", "n2"},
             {"emotion", "happy"}, {"choices", nlohmann::json::array()}},
            {{"id", "n2"}, {"speaker", "NPC"}, {"text", "Goodbye"}, {"nextNodeId", ""},
             {"emotion", ""}, {"choices", nlohmann::json::array()}}
        })}
    };

    auto tree = DialogueTree::fromJson(j);
    EXPECT_EQ(tree.id, "json_tree");
    ASSERT_TRUE(tree.hasNode("n1"));
    ASSERT_TRUE(tree.hasNode("n2"));
    EXPECT_EQ(tree.getNode("n1")->emotion, "happy");
}

// ============================================================================
// DialogueSystem State Machine Tests
// ============================================================================

class DialogueSystemTest : public ::testing::Test {
protected:
    DialogueSystem system;

    DialogueTree makeLinearTree() {
        DialogueTree tree;
        tree.id = "linear";
        tree.startNodeId = "a";

        DialogueNode a; a.id = "a"; a.speaker = "NPC"; a.text = "Hello"; a.nextNodeId = "b";
        DialogueNode b; b.id = "b"; b.speaker = "NPC"; b.text = "Goodbye";
        tree.nodes["a"] = a;
        tree.nodes["b"] = b;
        return tree;
    }

    DialogueTree makeChoiceTree() {
        DialogueTree tree;
        tree.id = "choice";
        tree.startNodeId = "q";

        DialogueNode q;
        q.id = "q"; q.speaker = "NPC"; q.text = "Pick one";
        q.choices.push_back({"Option A", "aa"});
        q.choices.push_back({"Option B", "bb"});

        DialogueNode aa; aa.id = "aa"; aa.speaker = "NPC"; aa.text = "You chose A";
        DialogueNode bb; bb.id = "bb"; bb.speaker = "NPC"; bb.text = "You chose B";

        tree.nodes["q"] = q;
        tree.nodes["aa"] = aa;
        tree.nodes["bb"] = bb;
        return tree;
    }
};

TEST_F(DialogueSystemTest, InitiallyInactive) {
    EXPECT_FALSE(system.isActive());
    EXPECT_EQ(system.getState(), DialogueState::Inactive);
}

TEST_F(DialogueSystemTest, StartConversation) {
    auto tree = makeLinearTree();
    bool started = system.startConversation("TestNPC", &tree);
    EXPECT_TRUE(started);
    EXPECT_TRUE(system.isActive());
    EXPECT_EQ(system.getCurrentSpeaker(), "NPC");
    EXPECT_EQ(system.getCurrentText(), "Hello");
}

TEST_F(DialogueSystemTest, CannotStartWhileActive) {
    auto tree = makeLinearTree();
    system.startConversation("NPC1", &tree);
    bool second = system.startConversation("NPC2", &tree);
    EXPECT_FALSE(second);
}

TEST_F(DialogueSystemTest, TypewriterEffect) {
    system.setTypingSpeed(10.0f); // 10 chars/sec
    auto tree = makeLinearTree();
    system.startConversation("NPC", &tree);

    EXPECT_EQ(system.getState(), DialogueState::Typing);
    EXPECT_EQ(system.getRevealedText(), "");

    // Advance typewriter partially
    system.update(0.3f); // Should reveal 3 chars
    EXPECT_EQ(system.getRevealedText().size(), 3u);
    EXPECT_EQ(system.getRevealedText(), "Hel");
}

TEST_F(DialogueSystemTest, SkipTypewriter) {
    system.setTypingSpeed(5.0f);
    auto tree = makeLinearTree();
    system.startConversation("NPC", &tree);

    EXPECT_EQ(system.getState(), DialogueState::Typing);
    system.advanceDialogue(); // Skip
    EXPECT_EQ(system.getRevealedText(), "Hello");
    // After skipping, should be waiting for input (linear node)
    EXPECT_EQ(system.getState(), DialogueState::WaitingForInput);
}

TEST_F(DialogueSystemTest, AdvanceToNextNode) {
    auto tree = makeLinearTree();
    system.startConversation("NPC", &tree);

    // Skip typewriter on first node
    system.advanceDialogue();
    EXPECT_EQ(system.getState(), DialogueState::WaitingForInput);

    // Advance to next node
    system.advanceDialogue();
    EXPECT_EQ(system.getCurrentText(), "Goodbye");
    EXPECT_TRUE(system.isActive());
}

TEST_F(DialogueSystemTest, EndOfTree) {
    auto tree = makeLinearTree();
    system.startConversation("NPC", &tree);

    system.advanceDialogue(); // skip typewriter on "Hello"
    system.advanceDialogue(); // go to "Goodbye"
    system.advanceDialogue(); // skip typewriter on "Goodbye"
    system.advanceDialogue(); // end (no nextNodeId)

    EXPECT_FALSE(system.isActive());
    EXPECT_EQ(system.getState(), DialogueState::Inactive);
}

TEST_F(DialogueSystemTest, ChoiceSelection) {
    auto tree = makeChoiceTree();
    system.startConversation("NPC", &tree);

    // Skip typewriter
    system.advanceDialogue();
    EXPECT_EQ(system.getState(), DialogueState::ChoiceSelection);
    EXPECT_EQ(system.getAvailableChoices().size(), 2u);

    // Select choice B
    system.selectChoice(1);
    EXPECT_EQ(system.getCurrentText(), "You chose B");
}

TEST_F(DialogueSystemTest, InvalidChoiceIgnored) {
    auto tree = makeChoiceTree();
    system.startConversation("NPC", &tree);
    system.advanceDialogue(); // skip typewriter → ChoiceSelection

    system.selectChoice(5); // out of range
    EXPECT_EQ(system.getState(), DialogueState::ChoiceSelection); // unchanged
    system.selectChoice(-1); // negative
    EXPECT_EQ(system.getState(), DialogueState::ChoiceSelection); // unchanged
}

TEST_F(DialogueSystemTest, EndConversationManually) {
    auto tree = makeLinearTree();
    system.startConversation("NPC", &tree);
    EXPECT_TRUE(system.isActive());

    system.endConversation();
    EXPECT_FALSE(system.isActive());
}

TEST_F(DialogueSystemTest, EndCallback) {
    std::string callbackNPC;
    std::string callbackNode;
    system.setConversationEndCallback([&](const std::string& npc, const std::string& node) {
        callbackNPC = npc;
        callbackNode = node;
    });

    auto tree = makeLinearTree();
    system.startConversation("TestNPC", &tree);
    system.endConversation();

    EXPECT_EQ(callbackNPC, "TestNPC");
}

TEST_F(DialogueSystemTest, NullTreeRejected) {
    bool ok = system.startConversation("NPC", nullptr);
    EXPECT_FALSE(ok);
    EXPECT_FALSE(system.isActive());
}

TEST_F(DialogueSystemTest, TypingSpeed) {
    system.setTypingSpeed(100.0f);
    EXPECT_FLOAT_EQ(system.getTypingSpeed(), 100.0f);
}

TEST_F(DialogueSystemTest, ChoiceConditionFiltering) {
    DialogueTree tree;
    tree.id = "cond";
    tree.startNodeId = "q";

    DialogueNode q;
    q.id = "q"; q.speaker = "NPC"; q.text = "Choose";
    DialogueChoice c1; c1.text = "Always"; c1.targetNodeId = "a";
    DialogueChoice c2; c2.text = "Never"; c2.targetNodeId = "b";
    c2.condition = []() { return false; }; // This choice should be filtered
    DialogueChoice c3; c3.text = "Also always"; c3.targetNodeId = "c";
    q.choices = {c1, c2, c3};
    tree.nodes["q"] = q;

    DialogueNode a; a.id = "a"; a.speaker = "NPC"; a.text = "A";
    DialogueNode b; b.id = "b"; b.speaker = "NPC"; b.text = "B";
    DialogueNode c; c.id = "c"; c.speaker = "NPC"; c.text = "C";
    tree.nodes["a"] = a;
    tree.nodes["b"] = b;
    tree.nodes["c"] = c;

    system.startConversation("NPC", &tree);
    system.advanceDialogue(); // skip typewriter

    // Only 2 choices should be available (the one with false condition filtered)
    EXPECT_EQ(system.getAvailableChoices().size(), 2u);
    EXPECT_EQ(system.getAvailableChoices()[0].text, "Always");
    EXPECT_EQ(system.getAvailableChoices()[1].text, "Also always");
}

// ============================================================================
// SpeechBubbleManager Tests
// ============================================================================

class SpeechBubbleManagerTest : public ::testing::Test {
protected:
    SpeechBubbleManager manager;
};

TEST_F(SpeechBubbleManagerTest, InitiallyEmpty) {
    EXPECT_EQ(manager.getBubbleCount(), 0u);
    EXPECT_TRUE(manager.getBubbles().empty());
}

TEST_F(SpeechBubbleManagerTest, CreateBubble) {
    manager.say("entity_1", "Hello world!", 3.0f);
    EXPECT_EQ(manager.getBubbleCount(), 1u);
    EXPECT_EQ(manager.getBubbles()[0].text, "Hello world!");
    EXPECT_EQ(manager.getBubbles()[0].speakerEntityId, "entity_1");
}

TEST_F(SpeechBubbleManagerTest, BubbleExpires) {
    manager.say("e1", "Temp", 1.0f);
    EXPECT_EQ(manager.getBubbleCount(), 1u);

    manager.update(0.5f);
    EXPECT_EQ(manager.getBubbleCount(), 1u); // Still alive

    manager.update(0.6f); // Total elapsed > 1.0
    EXPECT_EQ(manager.getBubbleCount(), 0u); // Gone
}

TEST_F(SpeechBubbleManagerTest, MaxBubblesEviction) {
    for (size_t i = 0; i < SpeechBubbleManager::MAX_BUBBLES + 2; ++i) {
        manager.say("e" + std::to_string(i), "Msg " + std::to_string(i));
    }
    EXPECT_EQ(manager.getBubbleCount(), SpeechBubbleManager::MAX_BUBBLES);
    // Oldest should have been evicted
    EXPECT_EQ(manager.getBubbles()[0].text, "Msg 2"); // 0 and 1 evicted
}

TEST_F(SpeechBubbleManagerTest, OpacityBeforeFade) {
    manager.say("e1", "Test", 10.0f);
    const auto& bubble = manager.getBubbles()[0];
    EXPECT_FLOAT_EQ(manager.getBubbleOpacity(bubble), 1.0f);
}

TEST_F(SpeechBubbleManagerTest, OpacityDuringFade) {
    manager.say("e1", "Test", 10.0f);
    manager.update(8.0f); // Past 70% (7.0s)
    const auto& bubble = manager.getBubbles()[0];
    float opacity = manager.getBubbleOpacity(bubble);
    EXPECT_GT(opacity, 0.0f);
    EXPECT_LT(opacity, 1.0f);
}

TEST_F(SpeechBubbleManagerTest, WorldPositionNoRegistry) {
    manager.say("e1", "Test");
    const auto& bubble = manager.getBubbles()[0];
    glm::vec3 pos = manager.getBubbleWorldPosition(bubble);
    EXPECT_EQ(pos, glm::vec3(0)); // No registry set
}

TEST_F(SpeechBubbleManagerTest, MultipleBubbles) {
    manager.say("e1", "First", 5.0f);
    manager.say("e2", "Second", 5.0f);
    manager.say("e3", "Third", 5.0f);
    EXPECT_EQ(manager.getBubbleCount(), 3u);
}

// ============================================================================
// StaticDialogueProvider Tests
// ============================================================================

TEST(DialogueProviderTest, StaticProvider) {
    DialogueTree tree;
    tree.id = "provider_test";
    tree.startNodeId = "start";

    StaticDialogueProvider provider(std::move(tree));
    auto* t = provider.getDialogueTree();
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(t->id, "provider_test");
}

TEST(DialogueProviderTest, SetTree) {
    DialogueTree tree1;
    tree1.id = "tree1";
    StaticDialogueProvider provider(std::move(tree1));

    DialogueTree tree2;
    tree2.id = "tree2";
    provider.setTree(std::move(tree2));

    EXPECT_EQ(provider.getDialogueTree()->id, "tree2");
}

// ============================================================================
// Dialogue File I/O Tests
// ============================================================================

class DialogueFileTest : public ::testing::Test {
protected:
    std::string testDir;

    void SetUp() override {
        // Per-test folder under the (per-process) temp dir: a fixed cwd-relative folder collided across parallel batches.
        testDir = (std::filesystem::temp_directory_path() /
                   ("test_dialogues_tmp_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name())))
                      .string();
        std::filesystem::create_directories(testDir);
    }

    void TearDown() override {
        std::filesystem::remove_all(testDir);
    }

    void writeJsonFile(const std::string& filename, const nlohmann::json& j) {
        std::ofstream file(testDir + "/" + filename);
        file << j.dump(2);
    }
};

TEST_F(DialogueFileTest, LoadValidFile) {
    nlohmann::json j = {
        {"id", "test_load"},
        {"startNodeId", "start"},
        {"nodes", nlohmann::json::array({
            {{"id", "start"}, {"speaker", "NPC"}, {"text", "Hello from file!"},
             {"nextNodeId", ""}, {"emotion", ""}, {"choices", nlohmann::json::array()}}
        })}
    };
    writeJsonFile("test.json", j);

    auto tree = loadDialogueFile(testDir + "/test.json");
    ASSERT_TRUE(tree.has_value());
    EXPECT_EQ(tree->id, "test_load");
    ASSERT_TRUE(tree->hasNode("start"));
    EXPECT_EQ(tree->getNode("start")->text, "Hello from file!");
}

TEST_F(DialogueFileTest, LoadMissingFile) {
    auto tree = loadDialogueFile(testDir + "/nonexistent.json");
    EXPECT_FALSE(tree.has_value());
}

TEST_F(DialogueFileTest, LoadInvalidJson) {
    std::ofstream file(testDir + "/bad.json");
    file << "this is not JSON {{{";
    file.close();

    auto tree = loadDialogueFile(testDir + "/bad.json");
    EXPECT_FALSE(tree.has_value());
}

TEST_F(DialogueFileTest, ListFiles) {
    writeJsonFile("a_dialogue.json", nlohmann::json::object());
    writeJsonFile("b_dialogue.json", nlohmann::json::object());
    writeJsonFile("not_json.txt", nlohmann::json::object());

    auto files = listDialogueFiles(testDir);
    EXPECT_EQ(files.size(), 2u);
    EXPECT_EQ(files[0], "a_dialogue.json");
    EXPECT_EQ(files[1], "b_dialogue.json");
}

TEST_F(DialogueFileTest, ListEmptyDir) {
    auto files = listDialogueFiles(testDir);
    EXPECT_TRUE(files.empty());
}

TEST_F(DialogueFileTest, ListNonexistentDir) {
    auto files = listDialogueFiles("nonexistent_directory_12345");
    EXPECT_TRUE(files.empty());
}

TEST_F(DialogueFileTest, LoadWithChoices) {
    nlohmann::json j = {
        {"id", "choice_file"},
        {"startNodeId", "q"},
        {"nodes", nlohmann::json::array({
            {{"id", "q"}, {"speaker", "Guard"}, {"text", "Who are you?"},
             {"nextNodeId", ""}, {"emotion", "stern"},
             {"choices", nlohmann::json::array({
                 {{"text", "A friend."}, {"targetNodeId", "friend"}},
                 {{"text", "Nobody."}, {"targetNodeId", "nobody"}}
             })}},
            {{"id", "friend"}, {"speaker", "Guard"}, {"text", "Welcome then."},
             {"nextNodeId", ""}, {"emotion", "happy"}, {"choices", nlohmann::json::array()}},
            {{"id", "nobody"}, {"speaker", "Guard"}, {"text", "Move along."},
             {"nextNodeId", ""}, {"emotion", "neutral"}, {"choices", nlohmann::json::array()}}
        })}
    };
    writeJsonFile("choices.json", j);

    auto tree = loadDialogueFile(testDir + "/choices.json");
    ASSERT_TRUE(tree.has_value());
    EXPECT_EQ(tree->nodes.size(), 3u);
    auto* q = tree->getNode("q");
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(q->choices.size(), 2u);
    EXPECT_EQ(q->emotion, "stern");
}


// Feedback 2026-12-16: per-node recorded audio. The line starts when its node is entered, is CUT when the player
// advances (never talks over the next line) and when the conversation ends, round-trips through JSON, and a line that
// cannot play is reported (dialogue_audio_failed) rather than silently skipped.
TEST_F(DialogueSystemTest, NodeAudioPlaysOnEntryAndIsCutOnAdvanceAndEnd) {
    auto tree = makeLinearTree();
    for (auto& [id, n] : tree.nodes) n.audio = "voices/" + id + ".wav";
    EXPECT_EQ(UI::DialogueTree::fromJson(tree.toJson()).nodes.at(tree.startNodeId).audio,
              "voices/" + tree.startNodeId + ".wav");

    std::vector<std::string> played;
    std::vector<int> stopped;
    int next = 7;
    system.setLinePlayer(
        [&](const std::string& file, const glm::vec3*, std::string*) { played.push_back(file); return next++; },
        [&](int h) { stopped.push_back(h); });

    system.startConversation("NPC", &tree);
    ASSERT_EQ(played.size(), 1u);
    EXPECT_EQ(played[0], "voices/" + tree.startNodeId + ".wav");
    EXPECT_EQ(system.currentLineHandle(), 7);

    system.advanceDialogue();   // skip the typewriter: the line keeps playing
    EXPECT_TRUE(stopped.empty());
    system.advanceDialogue();   // next node: line 7 is cut, line 8 starts
    ASSERT_EQ(stopped.size(), 1u);
    EXPECT_EQ(stopped[0], 7);
    ASSERT_EQ(played.size(), 2u);
    EXPECT_EQ(system.currentLineHandle(), 8);

    system.endConversation();
    ASSERT_EQ(stopped.size(), 2u);
    EXPECT_EQ(stopped[1], 8);
    EXPECT_EQ(system.currentLineHandle(), -1);
}

TEST_F(DialogueSystemTest, NodeAudioThatCannotPlayIsReported) {
    auto tree = makeLinearTree();
    tree.nodes.at(tree.startNodeId).audio = "voices/missing.wav";
    std::vector<nlohmann::json> events;
    system.setEventSink([&](const std::string& type, const nlohmann::json& data) {
        if (type == "dialogue_audio_failed") events.push_back(data);
    });
    system.setLinePlayer(
        [](const std::string& file, const glm::vec3*, std::string* err) { *err = "no sound file '" + file + "'"; return -1; },
        [](int) {});
    system.startConversation("NPC", &tree);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].value("audio", ""), "voices/missing.wav");
    EXPECT_NE(events[0].value("error", "").find("missing.wav"), std::string::npos);
    EXPECT_EQ(system.currentLineHandle(), -1);
    EXPECT_TRUE(system.isActive());   // the conversation still runs (text, TTS fallback)
}

// Feedback 2026-12-29 LOTR_FOFTR: a voiced opening needed one key press per line. A "cinematic" tree advances each
// linear line on its own: holdSeconds after its recorded line ends, or after a reading time when it has none.
TEST_F(DialogueSystemTest, CinematicTreeAdvancesWhenTheRecordedLineEnds) {
    const DialogueTree tree = DialogueTree::fromJson(nlohmann::json::parse(R"({
        "id": "intro", "startNodeId": "a", "cinematic": {"holdSeconds": 0.5},
        "nodes": [
          {"id": "a", "speaker": "Guide", "text": "Long ago...", "audio": "voices/a.wav", "nextNodeId": "b"},
          {"id": "b", "speaker": "Guide", "text": "0123456789", "nextNodeId": "c"},
          {"id": "c", "speaker": "Guide", "text": "Choose", "choices": [{"text": "Go", "targetNodeId": "a"}]}
        ]})"));
    std::set<int> playing;
    system.setLinePlayer(
        [&](const std::string&, const glm::vec3*, std::string*) { playing.insert(1); return 1; },
        [&](int h) { playing.erase(h); },
        [&](int h) { return playing.count(h) > 0; });
    ASSERT_TRUE(system.startConversation("Guide", &tree));
    EXPECT_TRUE(system.isAutoAdvancing());

    for (int i = 0; i < 100; ++i) system.update(0.1f);   // 10 s: the line is still playing - never advances
    EXPECT_EQ(system.getCurrentNodeId(), "a");
    playing.clear();                                      // the recording ends
    system.update(0.3f);
    EXPECT_EQ(system.getCurrentNodeId(), "a");            // inside the 0.5 s hold
    system.update(0.3f);
    EXPECT_EQ(system.getCurrentNodeId(), "b");

    // No audio: a reading time of max(minSeconds 1.5, 0.055 s x 10 chars) = 1.5 s.
    system.update(1.4f);
    EXPECT_EQ(system.getCurrentNodeId(), "b");
    system.update(0.2f);
    EXPECT_EQ(system.getCurrentNodeId(), "c");

    // A choice node waits for the player however long it is up.
    for (int i = 0; i < 50; ++i) system.update(0.2f);
    EXPECT_EQ(system.getCurrentNodeId(), "c");
    EXPECT_FALSE(system.isAutoAdvancing());
}

TEST_F(DialogueSystemTest, CinematicFramingFramesEachSpeakerAndReleasesTheCamera) {
    const DialogueTree tree = DialogueTree::fromJson(nlohmann::json::parse(R"({
        "id": "intro", "startNodeId": "a", "cinematic": {"frameSpeaker": true},
        "nodes": [
          {"id": "a", "speaker": "Gandalf", "text": "Hi", "nextNodeId": "b"},
          {"id": "b", "speaker": "Frodo", "text": "Hello", "frame": "player", "autoAdvance": false}
        ]})"));
    std::vector<nlohmann::json> actions;
    system.setActionExecutor([&](const nlohmann::json& a) { actions.push_back(a); });
    ASSERT_TRUE(system.startConversation("Gandalf", &tree));
    ASSERT_EQ(actions.size(), 1u);
    EXPECT_EQ(actions[0]["type"], "set_camera_pose");
    EXPECT_EQ(actions[0]["frame_actor"], "Gandalf");
    system.update(2.0f);   // past the reading time
    EXPECT_EQ(system.getCurrentNodeId(), "b");
    ASSERT_EQ(actions.size(), 2u);
    EXPECT_EQ(actions[1]["frame_actor"], "player");   // the node's own "frame"
    system.update(10.0f);
    EXPECT_EQ(system.getCurrentNodeId(), "b");        // "autoAdvance": false waits for the player
    system.advanceDialogue();
    system.advanceDialogue();
    EXPECT_FALSE(system.isActive());
    ASSERT_EQ(actions.size(), 3u);
    EXPECT_EQ(actions[2]["type"], "release_camera");
}

// Feedback EndarSpire2 2026-12-31: a voiced linear line waited for input 12 s after its clip ended. With
// "advanceAfterAudio" (no cinematic), a voiced line advances after its clip, a failed clip falls back to a reading
// time, an unvoiced line and a choice still wait for the player.
TEST_F(DialogueSystemTest, AdvanceAfterAudioMovesOnWhenTheVoiceEnds) {
    const DialogueTree tree = DialogueTree::fromJson(nlohmann::json::parse(R"({
        "id": "trask", "startNodeId": "a", "advanceAfterAudio": true,
        "nodes": [
          {"id": "a", "speaker": "Trask", "text": "Get up!", "audio": "kotor/a.wav", "nextNodeId": "b"},
          {"id": "b", "speaker": "Trask", "text": "0123456789", "audio": "kotor/missing.wav", "nextNodeId": "c"},
          {"id": "c", "speaker": "Trask", "text": "Unvoiced", "nextNodeId": "d"},
          {"id": "d", "speaker": "Trask", "text": "Ready?", "audio": "kotor/d.wav",
           "choices": [{"text": "Yes", "targetNodeId": "a"}]}
        ]})"));
    std::set<int> playing;
    system.setLinePlayer(
        [&](const std::string& f, const glm::vec3*, std::string* err) {
            if (f.find("missing") != std::string::npos) { *err = "no file"; return -1; }
            playing.insert(1); return 1; },
        [&](int h) { playing.erase(h); },
        [&](int h) { return playing.count(h) > 0; });
    ASSERT_TRUE(system.startConversation("Trask", &tree));
    EXPECT_TRUE(system.isAutoAdvancing());
    for (int i = 0; i < 50; ++i) system.update(0.1f);     // clip still playing
    EXPECT_EQ(system.getCurrentNodeId(), "a");
    playing.clear();
    system.update(0.5f);                                  // default hold 0.4 s
    EXPECT_EQ(system.getCurrentNodeId(), "b");
    system.update(1.6f);                                  // failed clip: reading time 1.5 s
    EXPECT_EQ(system.getCurrentNodeId(), "c");
    EXPECT_FALSE(system.isAutoAdvancing());              // unvoiced: waits
    for (int i = 0; i < 50; ++i) system.update(0.2f);
    EXPECT_EQ(system.getCurrentNodeId(), "c");
}
