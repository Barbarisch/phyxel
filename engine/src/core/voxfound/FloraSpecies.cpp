// docs/TreeSystemPlan.md phase 1b: species table + the pure size / life functions (see FloraSpecies.h).
#include "core/voxfound/FloraSpecies.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <regex>

#include <nlohmann/json.hpp>

namespace Phyxel::Core::VoxFound {

using json = nlohmann::json;

const char* growthFormName(GrowthForm f) {
    switch (f) {
        case GrowthForm::Tree: return "tree";
        case GrowthForm::Palm: return "palm";
        case GrowthForm::Shrub: return "shrub";
        case GrowthForm::Herb: return "herb";
        case GrowthForm::Fungus: return "fungus";
        case GrowthForm::Succulent: return "succulent";
        case GrowthForm::Aquatic: return "aquatic";
    }
    return "?";
}

const char* lifeStateName(LifeState s) {
    switch (s) {
        case LifeState::Alive: return "alive";
        case LifeState::Stunted: return "stunted";
        case LifeState::Dead: return "dead";
        case LifeState::Gone: return "gone";
        case LifeState::Unborn: return "unborn";
    }
    return "?";
}

namespace {

// Negative control shared with FloraModel: PHYXEL_FLORAMODEL_STUB=1 breaks the pure functions too (heights 0, every
// plant alive at age 0, an empty table), so every FloraModel test must fail under it.
bool modelStub() {
    static const bool s = [] {
        const char* e = std::getenv("PHYXEL_FLORAMODEL_STUB");
        return e && e[0] == '1';
    }();
    return s;
}

double val(const json& o, const char* key, double def) {
    if (!o.contains(key)) return def;
    const json& v = o[key];
    if (v.is_number()) return v.get<double>();
    if (v.is_object() && v.contains("value") && v["value"].is_number()) return v["value"].get<double>();
    return def;
}

double cr(double t, double a, double k, double p) {
    if (t <= 0) return 0.0;
    return a * std::pow(1.0 - std::exp(-k * t), p);
}

GrowthForm formOf(const std::string& f) {
    if (f == "palm") return GrowthForm::Palm;
    if (f == "shrub") return GrowthForm::Shrub;
    if (f == "herb") return GrowthForm::Herb;
    if (f == "fungus") return GrowthForm::Fungus;
    if (f == "succulent") return GrowthForm::Succulent;
    if (f == "aquatic") return GrowthForm::Aquatic;
    return GrowthForm::Tree;
}

bool woody(GrowthForm f) {
    return f == GrowthForm::Tree || f == GrowthForm::Palm || f == GrowthForm::Shrub || f == GrowthForm::Succulent;
}

}  // namespace

bool FloraSpeciesTable::load(const std::string& path, std::string* err) {
    if (modelStub()) return false;
    std::ifstream f(path);
    if (!f) {
        if (err) *err = "cannot open " + path;
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(f)), {});
    return loadText(text, err);
}

bool FloraSpeciesTable::loadText(const std::string& text, std::string* err) {
    try {
        return loadTextUnguarded(text, err);
    } catch (const std::exception& e) {   // a well-formed JSON that is not a species table (wrong types, a string...)
        if (err) *err = std::string("not a species table: ") + e.what();
        m_species.clear();
        return false;
    }
}

