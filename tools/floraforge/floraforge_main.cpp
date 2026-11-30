// phyxel_floraforge -- the flora generator's command line (docs/TreeSystemPlan.md §4, phase 1a).
// Writes a grid-8 `.voxel` template plus JSON stats from the ENGINE's generator (core/voxfound/FloraForge), so the
// tools and the engine share one algorithm. tools/tree_forge.py becomes a thin wrapper around it (phase 6).
//
//   phyxel_floraforge --preset oak --height 13 --seed 11 [--tier hero] [--leaf-res N] [--attractors N]
//                     [--canopy-r M] [--leaf-density F] [--leaf-mat NAME] [--out file.voxel] [--stats file.json]
//                     [--time N]          (generate N times, cold, and report per-run milliseconds)
//   phyxel_floraforge --batch tools/forge_library.json --outdir DIR [--seeds K]   (K seeds per entry: seed, seed+1..)
//   phyxel_floraforge --species oak --age 80 [--seed S] [--decay K] [--leaf-res N] [--depth M] [--out F] [--time N]
//                     the AGE-AWARE model (core/voxfound/FloraModel, phase 1b), species from resources/tree_growth.json
//   phyxel_floraforge --report-s       the trunk stylization factor s per species (phase-1b owner stop)
#include "core/voxfound/FloraForge.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

using namespace Phyxel::Core::VoxFound;
using json = nlohmann::json;

namespace {

json statsJson(const ForgeRequest& r, const ForgedPlant& p, double ms) {
    const ForgeStats s = forgeStats(p);
    size_t unreached = 0;
    const bool conn = forgeConnected(p, &unreached);
    return json{{"preset", r.preset}, {"height_param", r.height}, {"seed", r.seed}, {"tier", r.tier},
                {"leaf_res", r.leafRes}, {"H", s.heightM}, {"reach", s.reachM}, {"leaf_base", s.leafBaseM},
                {"cells", s.cells}, {"wood", s.woodCells}, {"leaf", s.leafCells}, {"nodes", s.nodes},
                {"stranded_removed", p.strandedRemoved}, {"connected", conn}, {"unreached", unreached},
                {"ms", ms}};
}

ForgeRequest fromEntry(const json& e) {
    ForgeRequest r;
    r.preset = e.value("preset", "oak");
    r.height = e.value("height", 15.0);
    r.seed = e.value("seed", 0);
    r.tier = e.value("tier", "forest");
    if (e.contains("leaf_res")) r.leafRes = e["leaf_res"].get<int>();
    if (e.contains("attractors")) r.attractors = e["attractors"].get<int>();
    if (e.contains("canopy_r")) r.canopyR = e["canopy_r"].get<double>();
    if (e.contains("leaf_density")) r.leafDensity = e["leaf_density"].get<double>();
    if (e.contains("leaf_mat")) r.leafMat = e["leaf_mat"].get<std::string>();
    return r;
}

double timedForge(const ForgeRequest& r, ForgedPlant& out, std::string& why) {
    const auto t0 = std::chrono::steady_clock::now();
    out = forgePlant(r, &why);
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

int main(int argc, char** argv) {
    ForgeRequest r;
    std::string out, stats, batch, outdir;
    int timeN = 0, seeds = 1, decay = 0;
    std::string species;
    double age = -1, depth = 1.0;
    bool reportS = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { std::cerr << "missing value for " << a << "\n"; std::exit(2); }
            return argv[++i];
        };
        if (a == "--preset") r.preset = next();
        else if (a == "--height") r.height = std::atof(next().c_str());
        else if (a == "--seed") r.seed = std::atoi(next().c_str());
        else if (a == "--tier") r.tier = next();
        else if (a == "--leaf-res") r.leafRes = std::atoi(next().c_str());
        else if (a == "--attractors") r.attractors = std::atoi(next().c_str());
        else if (a == "--canopy-r") r.canopyR = std::atof(next().c_str());
        else if (a == "--leaf-density") r.leafDensity = std::atof(next().c_str());
        else if (a == "--leaf-mat") r.leafMat = next();
        else if (a == "--out") out = next();
        else if (a == "--stats") stats = next();
        else if (a == "--time") timeN = std::atoi(next().c_str());
        else if (a == "--batch") batch = next();
        else if (a == "--outdir") outdir = next();
        else if (a == "--seeds") seeds = std::atoi(next().c_str());
        else if (a == "--species") species = next();
        else if (a == "--age") age = std::atof(next().c_str());
        else if (a == "--decay") decay = std::atoi(next().c_str());
        else if (a == "--depth") depth = std::atof(next().c_str());
        else if (a == "--report-s") reportS = true;
        else if (a == "--help" || a == "-h") {
            std::cout << "phyxel_floraforge --preset P --height H --seed S [--tier T] [--out F.voxel] [--stats F.json]"
                         " [--time N] | --batch manifest.json [--outdir D] [--seeds K]\n";
            return 0;
        } else {
            std::cerr << "unknown argument " << a << "\n";
            return 2;
        }
    }

