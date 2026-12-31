#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <optional>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace UI {

/// A single choice the player can make during dialogue.
struct DialogueChoice {
    std::string text;          ///< Display text shown to player
    std::string targetNodeId;  ///< Node to jump to when selected
    /// Optional condition — if set and returns false, choice is hidden.
    std::function<bool()> condition;
    /// Optional declarative condition on a story variable (serialized):
    ///   {"variable":"greta_trust","equals":true}   — also: not_equals / gte /
    ///   lte / "exists":true|false. Evaluated by DialogueSystem through the
    ///   host-wired variable resolver; fails CLOSED (choice hidden) when the
    ///   variable is missing. Empty/null = no condition.
    nlohmann::json conditionJson;
    /// Optional D&D check gate (serialized; see Core::DialogueSkillCheck::fromJson):
    ///   {"skill":"Persuasion","dc":15}            — 1d20 + skill bonus vs DC
    ///   {"type":"AbilityCheck","ability":"INT","dc":12}
    ///   {"type":"ReputationGate","factionId":"guild","minimumTier":"Friendly"}
    /// The choice text is shown with the check's label ("[Persuasion DC 15] …");
    /// on selection the DialogueSystem rolls through the host-wired bonus resolver
    /// and jumps to targetNodeId on a pass or failNodeId on a fail (ends the
    /// conversation when failNodeId is empty). Empty/null = plain choice.
    nlohmann::json skillCheckJson;
    std::string failNodeId;   ///< where a FAILED check leads ("" = end conversation)
    /// Optional item cost (serialized "cost"; feedback 2026-12-18 EndarSpire2): the choice is offered only while
    /// the player holds the count, and picking it consumes them atomically.
    ///   {"item":"medpac","count":2}                                       fixed
    ///   {"item":"spike","dc":20,"skill_variable":"computer_use","divisor":4,"minimum":1[,"maximum":8]}
    ///   {"item":"spike","dc":20,"skill":"Investigation","divisor":4,"minimum":1}   (the player's sheet bonus)
    /// count = clamp(ceil((dc - skill) / divisor), minimum, maximum). Choice text tokens: {cost} {have} {item}.
    /// "show_unaffordable": true keeps it listed (picking it is refused); default hides it.
    nlohmann::json costJson;
};

/// A single node in a dialogue tree — one "page" of conversation.
struct DialogueNode {
    std::string id;
    std::string speaker;       ///< Name shown above the text (e.g. "Guard")
    std::string text;          ///< The dialogue text content
    std::string emotion;       ///< Optional emotion tag (e.g. "happy", "angry")
    /// Optional recorded line ("voices/guide_001.wav", resolved like play_sound: the project's sounds first).
    /// Plays when the node is entered and is cut when the conversation advances or ends; a node with audio is
    /// never TTS-spoken or AI-rephrased (the recording is the line). Needs a line player on the DialogueSystem.
    std::string audio;
    /// Cinematic trees (DialogueTree::cinematic): seconds this line stays up when it has no recorded audio
    /// (<= 0: a reading time from the text). "autoAdvance": false makes this one line wait for the player.
    float duration = -1.0f;
    int autoAdvance = -1;      ///< -1 inherit the tree's, 0 wait for input, 1 advance on its own
    /// Who the camera frames for this line when the tree frames speakers ("" = the speaker, then the NPC).
    std::string frame;
    std::vector<DialogueChoice> choices;  ///< Player choices (empty = linear advance)
    std::string nextNodeId;    ///< Next node if no choices (empty = end of conversation)
    /// Optional declarative actions executed when this node is ENTERED, e.g.
    ///   [{"type":"set_story_variable","name":"greta_secret","value":true},
    ///    {"type":"complete_objective","id":"obj_greta"}]
    /// Routed through the host's action executor (same action set as trigger
    /// "then" entries: set_story_variable / complete_objective / fail_objective /
    /// transition_scene / quit_game). Empty/null = no actions.
    nlohmann::json actions;
};

/// A complete dialogue tree loaded from JSON or constructed programmatically.
/// A tree played as a cutscene ("cinematic": true or {...} on the tree): each linear line advances on its own -
/// `holdSeconds` after its recorded audio ends, or after a reading time when it has none - and, with
/// `frameSpeaker`, the camera frames each line's speaker and is released when the conversation ends. Choice
/// nodes still wait for the player; Enter still skips ahead.
struct DialogueCinematic {
    bool on = false;
    bool frameSpeaker = false;
    float holdSeconds = 0.4f;      ///< after a recorded line ends
    float secondsPerChar = 0.055f; ///< reading time for a line without audio
    float minSeconds = 1.5f;
    float frameDistance = 2.2f;    ///< metres in front of the speaker
    float frameHeight = 1.55f;     ///< eye height looked at, metres above the feet
    float frameSide = 0.6f;        ///< metres to the speaker's right (over-the-shoulder offset)

