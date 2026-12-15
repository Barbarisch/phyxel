// docs/TreeSystemPlan.md §3.4 (phase 3) -- see FloraGrowth.h.
#include "core/voxfound/FloraGrowth.h"

#include <algorithm>
#include <cmath>

#include <nlohmann/json.hpp>

namespace Phyxel::Core::VoxFound {

void FloraGrowthClock::setParams(const FloraGrowthParams& p) {
    m_params = p;
    // a negative rate would make plants younger than their damage (§4 clamps)
    if (!(m_params.yearsPerDay >= 0.0)) m_params.yearsPerDay = 0.0;
    // a step must count at least one day, or the clock could never move (§4 clamps)
    if (m_params.maxDaysPerStep < 1) m_params.maxDaysPerStep = 1;
}

FloraGrowthClock::Step FloraGrowthClock::observeDay(long long dayNumber) {
    Step s{m_g, m_g};
    if (!m_hasMark) {   // the first observation in a world: the mark, nothing counted
        m_hasMark = true;
        m_lastDay = dayNumber;
        m_sessionObserved = true;
        return s;
    }
    const bool first = !m_sessionObserved;
    m_sessionObserved = true;
    if (first && dayNumber < m_lastDay) {   // a new session whose day restarted below the saved mark: re-baseline
        m_lastDay = dayNumber;
        return s;
    }
    if (dayNumber <= m_lastDay) return s;   // wound back or replayed: the high-water mark never counts twice
    const long long days = dayNumber - m_lastDay;
    m_lastDay = dayNumber;                  // the mark always moves: days dropped by the clamp are gone, not owed
    if (m_params.mode != "clock") return s; // frozen / scripted: days never move G (the mark still tracks them)
    s.daysCounted = std::min<long long>(days, m_params.maxDaysPerStep);
    s.daysClamped = days - s.daysCounted;
    const double add = m_params.yearsPerDay * double(s.daysCounted);
    if (add > 0) {
        m_g += add;
        ++m_tick;
        s.changed = true;
    }
    s.gAfter = m_g;
    return s;
}

FloraGrowthClock::Step FloraGrowthClock::advance(double years) {
    Step s{m_g, m_g};
    // [0, kMaxAdvanceYears]: negative would make plants younger than their damage; more changes nothing (ages clamp)
    const double y = std::clamp(std::isfinite(years) ? years : 0.0, 0.0, kMaxAdvanceYears);
    if (y <= 0) return s;
    m_g += y;
    ++m_tick;
    s.gAfter = m_g;
    s.changed = true;
    return s;
}

std::string FloraGrowthClock::toJson() const {
    nlohmann::json j = {{"G", m_g}, {"tick", m_tick}};
    if (m_hasMark) j["lastDay"] = m_lastDay;
    return j.dump();
}

bool FloraGrowthClock::fromJson(const std::string& text) {
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("G") || !j["G"].is_number()) return false;
    if (j.contains("lastDay") && !j["lastDay"].is_number_integer()) return false;
    if (j.contains("tick") && !j["tick"].is_number_unsigned() && !j["tick"].is_number_integer()) return false;
    const double g = j["G"].get<double>();
    if (!std::isfinite(g) || g < 0) return false;
    m_g = g;
    m_hasMark = j.contains("lastDay");
    m_lastDay = m_hasMark ? j["lastDay"].get<long long>() : 0;
    m_tick = j.value("tick", uint64_t(0));
    m_sessionObserved = false;   // the next observation is a new session's first
    return true;
}

}  // namespace Phyxel::Core::VoxFound
