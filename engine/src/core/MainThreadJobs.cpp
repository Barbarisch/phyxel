#include "core/MainThreadJobs.h"

#include <algorithm>

#include "utils/Logger.h"

namespace Phyxel {
namespace Core {

MainThreadJobs::Job* MainThreadJobs::find(Id id) {
    for (auto& j : m_jobs)
        if (j.id == id) return &j;
    return nullptr;
}

MainThreadJobs::Id MainThreadJobs::start(const std::string& type, const std::string& label) {
    std::lock_guard<std::mutex> lock(m_mutex);
    // trim completed history so the vector stays small
    size_t completed = 0;
    for (const auto& j : m_jobs) completed += j.complete ? 1 : 0;
    if (completed > kMaxHistory)
        m_jobs.erase(std::remove_if(m_jobs.begin(), m_jobs.end(),
                                    [](const Job& j) { return j.complete; }),
                     m_jobs.end());
    Job j;
    j.id = m_nextId++;
    j.type = type;
    j.label = label;
    m_jobs.push_back(std::move(j));
    LOG_INFO_FMT("MainThreadJobs", "job " << m_jobs.back().id << " started: " << label);
    return m_jobs.back().id;
}

void MainThreadJobs::addUnit(Id id, const std::string& phase, std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (Job* j = find(id); j && !j->sealed && !j->cancelled) {
        if (j->units.empty() && j->done == j->total) j->phase = phase;  // next visible phase
        j->units.push_back({phase, std::move(fn)});
        ++j->total;
    }
}

void MainThreadJobs::seal(Id id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (Job* j = find(id)) {
        j->sealed = true;
        if (j->units.empty()) j->complete = true;   // nothing queued: done immediately
    }
}

void MainThreadJobs::mergeResult(Id id, const nlohmann::json& fields) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (Job* j = find(id))
        for (auto it = fields.begin(); it != fields.end(); ++it) j->result[it.key()] = it.value();
}

bool MainThreadJobs::cancel(Id id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (Job* j = find(id); j && !j->complete) {
        j->cancelled = true;
        j->units.clear();
        if (j->onCancel) m_pendingCancelHooks.push_back(std::move(j->onCancel));   // runs on tick()
        j->complete = true;
        j->phase = "cancelled";
        LOG_INFO_FMT("MainThreadJobs", "job " << id << " cancelled (" << j->done << "/"
                     << j->total << " units done)");
        return true;
    }
    return false;
}

void MainThreadJobs::setCancelHook(Id id, std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (Job* j = find(id)) j->onCancel = std::move(fn);
}

void MainThreadJobs::tick(int maxUnitsPerTick) {
    // M0: cancel hooks first, on this (main) thread, outside the mutex.
    std::vector<std::function<void()>> hooks;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        hooks.swap(m_pendingCancelHooks);
    }
    for (auto& h : hooks) if (h) h();
    for (int n = 0; n < maxUnitsPerTick; ++n) {
        Unit unit;
        Id runningId = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            Job* next = nullptr;
            for (auto& j : m_jobs)
                if (!j.complete && !j.units.empty()) { next = &j; break; }   // FIFO across jobs
            if (!next) return;
            unit = std::move(next->units.front());
            next->units.pop_front();
            next->phase = unit.phase;
            runningId = next->id;
        }
        // Run WITHOUT the lock: the unit may take seconds and the HTTP thread must be able
        // to read status meanwhile (that's the whole point of the progress surface).
        const auto unitT0 = std::chrono::steady_clock::now();
        if (unit.run) unit.run();
        const double unitMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - unitT0).count();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (Job* j = find(runningId)) {
                ++j->done;
                j->unitTimes.emplace_back(unit.phase, unitMs);   // M6-5
                if (j->sealed && j->units.empty()) {
                    j->complete = true;
                    j->phase = "complete";
                    LOG_INFO_FMT("MainThreadJobs", "job " << j->id << " complete: " << j->label
                                 << " (" << j->done << " units)");
                }
            }
        }
    }
}

void MainThreadJobs::tickBudget(double budgetMs) {
    const auto t0 = std::chrono::steady_clock::now();
    do {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            bool any = false;
            for (const auto& j : m_jobs) if (!j.complete && !j.units.empty()) { any = true; break; }
            if (!any && m_pendingCancelHooks.empty()) return;
        }
        tick(1);
    } while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < budgetMs);
}

bool MainThreadJobs::anyActive() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& j : m_jobs)
        if (!j.complete) return true;
    return false;
}

nlohmann::json MainThreadJobs::jobJson(const Job& j) const {
    // JobStatus-shaped (id/state/type/progress/message/elapsed_seconds) so the merged
    // /api/jobs listing and the MCP tools read both kinds uniformly.
    const double elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - j.started).count() / 1000.0;
    const double progress = j.total == 0 ? 0.0 : static_cast<double>(j.done) / j.total;
    nlohmann::json out = {
        {"id", j.id},
        {"state", j.cancelled ? "cancelled" : j.complete ? "complete" : "running"},
        {"type", j.type},
        {"progress", progress},
        {"message", j.phase.empty() ? j.label : j.phase},
        {"elapsed_seconds", elapsed},
        {"label", j.label},
        {"units_done", j.done},
        {"units_total", j.total},
        {"main_thread", true},
    };
    // M6-5: every unit's wall time, in run order; 33 ms is the plan's frame gate (docs/WorldForgeV2Plan.md M6)
    nlohmann::json times = nlohmann::json::array();
    int over = 0; size_t slow = 0;
    for (size_t i = 0; i < j.unitTimes.size(); ++i) {
        times.push_back(nlohmann::json::array({j.unitTimes[i].first, j.unitTimes[i].second}));
        if (j.unitTimes[i].second > 33.0) ++over;
        if (j.unitTimes[i].second > j.unitTimes[slow].second) slow = i;
    }
    out["unit_times"] = std::move(times);
    out["units_over_33ms"] = over;
    if (!j.unitTimes.empty()) out["slowest_unit"] = nlohmann::json::array({j.unitTimes[slow].first, j.unitTimes[slow].second});
    if (j.complete) out["result"] = j.result;
    return out;
}

nlohmann::json MainThreadJobs::listJson() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& j : m_jobs) arr.push_back(jobJson(j));
    return arr;
}

nlohmann::json MainThreadJobs::statusJson(Id id) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& j : m_jobs)
        if (j.id == id) return jobJson(j);
    return nlohmann::json();
}

} // namespace Core
} // namespace Phyxel