    static DialogueCinematic fromJson(const nlohmann::json& v) {
        DialogueCinematic c;
        if (v.is_boolean()) { c.on = v.get<bool>(); return c; }
        if (!v.is_object()) return c;
        c.on = v.value("enabled", true);
        c.frameSpeaker = v.value("frameSpeaker", false);
        c.holdSeconds = v.value("holdSeconds", c.holdSeconds);
        c.secondsPerChar = v.value("secondsPerChar", c.secondsPerChar);
        c.minSeconds = v.value("minSeconds", c.minSeconds);
        c.frameDistance = v.value("frameDistance", c.frameDistance);
        c.frameHeight = v.value("frameHeight", c.frameHeight);
        c.frameSide = v.value("frameSide", c.frameSide);
        return c;
    }
    nlohmann::json toJson() const {
        return {{"enabled", on}, {"frameSpeaker", frameSpeaker}, {"holdSeconds", holdSeconds},
                {"secondsPerChar", secondsPerChar}, {"minSeconds", minSeconds}, {"frameDistance", frameDistance},
                {"frameHeight", frameHeight}, {"frameSide", frameSide}};
    }
};

struct DialogueTree {
    std::string id;            ///< Unique tree identifier
    std::string startNodeId;   ///< First node to display
    DialogueCinematic cinematic;
    /// "advanceAfterAudio": true (feedback EndarSpire2 2026-12-31): outside a cinematic tree, a voiced linear line
    /// (a node with `audio` and no choices) advances on its own `cinematic.holdSeconds` after its clip ends; a clip
    /// that fails to play falls back to the node's `duration`, else a reading time. Choice nodes wait for the
    /// player; a node's "autoAdvance": false opts it out, "autoAdvance": true opts any line in.
    bool advanceAfterAudio = false;
    std::unordered_map<std::string, DialogueNode> nodes;

    /// Does this line advance on its own (cinematic trees, voiced lines with advanceAfterAudio, opted-in nodes)?
    bool advancesOnItsOwn(const DialogueNode& node) const {
        if (!node.choices.empty() || node.autoAdvance == 0) return false;
        if (cinematic.on || node.autoAdvance == 1) return true;
        return advanceAfterAudio && !node.audio.empty();
    }

    /// Get a node by ID. Returns nullptr if not found.
    const DialogueNode* getNode(const std::string& nodeId) const {
        auto it = nodes.find(nodeId);
        return (it != nodes.end()) ? &it->second : nullptr;
    }

    /// Check whether this tree has a specific node.
    bool hasNode(const std::string& nodeId) const {
        return nodes.count(nodeId) > 0;
    }

    /// Deserialize from JSON.
    static DialogueTree fromJson(const nlohmann::json& j) {
        DialogueTree tree;
        tree.id = j.value("id", "");
        tree.startNodeId = j.value("startNodeId", "");
        if (j.contains("cinematic")) tree.cinematic = DialogueCinematic::fromJson(j["cinematic"]);
        tree.advanceAfterAudio = j.value("advanceAfterAudio", false);

        if (j.contains("nodes") && j["nodes"].is_array()) {
            for (const auto& nodeJson : j["nodes"]) {
                DialogueNode node;
                node.id = nodeJson.value("id", "");
                node.speaker = nodeJson.value("speaker", "");
                node.text = nodeJson.value("text", "");
                node.emotion = nodeJson.value("emotion", "");
                node.audio = nodeJson.value("audio", "");
                node.duration = nodeJson.value("duration", -1.0f);
                if (nodeJson.contains("autoAdvance") && nodeJson["autoAdvance"].is_boolean())
                    node.autoAdvance = nodeJson["autoAdvance"].get<bool>() ? 1 : 0;
                node.frame = nodeJson.value("frame", "");
                node.nextNodeId = nodeJson.value("nextNodeId", "");
                if (nodeJson.contains("actions") && nodeJson["actions"].is_array()) {
                    node.actions = nodeJson["actions"];
                }

                if (nodeJson.contains("choices") && nodeJson["choices"].is_array()) {
                    for (const auto& choiceJson : nodeJson["choices"]) {
                        DialogueChoice choice;
                        choice.text = choiceJson.value("text", "");
                        // Accept both "targetNodeId" and "nextNodeId" for choice targets
                        choice.targetNodeId = choiceJson.value("targetNodeId", "");
                        if (choice.targetNodeId.empty()) {
                            choice.targetNodeId = choiceJson.value("nextNodeId", "");
                        }
                        // std::function condition is not serializable — set
                        // programmatically. The declarative form IS serialized:
                        if (choiceJson.contains("condition") && choiceJson["condition"].is_object()) {
                            choice.conditionJson = choiceJson["condition"];
                        }
                        if (choiceJson.contains("skillCheck") && choiceJson["skillCheck"].is_object()) {
                            choice.skillCheckJson = choiceJson["skillCheck"];
                            choice.failNodeId = choiceJson.value("failNodeId", "");
                            if (choice.failNodeId.empty())
                                choice.failNodeId = choice.skillCheckJson.value("failNodeId", "");
                        }
                        if (choiceJson.contains("cost") && choiceJson["cost"].is_object())
                            choice.costJson = choiceJson["cost"];
                        node.choices.push_back(std::move(choice));
                    }
                }
                tree.nodes[node.id] = std::move(node);
            }
        }
        return tree;
    }

