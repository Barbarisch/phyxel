#pragma once

#include "ui/DialogueData.h"
#include "core/DialogueSkillCheck.h"
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include <glm/vec3.hpp>
#include <mutex>
#include <memory>

namespace Phyxel {

namespace Scene { class NPCEntity; }
namespace Core { class GameEventLog; }
namespace AI { class TTSService; }

namespace UI {

/// States of the dialogue state machine.
enum class DialogueState {
    Inactive,        ///< No conversation active
    Typing,          ///< Text being revealed character by character
    WaitingForInput, ///< Full text shown, waiting for Enter to advance
    ChoiceSelection, ///< Choices displayed, waiting for 1-4 key
    AITextInput,     ///< AI conversation: player types a message
    AIWaitingForResponse ///< AI conversation: waiting for AI reply
};

/// A single message in an AI conversation history.
struct AIConversationMessage {
    std::string speaker;  ///< "Player" or NPC name
    std::string text;
    std::string emotion;  ///< Only for NPC messages
};

/// Manages RPG-style dialogue conversations with NPCs.
/// Handles typewriter reveal, choice selection, tree traversal,
/// and AI-driven free-text conversations.
class DialogueSystem {
public:
    using ConversationEndCallback = std::function<void(const std::string& npcName,
                                                       const std::string& lastNodeId)>;

    DialogueSystem() = default;

    // === Static dialogue tree methods ===

    /// Start a conversation with an NPC using a dialogue tree.
    bool startConversation(Scene::NPCEntity* npc, const DialogueTree* tree);

    /// Start a conversation with just a name and tree (no NPC entity needed).
    bool startConversation(const std::string& speakerName, const DialogueTree* tree);

    /// Same, the system keeping its own copy of the tree for the conversation's life (radio, narrator, off-screen
    /// speaker: no NPC holds it). Feedback 2026-12-17.
    bool startConversation(const std::string& speakerName, DialogueTree tree);

    /// Advance dialogue: skip typewriter or go to next node (Enter key).
    void advanceDialogue();

    /// Select a choice by index (0-based). Only valid in ChoiceSelection state.
    void selectChoice(int index);

    /// End the current conversation (Esc key).
    void endConversation();

    /// Update typewriter effect.
    void update(float dt);

    // === AI conversation methods ===

    /// Start an AI-driven conversation with an NPC.
    /// The sendMessage callback is called when the player submits text.
    using AISendCallback = std::function<void(const std::string& playerMessage)>;
    bool startAIConversation(Scene::NPCEntity* npc, const std::string& npcName,
                              AISendCallback sendCallback);

    /// Called by the player to submit their typed message (Enter key in AITextInput state).
    void submitPlayerMessage();

    /// Submit a message programmatically (for API/MCP use).
    void submitAIInput(const std::string& message);

    /// Called from the AI system when the NPC's response arrives.
    /// Thread-safe: can be called from the Goose SSE callback thread.
    void receiveAIResponse(const std::string& text, const std::string& emotion = "");

    // === AI Enhancement (hybrid dialogue) ===

    /// Callback invoked when a tree node is loaded for an AI-enhanced NPC.
    /// The implementation should ask the AI to rephrase the text in character.
    using AIEnhanceCallback = std::function<void(const std::string& nodeId,
                                                  const std::string& nodeText,
                                                  const std::string& speaker,
                                                  const std::string& emotion)>;

    /// Set/clear the AI enhancement callback. When set, tree dialogue nodes
    /// are sent to AI for in-character rephrasing. Static text shows immediately;
    /// if AI responds during the typewriter phase, it replaces the text.
    void setAIEnhanceCallback(AIEnhanceCallback callback) { m_aiEnhanceCallback = std::move(callback); }

    /// Called from AI system when an enhanced version of a node's text arrives.
    /// Thread-safe: can be called from the Goose SSE callback thread.
    void receiveAIEnhancement(const std::string& nodeId, const std::string& text, const std::string& emotion = "");

    // --- State queries ---
    bool isActive() const { return m_state != DialogueState::Inactive; }
    bool isAIConversation() const { return m_isAIMode; }
    DialogueState getState() const { return m_state; }

