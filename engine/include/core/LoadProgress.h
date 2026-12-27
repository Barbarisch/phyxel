#pragma once
// Load progress of a game definition (feedback 2026-12-26 skytest): a large authored world keeps the game loop busy
// for minutes, so the HTTP thread's /api/status (which never waits on the loop) reports what the load is doing.
// Written by GameDefinitionLoader on the main thread, read by the API thread: everything behind one mutex.
#include <chrono>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>

namespace Phyxel::Core {

class LoadProgress {
public:
    static LoadProgress& instance() {
        static LoadProgress p;
        return p;
    }
    /// A load starts: `name` = the definition's name.
    void begin(const std::string& name) {
        std::lock_guard<std::mutex> l(m_mutex);
        m_active = true;
        m_name = name;
        m_phase = "start";
        m_item.clear();
        m_done = m_total = 0;
        m_start = m_phaseStart = m_itemStart = std::chrono::steady_clock::now();
    }
    /// The load moves to a phase (e.g. "structures", "npcs"); total = items in it (0 = not counted).
    void phase(const std::string& phase, size_t total = 0) {
        std::lock_guard<std::mutex> l(m_mutex);
        m_phase = phase;
        m_total = total;
        m_done = 0;
        m_item.clear();
        m_phaseStart = m_itemStart = std::chrono::steady_clock::now();
    }
    /// The phase starts item `item` (done = items finished before it).
    void item(const std::string& item, size_t done) {
        std::lock_guard<std::mutex> l(m_mutex);
        m_item = item;
        m_done = done;
        m_itemStart = std::chrono::steady_clock::now();
    }
    bool active() const {
        std::lock_guard<std::mutex> l(m_mutex);
        return m_active;
    }
    void end() {
        std::lock_guard<std::mutex> l(m_mutex);
        m_active = false;
        m_lastMs = msSince(m_start);
        m_lastName = m_name;
    }
    /// {"active", "definition", "phase", "done", "total", "item", "item_ms", "phase_ms", "elapsed_ms"}; when idle, the
    /// last load's name and duration.
    nlohmann::json json() const {
        std::lock_guard<std::mutex> l(m_mutex);
        if (!m_active) {
            nlohmann::json j = {{"active", false}};
            if (!m_lastName.empty()) j["last"] = {{"definition", m_lastName}, {"elapsed_ms", m_lastMs}};
            return j;
        }
        return {{"active", true},        {"definition", m_name},        {"phase", m_phase},
                {"done", m_done},        {"total", m_total},            {"item", m_item},
                {"item_ms", msSince(m_itemStart)}, {"phase_ms", msSince(m_phaseStart)},
                {"elapsed_ms", msSince(m_start)}};
    }

private:
    static double msSince(std::chrono::steady_clock::time_point t) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    }
    mutable std::mutex m_mutex;
    bool m_active = false;
    std::string m_name, m_phase, m_item, m_lastName;
    size_t m_done = 0, m_total = 0;
    double m_lastMs = 0.0;
    std::chrono::steady_clock::time_point m_start, m_phaseStart, m_itemStart;
};

}  // namespace Phyxel::Core