    /// Serialize to JSON.
    nlohmann::json toJson() const {
        nlohmann::json j;
        j["id"] = id;
        j["startNodeId"] = startNodeId;
        if (cinematic.on) j["cinematic"] = cinematic.toJson();
        if (advanceAfterAudio) j["advanceAfterAudio"] = true;
        nlohmann::json nodesArr = nlohmann::json::array();
        for (const auto& [nodeId, node] : nodes) {
            nlohmann::json nodeJson;
            nodeJson["id"] = node.id;
            nodeJson["speaker"] = node.speaker;
            nodeJson["text"] = node.text;
            nodeJson["emotion"] = node.emotion;
            if (!node.audio.empty()) nodeJson["audio"] = node.audio;
            if (node.duration > 0.0f) nodeJson["duration"] = node.duration;
            if (node.autoAdvance >= 0) nodeJson["autoAdvance"] = node.autoAdvance == 1;
            if (!node.frame.empty()) nodeJson["frame"] = node.frame;
            nodeJson["nextNodeId"] = node.nextNodeId;
            if (node.actions.is_array() && !node.actions.empty()) {
                nodeJson["actions"] = node.actions;
            }
            nlohmann::json choicesArr = nlohmann::json::array();
            for (const auto& choice : node.choices) {
                nlohmann::json cj = {{"text", choice.text}, {"targetNodeId", choice.targetNodeId}};
                if (choice.skillCheckJson.is_object()) {   // round-trip (they were dropped on save)
                    cj["skillCheck"] = choice.skillCheckJson;
                    if (!choice.failNodeId.empty()) cj["failNodeId"] = choice.failNodeId;
                }
                if (choice.costJson.is_object()) cj["cost"] = choice.costJson;
                if (choice.conditionJson.is_object() && !choice.conditionJson.empty()) {
                    cj["condition"] = choice.conditionJson;
                }
                choicesArr.push_back(std::move(cj));
            }
            nodeJson["choices"] = choicesArr;
            nodesArr.push_back(nodeJson);
        }
        j["nodes"] = nodesArr;
        return j;
    }
};

/// Interface for providing dialogue trees to NPCs.
/// Concrete implementations can load from JSON or generate dynamically via AI.
class DialogueProvider {
public:
    virtual ~DialogueProvider() = default;
    /// Get the dialogue tree to use for the current context.
    virtual const DialogueTree* getDialogueTree() const = 0;
    /// Returns true if this provider uses AI-driven dialogue instead of a static tree.
    virtual bool isAIMode() const { return false; }
};

/// Simple provider that holds a single loaded tree.
class StaticDialogueProvider : public DialogueProvider {
public:
    explicit StaticDialogueProvider(DialogueTree tree) : m_tree(std::move(tree)) {}
    const DialogueTree* getDialogueTree() const override { return &m_tree; }
    void setTree(DialogueTree tree) { m_tree = std::move(tree); }
private:
    DialogueTree m_tree;
};

/// AI-driven dialogue provider. Signals that the NPC uses AI conversation
/// instead of a static tree. The actual AI communication is handled by
/// AIController via the DialogueSystem's AI conversation mode.
class AIDialogueProvider : public DialogueProvider {
public:
    explicit AIDialogueProvider(const std::string& entityId,
                                 const std::string& npcName = "",
                                 std::unique_ptr<DialogueTree> tree = nullptr)
        : m_entityId(entityId), m_npcName(npcName), m_tree(std::move(tree)) {}

    const DialogueTree* getDialogueTree() const override { return m_tree.get(); }
    bool isAIMode() const override { return true; }

    const std::string& getEntityId() const { return m_entityId; }
    const std::string& getNpcName() const { return m_npcName; }

    void setTree(std::unique_ptr<DialogueTree> tree) { m_tree = std::move(tree); }
private:
    std::string m_entityId;
    std::string m_npcName;
    std::unique_ptr<DialogueTree> m_tree;
};

/// Load a dialogue tree from a JSON file on disk.
/// Returns std::nullopt on failure (file not found or parse error).
std::optional<DialogueTree> loadDialogueFile(const std::string& filePath);

/// List all .json dialogue files in a directory.
std::vector<std::string> listDialogueFiles(const std::string& dirPath);

} // namespace UI
} // namespace Phyxel
