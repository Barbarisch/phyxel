#pragma once
// docs/TreeSystemPlan.md §3.4 (phase 3): the ONE persistent growth counter G (years), saved in world_meta "flora_growth".
// A plant's effective time T = G + tOffset (its record's, 0 if none); every time-based quantity (age, decay,
// generations) is computed from T. The recipe's flora.growth.mode decides only what moves G:
//   frozen   (default) -- only an explicit advance (API / Python)
//   clock    -- yearsPerDay x each NEW day: the DayNightCycle day counter counts only above the highest day seen (a
//               persisted high-water mark), so winding time back and replaying it never counts twice; a jump counts at
//               most maxDaysPerStep days (bigger jumps are clamped and reported)
//   scripted -- only advance() (game code, Python, the API)
// At the same G every mode shows the same world, so switching mode never re-stamps. Pure: no engine dependencies.

#include <cstdint>
#include <string>

namespace Phyxel::Core::VoxFound {

struct FloraGrowthParams {
    std::string mode = "frozen";   // frozen | clock | scripted
    double yearsPerDay = 1.0;      // clock mode: years of G per new day (>= 0)
    int maxDaysPerStep = 3650;     // clock mode: the most days one observation may count (>= 1)
};

class FloraGrowthClock {
public:
    /// What an observation / advance did: G before and after, days counted, days dropped by the jump clamp.
    struct Step { double gBefore = 0, gAfter = 0; long long daysCounted = 0, daysClamped = 0; bool changed = false; };

    void setParams(const FloraGrowthParams& p);   // clamps yearsPerDay >= 0, maxDaysPerStep >= 1 (reasons at the clamp)
    const FloraGrowthParams& params() const { return m_params; }

    /// The host's DayNightCycle day number, once per frame. Moves G only in clock mode, only above the high-water mark.
    /// The first observation in a world with no mark sets the mark (counts nothing). The FIRST observation of a session
    /// (after fromJson) that is below the saved mark re-baselines the mark there (counts nothing): the DayNightCycle's day
    /// is not saved and restarts at 1 (audit 3 #10 -- decision: a new session continues the clock from its own day 1).
    Step observeDay(long long dayNumber);
    /// An explicit advance (API / Python / game code), any mode. Clamped to [0, kMaxAdvanceYears].
    Step advance(double years);
    static constexpr double kMaxAdvanceYears = 10000.0;

    double G() const { return m_g; }
    uint64_t tick() const { return m_tick; }   // bumps on every change of G (§3.4 ticks)
    bool hasDayMark() const { return m_hasMark; }
    long long dayMark() const { return m_lastDay; }

    /// world_meta "flora_growth": {"G", "lastDay" (absent before the first observation), "tick"}.
    std::string toJson() const;
    /// False (and unchanged) on malformed text.
    bool fromJson(const std::string& text);

private:
    FloraGrowthParams m_params;
    double m_g = 0;
    long long m_lastDay = 0;
    bool m_hasMark = false;
    bool m_sessionObserved = false;   // set by the first observeDay after construction / fromJson
    uint64_t m_tick = 0;
};

}  // namespace Phyxel::Core::VoxFound
