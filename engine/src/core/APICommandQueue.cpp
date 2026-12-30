#include "core/APICommandQueue.h"
#include <chrono>

namespace Phyxel {
namespace Core {

void APICommandQueue::push(APICommand cmd) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_queue.push(std::move(cmd));
}

static int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t APICommandQueue::msSinceLastDrain() const {
    const int64_t last = m_lastDrainMs.load();
    return last < 0 ? -1 : steadyNowMs() - last;
}

int64_t APICommandQueue::msSinceLastStall() const {
    const int64_t s = m_lastStallMs.load();
    return s < 0 ? -1 : steadyNowMs() - s;
}

bool APICommandQueue::responsive() const {
    const int64_t since = msSinceLastDrain(), stall = msSinceLastStall();
    return since >= 0 && since < kStallMs && (stall < 0 || stall >= kStallQuietMs);
}

size_t APICommandQueue::drainCommands(std::vector<APICommand>& out) {
    const int64_t now = steadyNowMs(), prev = m_lastDrainMs.exchange(now);
    if (prev >= 0) {
        m_lastGapMs.store(now - prev);
        if (now - prev >= kStallMs) m_lastStallMs.store(now);
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t count = 0;
    while (!m_queue.empty()) {
        if (!m_queue.front().isExpired()) {
            out.push_back(std::move(m_queue.front()));
            ++count;
        }
        m_queue.pop();
    }
    return count;
}

bool APICommandQueue::hasPending() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_queue.empty();
}

size_t APICommandQueue::approximateSize() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_queue.size();
}

} // namespace Core
} // namespace Phyxel
