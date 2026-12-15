#pragma once
// docs/TreeSystemPlan.md phase 1b, §2.4-2.7: the species table (resources/tree_growth.json) and the PURE functions of
// the plant model that need no skeleton -- size vs age, lifespan, life state, decay stage, generations.
//
// Every state is a pure function of (species, seed, record, effective time T) -- there is no stored timer (§2.7).

#include <cstdint>
#include <map>
#include <string>

#include <glm/glm.hpp>
#include <vector>

namespace Phyxel::Core::VoxFound {

enum class GrowthForm : uint8_t { Tree, Palm, Shrub, Herb, Fungus, Succulent, Aquatic };
const char* growthFormName(GrowthForm f);

/// One species from resources/tree_growth.json (values in metres / years / centimetres as named).
struct FloraSpecies {
    std::string id, botanical, forgePreset, subform;
    GrowthForm form = GrowthForm::Tree;
    // height curve: Chapman-Richards (hmax, k, p) or piecewise-linear knots; or a mature size held from matureAge
    enum class Curve : uint8_t { ChapmanRichards, Piecewise, MatureSize } curve = Curve::ChapmanRichards;
    double hmax = 0, k = 0, p = 1;
    std::vector<std::pair<double, double>> knots;   // piecewise (age, m)
    double maxHeightM = 0;                          // cap for extrapolation (0 = none)
    double matureSizeM = 0, matureAgeYr = 1;        // MatureSize curve
    // trunk diameter: a DBH curve (cm) or the ratio of an anchor
    bool dbhCurve = false;
    double dhmax = 0, dk = 0, dp = 1;
    double dbhPerHeight = 0;                        // cm per m, from an anchor (used when !dbhCurve)
    double constantDiameterM = 0;                   // palms, cacti: no secondary growth
    // look (forge proportions)
    double reachOverHeight = 0.45, crownBaseMature = 0.34, crownBaseYoung = 0.0, crownBaseMatureAt = 0.6;
    double forgeHeightOverParam = 1.15;            // measured H / forge height parameter, per preset (phase 1b)
    // life
    double maxLifespanYr = 100, jitterLo = 0.6, jitterHi = 1.0;
    double snagLargeYr = 30, snagMediumYr = 15;    // years for half the snags to fall (decay duration)
    std::vector<double> decaySplit{0.02, 0.05, 0.15, 0.3, 0.5, 0.7, 1.0};
    double notchKillFraction = 0.5;
    double trunkStylization = 1.0;                  // s (§2.2), set at the phase-1b owner stop
    bool stylizationSet = false;                    // false: tree_growth.json leaves s unset -> autoTrunkStylization
    std::vector<double> forgeHeightParams;          // the look templates' forge height parameters
    bool resprouts = false;
    double fruitingAgeYr = -1;
    double crownReachAtMaxM = 0;
    // water (aquatic)
    double depthMinM = 0, depthMaxM = 0;
    std::string flow;                               // "still" | "still_or_slow" | "any" | ""
    double maxDistanceToWaterM = 0;                 // §3.11 riparian band (willow, alder): 0 = no water relation
    // §3.12 glow (ART-DIRECTION): a species property. maxLights 0 = the species does not glow.
    struct Glow { glm::vec3 color{1.0f}; double strength = 0; std::string part; int maxLights = 0; } glow;
    // form-specific grounded sizes
    std::map<std::string, double> extra;            // e.g. arm_onset_height_m, pad_length_m, cap_diameter_m
    int tableVersion = 0;                           // resources/tree_growth.json "version" (keys the skeleton cache)
    uint64_t tableHash = 0;                         // FNV-1a of the table text: two snapshots never share cached plants
};

class FloraSpeciesTable {
public:
    /// Loads resources/tree_growth.json. False + `err` on a missing/malformed file.
    bool load(const std::string& path, std::string* err = nullptr);
    /// The same, from the JSON text (a world recipe's species snapshot, §3.8).
    bool loadText(const std::string& jsonText, std::string* err = nullptr);
    const std::string& text() const { return m_text; }   // the JSON it was loaded from
    const FloraSpecies* find(const std::string& id) const;
    const std::vector<FloraSpecies>& all() const { return m_species; }
    double marginM() const { return m_margin; }
    int version() const { return m_version; }
    uint64_t contentHash() const { return m_hash; }
    static const FloraSpeciesTable& global();   // resources/tree_growth.json, loaded once (empty on failure)
private:
    bool loadTextUnguarded(const std::string& jsonText, std::string* err);
    std::vector<FloraSpecies> m_species;
    std::string m_text;
    double m_margin = 24;
    int m_version = 0;
    uint64_t m_hash = 0;
};

// ---------------------------------------------------------------------------------------------- size vs age
double heightAt(const FloraSpecies& s, double ageYr);
/// Trunk diameter above the flare (m), grounded (before the stylization factor s).
double trunkDiameterGroundedAt(const FloraSpecies& s, double ageYr);
/// Stylized trunk radius R(a) = s x R_grounded(a) (m).
double trunkRadiusAt(const FloraSpecies& s, double ageYr);
double crownBaseAt(const FloraSpecies& s, double ageYr);    // m above ground
double crownRadiusAt(const FloraSpecies& s, double ageYr);  // m from the stem
/// docs/TreeSystemPlan.md 4.13 (decision 2026-12-07): the age a plant is DRAWN at -- the latest age <= ageYr at which
/// its envelope (height, crown radius, trunk radius, crown base) last crossed a whole voxel (1/8 m). A growth tick that
/// moves no envelope by a voxel draws the same plant (the model cache hits; the re-stamp's diff is empty for it). A
/// pure function of (species, age): chunks stay invisible.
double floraDrawnAge(const FloraSpecies& s, double ageYr);
/// The age at which the plant reaches `frac` of its maximum height (inverse of heightAt; bisection).
double ageAtHeightFraction(const FloraSpecies& s, double frac);

// ---------------------------------------------------------------------------------------------- stages (§2.4)
/// Growth stage boundaries: ages at 5 %, 10 %, ... 95 % of maximum height, then maxLifespan (20 stages).
std::vector<double> stageAges(const FloraSpecies& s);
/// Growth stage of an age: 1-based index of the latest boundary at or before it (a seedling younger than the first
/// boundary shows stage 1); 1..20.
int growthStage(const FloraSpecies& s, double ageYr);

// ---------------------------------------------------------------------------------------------- life (§2.5, §2.7)
uint64_t floraHash(uint64_t a, uint64_t b);
double floraHash01(uint64_t a, uint64_t b);
/// An individual's lifespan: maxLifespan x a hashed factor in [jitterLo, jitterHi].
double lifespanOf(const FloraSpecies& s, uint64_t seed);
/// Decay duration (years from death to gone): the snag half-fall time (large if the trunk is >= 50 cm, else medium)
/// for woody forms; herbs, aquatics and fungi wilt and go (ART-DIRECTION: 0.25 yr, fungi 0.02 yr).
double decayDurationOf(const FloraSpecies& s, double deathAgeYr);
/// Decay stage at `yearsDead` (0 = not dead yet... callers pass >= 0): 1..7, 8 = gone.
int decayStageAt(const FloraSpecies& s, double deathAgeYr, double yearsDead);

enum class LifeState : uint8_t { Alive, Stunted, Dead, Gone, Unborn };   // Unborn: T before the plant's birth
const char* lifeStateName(LifeState s);

/// The per-plant inputs of the life functions (a subset of the §3.3 record; defaults = an implicit plan plant).
struct PlantClock {
    uint64_t cellSeed = 0;      // hash(planting cell, world seed) -- the generation k seed is hash(cellSeed, k)
    double age0 = 0;            // age at g0
    double g0 = 0;              // effective time at which age = age0
    double rate = 1;            // years of age per year of T
    bool killed = false;        // explicit kill (record): dead at tDeath
    double tDeath = 0;
    bool stunted = false;       // growth stops at stuntAge
    double stuntAge = 0;
    bool regrowth = true;       // recipe flora.regrowth (creation-time)
    bool noRegrow = false;      // record (structure lots)
};

struct PlantLife {
    int generation = 0;
    uint64_t seed = 0;          // this generation's seed
    LifeState state = LifeState::Alive;
    double age = 0;             // shape age (frozen at the death age once dead)
    double deathAge = 0;        // valid when dead / gone
    int decayStage = 0;         // 0 alive, 1..7 decaying, 8 gone
    int stage = 1;              // growth stage of `age`
    double bornT = 0;           // effective time this generation was born
    double lifespan = 0;        // this generation's individual lifespan (years of age)
};

/// The life of the plant in a cell at effective time T (§3.4: T = G + tOffset). Generation 0 is born at
/// g0 - age0 / rate; each later generation is born when the previous one is gone (if regrowth and not noRegrow).
/// Pure: the generation present at any T is computed without history (tested equal to stepping).
PlantLife plantLifeAt(const FloraSpecies& s, const PlantClock& c, double T);

}  // namespace Phyxel::Core::VoxFound
