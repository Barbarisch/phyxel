#pragma once

#include <string>
#include <cstdint>
#include <queue>
#include <mutex>
#include <vector>
#include <functional>
#include <atomic>
#include <memory>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

using json = nlohmann::json;

enum class APIRequestLifecycle : uint8_t {
    Pending,
    Executing,
    Completed,
    Expired
};

/// Shared by the HTTP waiter and game-loop consumer so a timed-out request can
/// never be claimed and executed later.  Commands without a lifecycle are
/// fire-and-forget/async and retain their existing behavior.
struct APIRequestState {
    std::atomic<APIRequestLifecycle> lifecycle{APIRequestLifecycle::Pending};

    bool tryBeginExecution() {
        auto expected = APIRequestLifecycle::Pending;
        return lifecycle.compare_exchange_strong(
            expected, APIRequestLifecycle::Executing,
            std::memory_order_acq_rel, std::memory_order_acquire);
    }

    bool expireIfPending() {
        auto expected = APIRequestLifecycle::Pending;
        return lifecycle.compare_exchange_strong(
            expected, APIRequestLifecycle::Expired,
            std::memory_order_acq_rel, std::memory_order_acquire);
    }

    bool isExpired() const {
        return lifecycle.load(std::memory_order_acquire) == APIRequestLifecycle::Expired;
    }

    void markCompleted() {
        lifecycle.store(APIRequestLifecycle::Completed, std::memory_order_release);
    }
};

// ============================================================================
// APICommand
//
// A generic command from the HTTP API server to the game loop.
// The game loop processes these once per frame.
//
// Unlike AICommand (which is NPC-specific), APICommand represents
// any engine operation an external agent might request:
//   - Spawning entities
//   - Placing/removing voxels
//   - Querying world state
//   - Modifying entity properties
//   - Running Python scripts
//   - Controlling the camera
//
// The handler returns a JSON response that gets sent back to the HTTP caller.
// ============================================================================

struct APICommand {
    std::string action;         // e.g., "spawn_entity", "place_voxel", "query_state"
    json params;                // Action-specific parameters
    uint64_t requestId = 0;     // Unique request ID for response correlation

    /// Present for synchronous HTTP requests. The consumer must claim the
    /// command before dispatch; expiry wins if the caller's wait elapsed first.
    std::shared_ptr<APIRequestState> requestState;

    bool tryBeginExecution() const {
        return !requestState || requestState->tryBeginExecution();
    }

    bool isExpired() const {
        return requestState && requestState->isExpired();
    }

    /// Promise-like callback: the game loop calls this with the result.
    /// The HTTP handler blocks waiting for this to be called.
    std::function<void(json response)> onComplete;
};

// ============================================================================
// APICommandQueue
//
// Thread-safe queue that decouples the HTTP API server (background thread)
// from the game loop (main thread).
//
// Pattern:
//   1. HTTP handler receives request, creates APICommand with a
//      std::promise-based onComplete callback
//   2. HTTP handler pushes command and waits on the future
//   3. Game loop calls processCommands() once per frame
//   4. processCommands() executes the handler and calls onComplete
//   5. HTTP handler receives the response and returns it to the caller
// ============================================================================

class APICommandQueue {
public:
    APICommandQueue() = default;
    ~APICommandQueue() = default;

    // Non-copyable
    APICommandQueue(const APICommandQueue&) = delete;
    APICommandQueue& operator=(const APICommandQueue&) = delete;

    /// Push a command (thread-safe, called from HTTP server thread).
    void push(APICommand cmd);

    /// Drain all pending commands into the output vector (called from game loop).
    /// Returns the number of commands drained.
    size_t drainCommands(std::vector<APICommand>& out);

    /// Check if there are pending commands.
    bool hasPending() const;

    /// Get approximate queue depth.
    size_t approximateSize() const;

    /// Game-loop heartbeat, readable from any thread (feedback 2026-12-29 skytest: "ready" while game-loop calls
    /// expired). msSinceLastDrain: how long since the loop last took commands (-1 = never); lastDrainGapMs: the
    /// interval between the last two drains (a multi-second gap means queued calls wait that long).
    int64_t msSinceLastDrain() const;
    int64_t lastDrainGapMs() const { return m_lastGapMs.load(); }
    /// ms since the loop last went kStallMs or more between drains (-1 = never). A recent stall means calls may expire
    /// again: readiness waits kStallQuietMs after one.
    int64_t msSinceLastStall() const;
    /// Calls through the loop are being serviced now: it drained within kStallMs and has not stalled recently.
    bool responsive() const;
    static constexpr int64_t kStallMs = 3000, kStallQuietMs = 10000;

private:
    std::atomic<int64_t> m_lastDrainMs{-1};
    std::atomic<int64_t> m_lastStallMs{-1};
    std::atomic<int64_t> m_lastGapMs{0};
    mutable std::mutex m_mutex;
    std::queue<APICommand> m_queue;
};

} // namespace Core
} // namespace Phyxel