    /// Speaker name for the current node.
    const std::string& getCurrentSpeaker() const { return m_currentSpeaker; }
    /// Full text of the current node.
    const std::string& getCurrentText() const { return m_currentFullText; }
    /// Revealed portion of text (typewriter effect).
    const std::string& getRevealedText() const { return m_revealedText; }
    /// Current emotion tag.
    const std::string& getCurrentEmotion() const { return m_currentEmotion; }
    /// Available choices (empty if not in ChoiceSelection state or linear node).
    const std::vector<DialogueChoice>& getAvailableChoices() const { return m_availableChoices; }
    const std::string& getCurrentNodeId() const { return m_currentNodeId; }
    /// The NPC entity in conversation (may be nullptr for dynamic dialogues).
    Scene::NPCEntity* getConversationNPC() const { return m_npc; }

    /// AI text input buffer (mutable for ImGui input).
    char* getInputBuffer() { return m_inputBuffer; }
    static constexpr size_t INPUT_BUFFER_SIZE = 256;

    /// AI conversation history.
    const std::vector<AIConversationMessage>& getConversationHistory() const { return m_conversationHistory; }

    // --- Configuration ---
    void setTypingSpeed(float charsPerSecond) { m_typingSpeed = charsPerSecond; }
    float getTypingSpeed() const { return m_typingSpeed; }

    void setConversationEndCallback(ConversationEndCallback callback) {
        m_endCallback = std::move(callback);
    }

    void setGameEventLog(Core::GameEventLog* log) { m_gameEventLog = log; }

    // === Declarative dialogue hooks (see docs/GameCreationGuide.md) ===

    /// Forwards dialogue gameplay events (currently "dialogue_node_reached"
    /// {tree, node, speaker}) to the host — wire it to TriggerSystem::onEvent so
    /// triggers can react to conversation progress.
    using EventSink = std::function<void(const std::string& type, const nlohmann::json& data)>;
    void setEventSink(EventSink sink) { m_eventSink = std::move(sink); }

    /// Executes one declarative node action (an entry of DialogueNode::actions).
    /// Wire to the same executor that handles trigger "then" entries so dialogue
    /// and triggers share one action vocabulary.
    using ActionExecutor = std::function<void(const nlohmann::json& action)>;
    void setActionExecutor(ActionExecutor exec) { m_actionExecutor = std::move(exec); }

    /// Resolves a story variable by name for choice conditions. Return nullopt
    /// when the variable doesn't exist. Wire to StoryEngine's WorldState.
    using VariableResolver = std::function<std::optional<nlohmann::json>(const std::string& name)>;
    void setVariableResolver(VariableResolver resolver) { m_variableResolver = std::move(resolver); }

    /// Skill-check choices (DialogueChoice::skillCheckJson): the host returns the
    /// PLAYER's bonus for a check — skill bonus / ability modifier from the
    /// CharacterSheet, or the reputation SCORE for a ReputationGate. The
    /// DialogueSystem rolls the d20 itself and branches pass/fail. Without a
    /// resolver the bonus is 0 (the check still rolls, so a game with no sheet
    /// still gets a fair d20 gate instead of a dead option).
    using SkillBonusResolver = std::function<int(const Core::DialogueSkillCheck& check)>;
    void setSkillBonusResolver(SkillBonusResolver resolver) { m_skillBonusResolver = std::move(resolver); }

    /// The player's inventory, for choice costs ("cost") and item-count conditions ({"item":"x","gte":2}).
    /// count(item) -> how many the player holds; consume(item, n) removes exactly n or nothing (returns success).
    /// Without hooks a cost choice is never offered (fails closed) and an item condition reads 0.
    using ItemCount = std::function<int(const std::string& item)>;
    using ItemConsume = std::function<bool(const std::string& item, int count)>;
    void setInventoryHooks(ItemCount count, ItemConsume consume) { m_itemCount = std::move(count); m_itemConsume = std::move(consume); }

    /// A cost resolved now: the count it asks, what the player holds, and an error when it cannot be evaluated.
    struct ChoiceCost { std::string item; int count = 0; int have = 0; bool affordable = false; std::string error; };
    ChoiceCost evaluateCost(const nlohmann::json& cost) const;

    /// Optional local TTS for speaking NPC lines. Null = text-only (default).
    void setTTSService(AI::TTSService* tts) { m_tts = tts; }