    if (reportS || !species.empty()) {
        FloraSpeciesTable table;
        std::string err;
        if (!table.load("resources/tree_growth.json", &err)) { std::cerr << err << "\n"; return 1; }
        if (reportS) {
            json all = json::array();
            for (const auto& s : table.all()) {
                if (s.forgePreset.empty()) continue;
                all.push_back({{"species", s.id}, {"preset", s.forgePreset}, {"s", autoTrunkStylization(s)},
                               {"s_set_in_json", s.stylizationSet},
                               {"trunk_d_at_template_m", 2 * 0.5 * autoTrunkStylization(s) *
                                    trunkDiameterGroundedAt(s, ageAtHeightFraction(s, std::min(0.999,
                                        (s.forgeHeightParams.empty() ? 15.0 : s.forgeHeightParams.back()) *
                                        s.forgeHeightOverParam / s.hmax)))},
                               {"trunk_d_grounded_at_max_m", trunkDiameterGroundedAt(s, s.maxLifespanYr)},
                               {"trunk_d_at_max_m", autoTrunkStylization(s) * trunkDiameterGroundedAt(s, s.maxLifespanYr)}});
            }
            std::cout << all.dump(1) << "\n";
            return 0;
        }
        const FloraSpecies* s = table.find(species);
        if (!s) { std::cerr << "unknown species " << species << "\n"; return 1; }
        PlantRequest pr;
        pr.species = s;
        pr.seed = uint64_t(r.seed);
        pr.age = age < 0 ? 0.5 * s->maxLifespanYr : age;
        pr.decayStage = decay;
        pr.waterDepthM = depth;
        pr.leafRes = r.leafRes;
        const auto t0 = std::chrono::steady_clock::now();
        ForgedPlant p = floraPlant(pr);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        json runs = json::array();
        for (int k = 0; k < timeN; ++k) {   // cold: the skeleton is regrown each run (uncached)
            const auto t1 = std::chrono::steady_clock::now();
            PlantRequest q = pr;
            q.seed = pr.seed + 1000 + k;
            ForgedPlant pp = floraPlant(q);
            runs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count());
        }
        const ForgeStats st = forgeStats(p);
        const PlantShape sh = plantShapeAt(*s, pr.seed, pr.age);
        size_t unreached = 0;
        const std::string outVoxel = out;
        json res = {{"species", s->id}, {"form", growthFormName(s->form)}, {"age", pr.age}, {"decay", decay},
                    {"seed", r.seed}, {"stage", sh.stage}, {"H_model", sh.heightM}, {"H_voxels", st.heightM},
                    {"crown_radius_model", sh.crownRadiusM}, {"reach_voxels", st.reachM},
                    {"trunk_d_model", sh.trunkDiameterM}, {"cells", st.cells}, {"wood", st.woodCells},
                    {"leaf", st.leafCells}, {"connected", forgeConnected(p, &unreached)}, {"ms_first", ms},
                    {"runs_ms_cold", runs}};
        if (!outVoxel.empty()) {
            std::ofstream vf(outVoxel, std::ios::binary);
            vf << forgeToVoxelText(p, {"# generator:    phyxel_floraforge --species " + s->id + " --age " +
                                           std::to_string(pr.age) + " --seed " + std::to_string(r.seed) + " --decay " +
                                           std::to_string(decay) + " (core/voxfound/FloraModel, phase 1b)"});
        }
        std::cout << res.dump() << "\n";
        return p.cells || decay >= 8 ? 0 : 1;
    }

    if (!batch.empty()) {
        std::ifstream f(batch);
        if (!f) { std::cerr << "cannot open " << batch << "\n"; return 1; }
        json lib = json::parse(f);
        json all = json::array();
        for (const auto& e : lib) {
            for (int k = 0; k < seeds; ++k) {
                ForgeRequest q = fromEntry(e);
                q.seed += k;
                ForgedPlant p;
                std::string why;
                const double ms = timedForge(q, p, why);
                if (!why.empty()) { std::cerr << e.value("name", "?") << ": " << why << "\n"; return 1; }
                json s = statsJson(q, p, ms);
                s["name"] = e.value("name", "");
                all.push_back(s);
                if (!outdir.empty() && k == 0) {
                    std::ofstream vf(outdir + "/" + e.value("name", "plant") + ".voxel", std::ios::binary);
                    vf << forgeToVoxelText(p, {"# generator:    phyxel_floraforge (core/voxfound/FloraForge, phase 1a)"});
                }
            }
        }
        std::cout << all.dump(1) << "\n";
        return 0;
    }

    ForgedPlant p;
    std::string why;
    double ms = timedForge(r, p, why);
    if (!why.empty()) { std::cerr << why << "\n"; return 1; }
    json s = statsJson(r, p, ms);
    if (timeN > 0) {
        json runs = json::array();
        for (int k = 0; k < timeN; ++k) {
            ForgedPlant q;
            runs.push_back(timedForge(r, q, why));
        }
        s["runs_ms"] = runs;
    }
    if (!out.empty()) {
        std::ofstream vf(out, std::ios::binary);
        vf << forgeToVoxelText(p, {"# generator:    phyxel_floraforge --preset " + r.preset + " --height " +
                                       std::to_string(r.height) + " --seed " + std::to_string(r.seed) + " --tier " +
                                       r.tier});
    }
    if (!stats.empty()) {
        std::ofstream sf(stats);
        sf << s.dump(1) << "\n";
    }
    std::cout << s.dump() << "\n";
    return p.cells ? 0 : 1;
}