bool FloraSpeciesTable::loadTextUnguarded(const std::string& text, std::string* err) {
    if (modelStub()) return false;
    json d;
    try {
        d = json::parse(text);
        m_text = text;
    } catch (const std::exception& e) {
        if (err) *err = std::string("parse error: ") + e.what();
        return false;
    }
    m_species.clear();
    m_version = d.value("version", 0);
    m_hash = 1469598103934665603ull;
    for (unsigned char c : text) { m_hash ^= c; m_hash *= 1099511628211ull; }
    m_margin = val(d, "margin_m", 24.0);
    const json& sp = d["species"];
    // oak's cm-per-m ratio: the donor for species with no DBH data (owner-accepted proposal, phase 0)
    double donorRatio = 0;
    for (const auto& [id, o] : sp.items()) {
        FloraSpecies s;
        s.id = id;
        s.form = formOf(o.value("form", "tree"));
        s.botanical = o.value("botanical", "");
        s.subform = o.value("subform", "");
        if (o.contains("forge_preset") && o["forge_preset"].is_string()) s.forgePreset = o["forge_preset"];
        const json& h = o["height"];
        const std::string model = h.value("model", "");
        s.maxHeightM = val(o, "max_height_m", 0.0);
        if (model == "chapman_richards" || model == "chapman_richards_borrowed") {
            s.curve = FloraSpecies::Curve::ChapmanRichards;
            s.hmax = h.value("hmax", 0.0);
            s.k = h.value("k", 0.0);
            s.p = h.value("p", 1.0);
        } else if (model == "piecewise_linear") {
            s.curve = FloraSpecies::Curve::Piecewise;
            for (const auto& pt : h["points"]) s.knots.emplace_back(pt[0].get<double>(), pt[1].get<double>());
            std::sort(s.knots.begin(), s.knots.end());
            s.hmax = s.maxHeightM > 0 ? s.maxHeightM : s.knots.back().second;
        } else {
            s.curve = FloraSpecies::Curve::MatureSize;
            s.matureSizeM = h.contains("mature") ? val(h, "mature", 0.0) : s.maxHeightM;
            if (s.matureSizeM <= 0) s.matureSizeM = s.maxHeightM;
            s.hmax = s.matureSizeM;
        }
        s.matureAgeYr = val(o, "mature_age_yr", -1.0);
        if (o.contains("dbh") && o["dbh"].value("model", "") == "chapman_richards") {
            s.dbhCurve = true;
            s.dhmax = o["dbh"]["hmax"];
            s.dk = o["dbh"]["k"];
            s.dp = o["dbh"]["p"];
        }
        for (const char* key : {"trunk_diameter_m", "stem_diameter_m", "diameter_m"})
            if (o.contains(key)) s.constantDiameterM = val(o, key, 0.0);
        if (o.contains("look")) {
            s.reachOverHeight = val(o["look"], "reach_over_height", s.reachOverHeight);
            s.crownBaseMature = val(o["look"], "crown_base_over_height_mature", s.crownBaseMature);
            if (o["look"].contains("forge_height_over_param"))
                s.forgeHeightOverParam = val(o["look"], "forge_height_over_param", s.forgeHeightOverParam);
        }
        if (o.contains("crown_base")) {
            s.crownBaseYoung = val(o["crown_base"], "young", 0.0);
            s.crownBaseMatureAt = val(o["crown_base"], "mature_at_fraction_of_hmax", 0.6);
        }
        s.maxLifespanYr = val(o, "max_lifespan_yr", 100.0);
        if (o.contains("lifespan_jitter") && o["lifespan_jitter"]["value"].is_array()) {
            s.jitterLo = o["lifespan_jitter"]["value"][0];
            s.jitterHi = o["lifespan_jitter"]["value"][1];
        }
        for (const char* key : {"snag_half_fall_yr", "snag_max_fallen_yr"})
            if (o.contains(key) && o[key]["value"].is_object()) {
                const json& v = o[key]["value"];
                if (v.contains("large") && v["large"].is_number()) s.snagLargeYr = v["large"];
                if (v.contains("medium") && v["medium"].is_number()) s.snagMediumYr = v["medium"];
            }
        if (o.contains("decay_stage_split") && o["decay_stage_split"]["value"].is_array())
            s.decaySplit = o["decay_stage_split"]["value"].get<std::vector<double>>();
        s.notchKillFraction = val(o, "notch_kill_fraction", 0.5);
        s.trunkStylization = val(o, "trunk_stylization_s", 1.0);
        s.stylizationSet = o.contains("trunk_stylization_s") && o["trunk_stylization_s"]["value"].is_number();
        if (o.contains("look") && o["look"].contains("forge_height_params"))
            for (const auto& v : o["look"]["forge_height_params"]["value"]) s.forgeHeightParams.push_back(v.get<double>());
        s.resprouts = o.contains("resprouts");
        s.fruitingAgeYr = val(o, "fruiting_age_yr", -1.0);
        s.crownReachAtMaxM = val(o, "crown_reach_at_max_m", 0.0);
        s.depthMinM = val(o, "depth_min_m", 0.0);
        s.depthMaxM = val(o, "depth_max_m", 0.0);
        s.maxDistanceToWaterM = val(o, "max_distance_to_water_m", 0.0);
        if (o.contains("glow") && o["glow"].is_object()) {   // §3.12 (phase 2d.3)
            const json& g = o["glow"];
            s.glow.strength = val(g, "strength", 0.0);
            s.glow.maxLights = int(val(g, "max_lights", 0.0));
            const json* c = g.contains("color") ? &g["color"] : nullptr;
            if (c && c->is_object() && c->contains("value")) c = &(*c)["value"];
            if (c && c->is_array() && c->size() == 3 && (*c)[0].is_number() && (*c)[1].is_number() && (*c)[2].is_number())
                s.glow.color = glm::vec3((*c)[0].get<float>(), (*c)[1].get<float>(), (*c)[2].get<float>());
            const json* pt = g.contains("part") ? &g["part"] : nullptr;
            if (pt && pt->is_object() && pt->contains("value")) pt = &(*pt)["value"];
            if (pt && pt->is_string()) s.glow.part = pt->get<std::string>();
            if (s.glow.strength <= 0 || s.glow.maxLights < 0) s.glow.maxLights = 0;
        }
        if (o.contains("flow") && o["flow"]["value"].is_string()) s.flow = o["flow"]["value"];
        for (const auto& [k, v] : o.items()) {
            const double x = val(o, k.c_str(), std::nan(""));
            if (!std::isnan(x)) s.extra[k] = x;
        }
        // DBH from an anchor: cm per metre of height at the anchor's age (or at the maximum height)
        if (!s.dbhCurve && o.contains("dbh_anchor_cm")) {
            const json& a = o["dbh_anchor_cm"];
            const double dcm = a.value("value", 0.0);
            double ageA = -1;
            std::smatch m;
            const std::string note = a.value("note", "");
            if (std::regex_search(note, m, std::regex("at age ([0-9.]+)"))) ageA = std::stod(m[1]);
            const double hA = ageA > 0 ? heightAt(s, ageA) : (s.maxHeightM > 0 ? s.maxHeightM : s.hmax);
            if (hA > 0) s.dbhPerHeight = dcm / hA;
        }
        s.tableVersion = m_version;
        s.tableHash = m_hash;
        if (id == "oak") donorRatio = s.dbhPerHeight;
        m_species.push_back(std::move(s));
    }
    for (auto& s : m_species)
        if (!s.dbhCurve && s.dbhPerHeight <= 0 && s.constantDiameterM <= 0) s.dbhPerHeight = donorRatio;
    std::sort(m_species.begin(), m_species.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return !m_species.empty();
}

const FloraSpecies* FloraSpeciesTable::find(const std::string& id) const {
    auto it = std::lower_bound(m_species.begin(), m_species.end(), id,
                               [](const FloraSpecies& s, const std::string& k) { return s.id < k; });
    return (it != m_species.end() && it->id == id) ? &*it : nullptr;
}

const FloraSpeciesTable& FloraSpeciesTable::global() {
    static const FloraSpeciesTable t = [] {
        FloraSpeciesTable x;
        x.load("resources/tree_growth.json");
        return x;
    }();
    return t;
}

// ------------------------------------------------------------------------------------------------ size vs age
double heightAt(const FloraSpecies& s, double a) {
    if (a <= 0 || modelStub()) return 0.0;
    switch (s.curve) {
        case FloraSpecies::Curve::ChapmanRichards: return cr(a, s.hmax, s.k, s.p);
        case FloraSpecies::Curve::Piecewise: {
            double pa = 0, ph = 0;
            for (const auto& [ka, kh] : s.knots) {
                if (a <= ka) return ph + (kh - ph) * (a - pa) / (ka - pa);
                pa = ka; ph = kh;
            }
            // past the last knot: the last segment's slope, clamped to the maximum height
            const size_t n = s.knots.size();
            double slope = 0;
            if (n >= 2) slope = (s.knots[n - 1].second - s.knots[n - 2].second) / (s.knots[n - 1].first - s.knots[n - 2].first);
            const double h = ph + slope * (a - pa);
            return s.maxHeightM > 0 ? std::min(h, s.maxHeightM) : h;
        }
        case FloraSpecies::Curve::MatureSize: {
            const double ma = s.matureAgeYr > 0 ? s.matureAgeYr : std::max(1e-3, 0.25 * s.maxLifespanYr);
            return s.matureSizeM * std::min(1.0, a / ma);
        }
    }
    return 0.0;
}

double trunkDiameterGroundedAt(const FloraSpecies& s, double a) {
    if (s.constantDiameterM > 0) return s.constantDiameterM;   // no secondary growth
    if (s.dbhCurve) return cr(a, s.dhmax, s.dk, s.dp) / 100.0;
    return heightAt(s, a) * s.dbhPerHeight / 100.0;
}

double trunkRadiusAt(const FloraSpecies& s, double a) {
    return 0.5 * s.trunkStylization * trunkDiameterGroundedAt(s, a);
}

double crownBaseAt(const FloraSpecies& s, double a) {
    const double h = heightAt(s, a);
    const double hm = s.hmax > 0 ? s.hmax : 1.0;
    const double t = std::min(1.0, (h / hm) / std::max(1e-6, s.crownBaseMatureAt));
    return h * (s.crownBaseYoung + (s.crownBaseMature - s.crownBaseYoung) * t);
}

double crownRadiusAt(const FloraSpecies& s, double a) { return heightAt(s, a) * s.reachOverHeight; }

double ageAtHeightFraction(const FloraSpecies& s, double frac) {
    const double target = frac * s.hmax;
    double lo = 0, hi = s.maxLifespanYr;
    if (heightAt(s, hi) < target) return hi;
    for (int i = 0; i < 80; ++i) {
        const double mid = 0.5 * (lo + hi);
        if (heightAt(s, mid) < target) lo = mid; else hi = mid;
    }
    return hi;
}

std::vector<double> stageAges(const FloraSpecies& s) {
    std::vector<double> v;
    for (int i = 1; i <= 19; ++i) v.push_back(std::min(ageAtHeightFraction(s, 0.05 * i), s.maxLifespanYr));
    v.push_back(s.maxLifespanYr);
    // strictly increasing (a curve that saturates early would repeat ages)
    for (size_t i = 1; i < v.size(); ++i) v[i] = std::max(v[i], v[i - 1] + 1e-6);
    return v;
}

int growthStage(const FloraSpecies& s, double a) {
    const auto ages = stageAges(s);
    int st = 1;
    for (size_t i = 0; i < ages.size(); ++i)
        if (a >= ages[i]) st = int(i) + 1;
    return st;
}

// ------------------------------------------------------------------------------------------------ life
uint64_t floraHash(uint64_t a, uint64_t b) {
    uint64_t z = a * 0x9E3779B97F4A7C15ull + b + 0x632BE59BD9B4E019ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
double floraHash01(uint64_t a, uint64_t b) { return double(floraHash(a, b) >> 11) * (1.0 / 9007199254740992.0); }

double lifespanOf(const FloraSpecies& s, uint64_t seed) {
    return s.maxLifespanYr * (s.jitterLo + (s.jitterHi - s.jitterLo) * floraHash01(seed, 0x11FEu));
}

double decayDurationOf(const FloraSpecies& s, double deathAge) {
    if (s.form == GrowthForm::Fungus) return 0.02;                  // ART-DIRECTION: a mushroom rots in about a week
    if (!woody(s.form)) return 0.25;                                // ART-DIRECTION: herbs / aquatics wilt in a season
    const double dbhCm = trunkDiameterGroundedAt(s, deathAge) * 100.0;
    return dbhCm >= 50.0 ? s.snagLargeYr : s.snagMediumYr;          // DecAID large vs medium (phase 0)
}

int decayStageAt(const FloraSpecies& s, double deathAge, double yearsDead) {
    if (yearsDead < 0) return 0;
    const double d = decayDurationOf(s, deathAge);
    if (!woody(s.form)) return yearsDead < d ? 1 : 8;               // wilt, then gone
    const double f = yearsDead / d;
    for (size_t i = 0; i < s.decaySplit.size(); ++i)
        if (f < s.decaySplit[i]) return int(i) + 1;
    return 8;
}

namespace {
// Generations >= 1 draw their LIFESPAN from hash(cell, 1 + (k - 1) mod kLifePeriod), so their spans repeat with period
// kLifePeriod and whole cycles can be skipped in closed form (a fungus regrows ~23 times a year; T reaches 1e6 years).
// Each generation's SHAPE seed is still hash(cell, k) -- the repetition is in lifespans only, and invisible.
constexpr int kLifePeriod = 64;
uint64_t lifeSeedOf(uint64_t cellSeed, int64_t k) {
    return k == 0 ? floraHash(cellSeed, 0) : floraHash(cellSeed, uint64_t(1 + (k - 1) % kLifePeriod));
}
}  // namespace

PlantLife plantLifeAt(const FloraSpecies& s, const PlantClock& c, double T) {
    PlantLife out;
    if (modelStub()) return out;
    if (c.rate <= 0) {   // pinned: the age never moves, so it never dies of age (decision: a pin freezes the plant)
        out.seed = floraHash(c.cellSeed, 0);
        out.age = std::clamp(c.age0, 0.0, s.maxLifespanYr);
        out.bornT = -1e300;
        if (c.killed && T >= c.tDeath) {
            out.state = LifeState::Dead;
            out.deathAge = out.age;
            out.decayStage = decayStageAt(s, out.deathAge, T - c.tDeath);
            if (out.decayStage >= 8) out.state = LifeState::Gone;
        } else if (c.stunted) {
            out.state = LifeState::Stunted;
            out.age = std::min(out.age, c.stuntAge);
        }
        out.stage = growthStage(s, out.age);
        return out;
    }
    const double born0 = c.g0 - c.age0 / c.rate;
    if (T < born0) {   // the plant's clock starts later (placed plants: g0 = T at placement)
        out.state = LifeState::Unborn;
        out.bornT = born0;
        out.seed = floraHash(c.cellSeed, 0);
        return out;
    }
    const bool canRegrow = c.regrowth && !c.noRegrow;
    // span of an UNDISTURBED generation k >= 1 (no kill, no stunt): lifespan / rate + decay
    auto naturalSpan = [&](int64_t k) {
        const double life = lifespanOf(s, lifeSeedOf(c.cellSeed, k));
        return life / c.rate + decayDurationOf(s, life);
    };
    double born = born0;
    int64_t k = 0;
    double cycle = -1;   // the fixed length of kLifePeriod undisturbed generations (computed once, lazily)
    for (int guard = 0; guard < 100000000; ++guard) {
        const uint64_t lseed = lifeSeedOf(c.cellSeed, k);
        const double life = lifespanOf(s, lseed);
        double deathT = born + life / c.rate;
        bool killedHere = false;
        if (c.killed && c.tDeath >= born && c.tDeath < deathT) { deathT = c.tDeath; killedHere = true; }
        double deathAge = (deathT - born) * c.rate;
        if (c.stunted && k == 0) deathAge = std::min(deathAge, std::max(c.stuntAge, 0.0));
        const double goneT = deathT + decayDurationOf(s, deathAge);
        if (T < goneT || !canRegrow) {
            out.generation = int(std::min<int64_t>(k, INT32_MAX));
            out.seed = floraHash(c.cellSeed, uint64_t(k));
            out.bornT = born;
            out.lifespan = life;
            if (T < deathT) {
                double age = (T - born) * c.rate;
                out.state = LifeState::Alive;
                if (c.stunted && k == 0) {
                    age = std::min(age, c.stuntAge);
                    out.state = LifeState::Stunted;
                }
                out.age = std::max(0.0, age);
            } else {
                out.deathAge = deathAge;
                out.age = deathAge;
                out.decayStage = decayStageAt(s, deathAge, T - deathT);
                out.state = out.decayStage >= 8 ? LifeState::Gone : LifeState::Dead;
            }
            out.stage = growthStage(s, out.age);
            return out;
        }
        born = goneT;
        ++k;
        // closed-form skip: from generation k >= 1, if no kill falls ahead, whole lifespan cycles of kLifePeriod
        // generations have one fixed length
        if (k >= 1 && (k - 1) % kLifePeriod == 0) {
            // skip only whole cycles that end before T AND before a kill still ahead (the kill's generation must be
            // walked); exact to rounding
            const double limit = (c.killed && c.tDeath >= born) ? std::min(T, c.tDeath) : T;
            if (cycle < 0) {
                cycle = 0;
                for (int64_t j = 0; j < kLifePeriod; ++j) cycle += naturalSpan(k + j);
            }
            if (cycle > 0 && limit - born > cycle) {
                const double n = std::floor((limit - born) / cycle);
                born += n * cycle;
                k += int64_t(n) * kLifePeriod;
            }
        }
    }
    out.state = LifeState::Gone;
    out.decayStage = 8;
    return out;
}

double floraDrawnAge(const FloraSpecies& s, double ageYr) {
    if (!(ageYr > 0)) return ageYr;
    double drawn = 0;
    using Metric = double (*)(const FloraSpecies&, double);
    for (Metric f : {&heightAt, &crownRadiusAt, &trunkRadiusAt, &crownBaseAt}) {
        const double q = std::floor(f(s, ageYr) * 8.0);   // the whole-voxel value now
        if (std::floor(f(s, 0.0) * 8.0) >= q) continue;   // never crossed since age 0: no constraint
        double lo = 0.0, hi = ageYr;                      // floor(f(lo)) < q <= floor(f(hi))
        for (int it = 0; it < 64; ++it) {
            const double mid = 0.5 * (lo + hi);
            if (std::floor(f(s, mid) * 8.0) >= q) hi = mid;
            else lo = mid;
        }
        drawn = std::max(drawn, hi);   // the latest crossing of any envelope measure
    }
    return std::min(drawn, ageYr);
}

}  // namespace Phyxel::Core::VoxFound