    /// Recorded per-node audio (DialogueNode::audio). play(file, speakerPosOrNull) returns a handle >= 0, or -1
    /// with *error set; stop(handle) cuts it. Without a player, a node's audio is reported once per node
    /// (dialogue_audio_failed) and the line falls back to TTS. Hosts wire this via HostActions::wireDialogueAudio.
    using LinePlayer = std::function<int(const std::string& file, const glm::vec3* position, std::string* error)>;
    using LineStopper = std::function<void(int handle)>;
    /// Whether a handle is still playing (cinematic auto-advance waits for it). Unset: a line counts as playing
    /// for its node's "duration" or reading time.
    using LineActive = std::function<bool(int handle)>;
    void setLinePlayer(LinePlayer play, LineStopper stop, LineActive active = {}) {
        m_linePlay = std::move(play);
        m_lineStop = std::move(stop);
        m_lineActive = std::move(active);
    }
    /// Cinematic trees: seconds until the current line advances on its own (-1 = it waits for the player or for
    /// its recorded line to end).
    /// True when the current line advances on its own (a cinematic tree's linear line): hosts hide the
    /// "[Enter] >>>" prompt then.
    bool isAutoAdvancing() const {
        if (!m_tree || !m_tree->cinematic.on || m_isAIMode) return false;
        const auto* node = m_tree->getNode(m_currentNodeId);
        return node && node->choices.empty() && node->autoAdvance != 0;
    }
    float autoAdvanceRemaining() const { return m_autoTarget > 0.0f ? std::max(0.0f, m_autoTarget - m_autoTimer) : -1.0f; }
    /// The handle of the recorded line now playing, or -1.
    int currentLineHandle() const { return m_lineHandle; }

private:
    void loadNode(const std::string& nodeId);
    void stopLine();
    /// Plays the node's recorded line. True = it is playing (the caller must not TTS/AI-enhance the node).
    bool playLine(const DialogueNode& node);
    /// Evaluate a DialogueChoice::conditionJson against story variables.
    /// Empty condition = true; missing resolver/variable fails CLOSED (hidden).
    bool evaluateCondition(const nlohmann::json& condition) const;
    void finishTyping();
    void applyPendingAIResponse();
    void applyPendingEnhancement();

    /// Speak an NPC line through TTS (no-op if TTS unset or speaker is the player).
    void speakLine(const std::string& speaker, const std::string& text);

    DialogueState m_state = DialogueState::Inactive;
    const DialogueTree* m_tree = nullptr;
    std::unique_ptr<DialogueTree> m_ownedTree;   ///< a speaker-only tree the system keeps alive
    Scene::NPCEntity* m_npc = nullptr;
    std::string m_npcName;

    // Current node state (static dialogue)
    std::string m_currentNodeId;
    std::string m_currentSpeaker;
    std::string m_currentFullText;
    std::string m_currentEmotion;
    std::string m_revealedText;
    std::vector<DialogueChoice> m_availableChoices;

    // Typewriter
    float m_typingSpeed = 30.0f;
    float m_typingProgress = 0.0f;
    int m_revealedCharCount = 0;

    // AI conversation state
    bool m_isAIMode = false;
    char m_inputBuffer[INPUT_BUFFER_SIZE] = {};
    std::vector<AIConversationMessage> m_conversationHistory;
    AISendCallback m_aiSendCallback;

    // Thread-safe pending AI response (set from SSE thread, consumed on main thread)
    std::mutex m_pendingMutex;
    std::string m_pendingResponseText;
    std::string m_pendingResponseEmotion;
    bool m_hasPendingResponse = false;

    // AI Enhancement (hybrid dialogue)
    AIEnhanceCallback m_aiEnhanceCallback;
    std::mutex m_enhanceMutex;
    std::string m_pendingEnhanceNodeId;
    std::string m_pendingEnhanceText;
    std::string m_pendingEnhanceEmotion;
    bool m_hasPendingEnhancement = false;

    // Callbacks
    ConversationEndCallback m_endCallback;
    Core::GameEventLog* m_gameEventLog = nullptr;
    AI::TTSService* m_tts = nullptr;
    LinePlayer m_linePlay;
    LineStopper m_lineStop;
    LineActive m_lineActive;
    int m_lineHandle = -1;
    // Cinematic trees (DialogueCinematic): the current line's auto-advance clock.
    float m_autoTimer = 0.0f;
    float m_autoTarget = -1.0f;   ///< > 0: advance when the clock reaches it (set once the line is free to end)
    bool m_cinematicFramed = false;
    /// The auto-advance decision for the current node, once per frame.
    void updateCinematic(float dt);
    EventSink m_eventSink;
    void emitEvent(const std::string& type, const nlohmann::json& data);   // log + sink
    ActionExecutor m_actionExecutor;
    VariableResolver m_variableResolver;
    SkillBonusResolver m_skillBonusResolver;
    ItemCount m_itemCount;
    ItemConsume m_itemConsume;
    Core::DiceSystem m_checkDice;   ///< d20 for dialogue skill checks
};

} // namespace UI
} // namespace Phyxel
