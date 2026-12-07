// docs/TreeSystemPlan.md phase 1a: the C++ port of tools/tree_forge.py (see FloraForge.h for the contract).
#include "core/voxfound/FloraForge.h"

#include <cstring>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <sstream>
#include <stdexcept>

#include "FloraForgeInternal.h"

namespace Phyxel::Core::VoxFound {

using namespace ForgeDetail;

namespace {

// ------------------------------------------------------------------ presets (tree_forge.PRESETS, verbatim)
struct Preset {
    std::map<std::string, double> num;      // numeric params (incl. *_mult, crown_y_frac, attractors_mult)
    std::map<std::string, std::string> str; // envelope, leaf_mat, log_mat
    int frondsMin = 0, frondsMax = 0;
    int rootCountMin = -1, rootCountMax = -1, rootLenMin = -1, rootLenMax = -1;
};

const std::map<std::string, Preset>& presets() {
    static const std::map<std::string, Preset> P = [] {
        std::map<std::string, Preset> m;
        auto add = [&](const char* name, std::map<std::string, double> n, std::map<std::string, std::string> s) {
            Preset p; p.num = std::move(n); p.str = std::move(s); m[name] = p; return &m[name];
        };
        add("oak", {{"up_tropism", 0.18}, {"jitter", 0.4}, {"crook", 0.32}}, {{"envelope", "dome"}});
        add("autumn", {{"up_tropism", 0.18}, {"jitter", 0.4}, {"crook", 0.32}},
            {{"envelope", "dome"}, {"leaf_mat", "LeafAutumn"}});
        add("birch", {{"up_tropism", 0.45}, {"jitter", 0.28}, {"crook", 0.18}, {"canopy_r_mult", 0.8}},
            {{"envelope", "dome"}, {"leaf_mat", "LeafBirch"}, {"log_mat", "LogBirch"}});
        add("jungle", {{"up_tropism", 0.3}, {"jitter", 0.35}, {"crook", 0.25}, {"crown_y_frac", 0.8},
                       {"canopy_h_mult", 0.75}, {"canopy_r_mult", 1.05}, {"root_flare", 2.0}},
            {{"envelope", "dome"}, {"leaf_mat", "LeafJungle"}, {"log_mat", "LogJungle"}});
        add("pine", {{"up_tropism", 0.62}, {"jitter", 0.15}, {"crook", 0.1}, {"canopy_r_mult", 0.62},
                     {"canopy_h_mult", 1.25}, {"leaf_r_mult", 0.8}},
            {{"envelope", "cone"}, {"leaf_mat", "LeafSpruce"}, {"log_mat", "LogPine"}});
        add("spruce", {{"up_tropism", 0.55}, {"jitter", 0.18}, {"crook", 0.12}, {"canopy_r_mult", 0.55},
                       {"canopy_h_mult", 1.35}, {"crown_y_frac", 0.58}, {"leaf_r_mult", 0.75}},
            {{"envelope", "cone"}, {"leaf_mat", "LeafSpruce"}, {"log_mat", "LogSpruce"}});
        add("fir", {{"up_tropism", 0.7}, {"jitter", 0.12}, {"crook", 0.08}, {"canopy_r_mult", 0.42},
                    {"canopy_h_mult", 1.5}, {"crown_y_frac", 0.55}, {"leaf_r_mult", 0.7}},
            {{"envelope", "cone"}, {"leaf_mat", "LeafSpruce"}, {"log_mat", "LogPine"}});
        add("acacia", {{"up_tropism", 0.45}, {"jitter", 0.3}, {"crook", 0.28}, {"crown_y_frac", 0.78},
                       {"canopy_h_mult", 0.6}, {"canopy_r_mult", 1.25}, {"leaf_below_r", 0.3}, {"leaf_density", 1.0}},
            {{"envelope", "umbrella"}});
        add("willow", {{"up_tropism", 0.08}, {"jitter", 0.3}, {"crook", 0.3}, {"crown_y_frac", 0.6},
                       {"canopy_r_mult", 0.9}, {"canopy_h_mult", 0.8}, {"leaf_density", 1.0}, {"leaf_below_r", 0.38}},
            {{"envelope", "weeping"}});
        Preset* palm = add("palm", {{"attractors_mult", 0.0}, {"crook", 0.18}, {"trunk_r", 0.55},
                                    {"crown_y_frac", 0.92}, {"canopy_h_mult", 0.4}, {"root_flare", 1.3}},
                           {{"envelope", "sphere"}, {"leaf_mat", ""}, {"log_mat", "LogPalm"}});
        palm->frondsMin = 7; palm->frondsMax = 11;
        add("dead", {{"up_tropism", 0.15}, {"jitter", 0.5}, {"crook", 0.5}, {"attractors_mult", 0.6}},
            {{"envelope", "dome"}, {"leaf_mat", ""}});
        Preset* bush = add("bush", {{"up_tropism", 0.12}, {"jitter", 0.4}, {"crook", 0.3}, {"crown_y_frac", 0.5},
                                    {"canopy_h_mult", 1.1}, {"canopy_r_mult", 1.15}, {"trunk_r", 0.3},
                                    {"root_flare", 1.15}, {"leaf_density", 1.0}, {"attractors_mult", 2.0}},
                           {{"envelope", "dome"}});
        bush->rootCountMin = 2; bush->rootCountMax = 4; bush->rootLenMin = 1; bush->rootLenMax = 2;
        add("redwood", {{"up_tropism", 0.6}, {"jitter", 0.15}, {"crook", 0.12}, {"canopy_r_mult", 0.7},
                        {"canopy_h_mult", 1.15}},
            {{"envelope", "column"}, {"log_mat", "LogRedwood"}});
        add("elder_oak", {{"up_tropism", 0.15}, {"jitter", 0.45}, {"crook", 0.4}},
            {{"envelope", "dome"}, {"log_mat", "LogRedwood"}});
        add("enchanted_oak", {{"up_tropism", 0.14}, {"jitter", 0.45}, {"crook", 0.45}},
            {{"envelope", "dome"}, {"log_mat", "enchanted_log"}});
        return m;
    }();
    return P;
}

bool setNum(ForgeParams& p, const std::string& k, double v) {
    if (k == "up_tropism") p.upTropism = v;
    else if (k == "jitter") p.jitter = v;
    else if (k == "crook") p.crook = v;
    else if (k == "trunk_r") p.trunkR = v;
    else if (k == "root_flare") p.rootFlare = v;
    else if (k == "leaf_below_r") p.leafBelowR = v;
    else if (k == "leaf_density") p.leafDensity = v;
    else return false;
    return true;
}

std::string fmtHeight(double h) {
    // Python f"{height}": an int prints without a decimal point (13), a float with repr (3.3)
    if (h == std::floor(h)) return std::to_string(int64_t(h));
    char b[32];
    std::snprintf(b, sizeof b, "%.15g", h);
    return b;
}

}  // namespace

std::vector<std::string> forgePresets() {
    std::vector<std::string> v;
    for (const auto& kv : presets()) v.push_back(kv.first);
    return v;
}

bool forgeParams(const ForgeRequest& r, ForgeParams& p, std::string* why) {
    auto it = presets().find(r.preset);
    if (it == presets().end()) {
        if (why) *why = "unknown preset '" + r.preset + "'";
        return false;
    }
    if (r.tier != "forest" && r.tier != "hero") {
        if (why) *why = "unknown tier '" + r.tier + "' (forest | hero)";
        return false;
    }
    const double h = r.height;
    // default_params(h)
    p = ForgeParams{};
    p.crownCenter = {0.0, h * 0.72, 0.0};
    p.canopyR = h * 0.45;
    p.canopyH = h * 0.38;
    p.attractors = int(h * 12);
    p.influence = h * 0.5;
    p.kill = std::max(0.8, h * 0.06);
    p.step = std::max(0.5, h * 0.04);
    p.trunkR = std::max(0.9, h * 0.075);
    p.leafR = std::max(0.6, h * 0.045);
    p.frondLen = std::max(3.0, h * 0.42);
    p.rootFlareH = std::max(2.0, h * 0.14);
    // preset
    const Preset& pr = it->second;
    for (const auto& [k, v] : pr.num) {
        if (k == "canopy_r_mult") p.canopyR *= v;
        else if (k == "canopy_h_mult") p.canopyH *= v;
        else if (k == "leaf_r_mult") p.leafR *= v;
        else if (k == "crown_y_frac") p.crownCenter = {0.0, h * v, 0.0};
        else if (k == "attractors_mult") p.attractors = int(p.attractors * v);
        else setNum(p, k, v);
    }
    for (const auto& [k, v] : pr.str) {
        if (k == "envelope") p.envelope = v;
        else if (k == "leaf_mat") p.leafMat = v;
        else if (k == "log_mat") p.logMat = v;
    }
    if (pr.frondsMax > 0) { p.fronds = true; p.frondsMin = pr.frondsMin; p.frondsMax = pr.frondsMax; }
    if (pr.rootCountMin >= 0) {
        p.rootCountMin = pr.rootCountMin; p.rootCountMax = pr.rootCountMax;
        p.rootLenMin = pr.rootLenMin; p.rootLenMax = pr.rootLenMax;
    }
    // tier
    if (r.tier == "hero") {
        p.leafBelowR = 0.5;
        p.attractors = int(p.attractors * 1.5);
        p.leafR *= 1.15;
    }
    // grid 8: leaves default to 2-cell (1/4 m) clumps (tree_forge.build_tree)
    p.grid = 8;
    p.leafRes = 2;
    // overrides
    if (r.canopyR >= 0) p.canopyR = r.canopyR;
    if (r.leafDensity >= 0) p.leafDensity = r.leafDensity;
    if (r.leafRes > 0) p.leafRes = r.leafRes;
    if (r.attractors >= 0) p.attractors = r.attractors;
    if (!r.leafMat.empty()) p.leafMat = r.leafMat;
    return true;
}

// ================================================================== skeleton
namespace {

std::vector<glm::dvec3> envelopePoints(Rng& rng, const ForgeParams& p) {
    std::vector<glm::dvec3> pts;
    const int n = p.attractors;
    int tries = 0;
    while (int(pts.size()) < n && tries < n * 40) {
        ++tries;
        const double u = rng.uniform(-1, 1), w = rng.uniform(-1, 1), ev = rng.uniform(0, 1);
        glm::dvec3 q;
        if (envelopeSample(p.envelope, p.crownCenter, p.canopyR, p.canopyH, u, w, ev, q)) pts.push_back(q);
    }
    return pts;
}

void growSkeleton(Rng& rng, const ForgeParams& p, std::vector<ForgeNode>& nodes) {
    std::vector<glm::dvec3> att = envelopePoints(rng, p);
    const double step = p.step, infl = p.influence, kill = p.kill, up = p.upTropism, jit = p.jitter;
    const double crook = p.crook;
    const glm::dvec3 root(p.crownCenter.x, 0.0, p.crownCenter.z);
    nodes.clear();
    nodes.push_back(ForgeNode{root, -1});
    const double baseY = p.crownCenter.y - p.canopyH;
    double y = 0.0, px = root.x, pz = root.z, dvx = 0.0, dvz = 0.0;
    while (y < baseY - step) {
        y += step;
        dvx = dvx * 0.82 + rng.uniform(-crook, crook) * step * 0.5;
        dvz = dvz * 0.82 + rng.uniform(-crook, crook) * step * 0.5;
        px += dvx;
        pz += dvz;
        nodes.push_back(ForgeNode{{px, y, pz}, int(nodes.size()) - 1});
    }
    // Incremental nearest node per attractor: exact (strict <, ascending node index = Python's first-min rule).
    std::vector<double> minD(att.size(), 1e300);
    std::vector<int> minI(att.size(), -1);
    auto absorb = [&](size_t from) {
        for (size_t a = 0; a < att.size(); ++a)
            for (size_t n = from; n < nodes.size(); ++n) {
                const double d = glm::length(att[a] - nodes[n].pos);
                if (d < minD[a]) { minD[a] = d; minI[a] = int(n); }
            }
    };
    absorb(0);
    const double ck = crook * 0.35;
    std::vector<int> order;            // pulled nodes in first-insertion order (Python dict order)
    std::vector<glm::dvec3> sum;
    std::vector<int> slotOf;
    for (int it = 0; it < p.maxIter; ++it) {
        if (att.empty()) break;
        order.clear();
        sum.clear();
        slotOf.assign(nodes.size(), -1);
        for (size_t a = 0; a < att.size(); ++a) {
            if (!(minD[a] < infl)) continue;
            const int b = minI[a];
            if (slotOf[b] < 0) { slotOf[b] = int(order.size()); order.push_back(b); sum.push_back(glm::dvec3(0.0)); }
            sum[slotOf[b]] += norm3(att[a] - nodes[b].pos);
        }
        if (order.empty()) break;
        const size_t before = nodes.size();
        for (size_t i = 0; i < order.size(); ++i) {
            glm::dvec3 d = norm3(sum[i]);
            const double nx = d.x + rng.uniform(-jit, jit) + rng.uniform(-ck, ck);
            const double ny = d.y + up + rng.uniform(-jit, jit);
            const double nz = d.z + rng.uniform(-jit, jit) + rng.uniform(-ck, ck);
            d = norm3({nx, ny, nz});
            nodes.push_back(ForgeNode{nodes[order[i]].pos + d * step, order[i]});
        }
        absorb(before);
        size_t w = 0;
        for (size_t a = 0; a < att.size(); ++a)
            if (minD[a] > kill) { att[w] = att[a]; minD[w] = minD[a]; minI[w] = minI[a]; ++w; }
        att.resize(w); minD.resize(w); minI.resize(w);
    }
}

void assignRadii(const ForgeParams& p, std::vector<ForgeNode>& nodes) {
    const double rMin = p.rMin, n = p.murrayN;
    for (auto& nd : nodes) nd.children.clear();
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].parent >= 0) nodes[size_t(nodes[i].parent)].children.push_back(int(i));
    std::vector<double> rad(nodes.size(), rMin);
    for (size_t k = nodes.size(); k-- > 0;) {
        const auto& ch = nodes[k].children;
        if (!ch.empty()) {
            double s = 0;
            for (int c : ch) s += std::pow(rad[size_t(c)], n);
            rad[k] = std::pow(s, 1.0 / n);
        } else {
            rad[k] = rMin;
        }
    }
    const double rootR = nodes.empty() ? rMin : std::max(rad[0], rMin + 1e-6);
    const double span = rootR - rMin;
    const double scale = span > 1e-6 ? (p.trunkR - rMin) / span : 1.0;
    for (size_t i = 0; i < nodes.size(); ++i) nodes[i].radius = std::max(rMin, rMin + (rad[i] - rMin) * scale);
    const double flare = p.rootFlare, fh = p.rootFlareH;
    for (auto& nd : nodes) {
        const double y = nd.pos.y;
        if (0 <= y && y < fh) nd.radius *= 1.0 + (flare - 1.0) * std::pow(1.0 - y / fh, 1.5);
    }
}

void addRoots(Rng& rng, const ForgeParams& p, std::vector<ForgeNode>& nodes) {
    const glm::dvec3 base = nodes[0].pos;
    const double baseR = p.trunkR * p.rootFlare;
    const int rc = rng.randint(p.rootCountMin, p.rootCountMax);
    for (int k = 0; k < rc; ++k) {
        const double ang = 2 * kPi * (k + rng.uniform(-0.35, 0.35)) / rc;
        const double dx = std::cos(ang), dz = std::sin(ang);
        double px = base.x, py = base.y, pz = base.z;
        int parent = 0;
        const int n = rng.randint(p.rootLenMin, p.rootLenMax);
        const double rr = baseR * rng.uniform(0.7, 1.0);
        for (int s = 0; s < n; ++s) {
            const double t = double(s + 1) / n;
            const double wob = rng.uniform(-0.25, 0.25);
            px += (dx + wob) * p.step * p.rootSpread;
            pz += (dz - wob) * p.step * p.rootSpread;
            py = base.y - t * rng.uniform(0.05, 0.3);
            ForgeNode nd{{px, py, pz}, parent};
            nd.radius = std::max(p.rMin, rr * (1.0 - 0.8 * t));
            nd.root = true;
            nodes.push_back(nd);
            parent = int(nodes.size()) - 1;
        }
    }
}

void addFronds(Rng& rng, const ForgeParams& p, std::vector<ForgeNode>& nodes, std::vector<int>& frondFlag) {
    if (!p.fronds) return;
    size_t apex = 0;
    for (size_t i = 1; i < nodes.size(); ++i)
        if (nodes[i].pos.y > nodes[apex].pos.y) apex = i;
    const glm::dvec3 a = nodes[apex].pos;
    const int count = rng.randint(p.frondsMin, p.frondsMax);
    for (int k = 0; k < count; ++k) {
        const double ang = 2 * kPi * (k + rng.uniform(-0.3, 0.3)) / p.frondsMax;
        const double dx = std::cos(ang), dz = std::sin(ang);
        const double elev = rng.uniform(0.55, 0.95);
        double px = a.x, py = a.y, pz = a.z;
        int parent = int(apex);
        const int nseg = std::max(3, int(p.frondLen / p.step));
        const double rr = p.frondR * rng.uniform(0.8, 1.1);
        for (int s = 0; s < nseg; ++s) {
            const double t = double(s + 1) / nseg;
            const double e = std::max(elev - t * t * 2.1, -1.2);
            px += dx * std::cos(e) * p.step;
            pz += dz * std::cos(e) * p.step;
            py += std::sin(e) * p.step;
            ForgeNode nd{{px, py, pz}, parent};
            nd.radius = std::max(p.rMin, rr * (1.0 - 0.75 * t));
            nd.frond = true;
            nodes.push_back(nd);
            frondFlag.push_back(int(nodes.size()) - 1);
            parent = int(nodes.size()) - 1;
        }
    }
}

// enchanted_bark: the model's glowing enchanted-oak bark (phase 2a); the forge itself never emits it
// the wood the forge (and the model) EMIT -- the generators' own vocabulary, not a material-name prefix test (§3.10);
// a registry-free list so the CLI and the parity tests run without materials.json
bool isWoodName(const std::string& n) {
    static const char* const kWood[] = {"Log", "LogBirch", "LogSpruce", "LogPine", "LogJungle", "LogPalm", "LogRedwood",
                                        "LogWeathered", "enchanted_log", "enchanted_bark", "Twig", "TwigBirch",
                                        "TwigSpruce", "TwigPine", "TwigJungle", "TwigRedwood", "TwigWeathered",
                                        "TwigEnchanted"};
    for (const char* w : kWood)
        if (n == w) return true;
    return false;
}

}  // namespace

ForgedPlant forgePlant(const ForgeParams& p, const std::string& rngKey, std::vector<ForgeNode>* skeletonOut) {
    // Negative control (the MATSIM_GPU_STUB pattern): PHYXEL_FLORAFORGE_STUB=1 makes the generator return an empty
    // plant, so every FloraForge test must fail -- proof the tests can see a broken generator.
    static const bool stub = [] {
        const char* e = std::getenv("PHYXEL_FLORAFORGE_STUB");
        return e && e[0] == '1';
    }();
    if (stub) return {};
    Rng rng(rngKey);
    std::vector<ForgeNode> nodes;
    growSkeleton(rng, p, nodes);
    assignRadii(p, nodes);
    addRoots(rng, p, nodes);
    std::vector<int> frondIdx;
    addFronds(rng, p, nodes, frondIdx);

    const double MP = p.grid;
    // canvas bounds: every node's capsule reach + every possible leaf sphere
    const double leafReach = (p.leafR * 1.15) * MP + 2.0 * p.leafRes + 1;
    glm::dvec3 bmin(1e300), bmax(-1e300);
    for (const auto& nd : nodes) {
        const double r = nd.radius * MP + 3;
        const double rl = std::max(r, leafReach);
        bmin = glm::min(bmin, nd.pos * MP - rl);
        bmax = glm::max(bmax, nd.pos * MP + rl);
    }
    Canvas cv;
    cv.init(glm::ivec3(glm::floor(bmin)) - 3, glm::ivec3(glm::ceil(bmax)) + 3);

    ForgedPlant out;
    std::map<std::string, uint8_t> ids;
    auto idOf = [&](const std::string& n) -> uint8_t {
        auto it = ids.find(n);
        if (it != ids.end()) return it->second;
        const uint8_t id = uint8_t(out.palette.size());
        out.palette.push_back(n);
        ids.emplace(n, id);
        return id;
    };
    std::vector<char> isFrond(nodes.size(), 0);
    for (int i : frondIdx) isFrond[size_t(i)] = 1;
    // rasterize_branches: grid 8 rasterizes everything at 1 cell
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& nd = nodes[i];
        if (nd.parent < 0) continue;
        const auto& pa = nodes[size_t(nd.parent)];
        const uint8_t m = idOf(isFrond[i] ? p.frondMat : p.logMat);
        capsule(cv, pa.pos * MP, nd.pos * MP, pa.radius * MP, nd.radius * MP, 1, m);
    }
    // add_foliage
    if (!p.leafMat.empty()) {
        const uint8_t lm = idOf(p.leafMat);
        const double lr = p.leafR * MP;
        for (const auto& nd : nodes) {
            if (nd.root || nd.frond) continue;
            if (nd.radius > p.leafBelowR) continue;
            if (!nd.children.empty() && rng.random() > p.leafDensity) continue;
            const double r = lr * rng.uniform(0.7, 1.15);
            sphere(cv, nd.pos * MP, r, p.leafRes, lm, false);
        }
    }
    std::vector<char> wood(out.palette.size(), 0);
    for (size_t i = 0; i < out.palette.size(); ++i) wood[i] = isWoodName(out.palette[i]);
    ForgedPlant fin = finishCanvas(cv, out.palette, {glm::ivec3(0)}, true, wood);
    fin.nodes = nodes.size();
    if (skeletonOut) *skeletonOut = std::move(nodes);
    return fin;
}

ForgedPlant forgePlant(const ForgeRequest& r, std::string* why, std::vector<ForgeNode>* skeleton) {
    ForgeParams p;
    if (!forgeParams(r, p, why)) return {};
    const std::string key = "forge:" + r.preset + ":" + fmtHeight(r.height) + ":" + std::to_string(r.seed) + ":" +
                            r.tier + ":" + std::to_string(p.attractors);
    return forgePlant(p, key, skeleton);
}

ForgeStats forgeStats(const ForgedPlant& p) {
    ForgeStats s;
    s.cells = p.cells; s.woodCells = p.woodCells; s.leafCells = p.leafCells; s.nodes = p.nodes;
    if (!p.cells) return s;
    int y0 = INT32_MAX, y1 = INT32_MIN, leafY = INT32_MAX;
    for (int x = 0; x < p.dim.x; ++x)
        for (int y = 0; y < p.dim.y; ++y)
            for (int z = 0; z < p.dim.z; ++z) {
                const uint8_t m = p.mat[p.idx({x, y, z})];
                if (!m) continue;
                y0 = std::min(y0, y); y1 = std::max(y1, y);
                if (!isWoodName(p.palette[m])) leafY = std::min(leafY, y);
            }
    double sx = 0, sz = 0; size_t n = 0;
    for (int ring : {y0 + 12, y0})
        if (!n)
            for (int x = 0; x < p.dim.x; ++x)
                for (int z = 0; z < p.dim.z; ++z) {
                    if (ring >= p.dim.y) continue;
                    const uint8_t m = p.mat[p.idx({x, ring, z})];
                    if (m && isWoodName(p.palette[m])) { sx += x; sz += z; ++n; }
                }
    if (n) { sx /= n; sz /= n; }
    double reach = 0;
    for (int x = 0; x < p.dim.x; ++x)
        for (int y = 0; y < p.dim.y; ++y)
            for (int z = 0; z < p.dim.z; ++z)
                if (p.mat[p.idx({x, y, z})]) reach = std::max(reach, std::hypot(x + 0.5 - sx, z + 0.5 - sz));
    s.heightM = (y1 - y0 + 1) / 8.0;
    s.reachM = reach / 8.0;
    s.leafBaseM = leafY == INT32_MAX ? -1.0 : (leafY - y0) / 8.0;
    return s;
}

bool forgeConnected(const ForgedPlant& p, size_t* unreached) {
    std::vector<uint8_t> seen(p.mat.size(), 0);
    std::deque<glm::ivec3> q;
    const glm::ivec3 s = -p.origin;
    size_t reached = 0;
    if (p.cells && s.x >= 0 && s.y >= 0 && s.z >= 0 && s.x < p.dim.x && s.y < p.dim.y && s.z < p.dim.z &&
        p.mat[p.idx(s)]) {
        q.push_back(s); seen[p.idx(s)] = 1; reached = 1;
    }
    static const glm::ivec3 kN[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    while (!q.empty()) {
        const glm::ivec3 c = q.front();
        q.pop_front();
        for (const auto& d : kN) {
            const glm::ivec3 n = c + d;
            if (n.x < 0 || n.y < 0 || n.z < 0 || n.x >= p.dim.x || n.y >= p.dim.y || n.z >= p.dim.z) continue;
            const size_t k = p.idx(n);
            if (seen[k] || !p.mat[k]) continue;
            seen[k] = 1; ++reached;
            q.push_back(n);
        }
    }
    if (unreached) *unreached = p.cells - reached;
    return reached == p.cells && p.cells > 0;
}

std::string forgeToVoxelText(const ForgedPlant& p, const std::vector<std::string>& header) {
    // tools/voxgrid.greedy_boxes: cells in (y, x, z) order; run along z, grow along y, then x
    std::ostringstream o;
    o << "# grid: 8\n";
    for (const auto& h : header) o << h << "\n";
    // the plant's cell (0,0,0) offset: the stem cell sits at file cell (-origin) -- where rigs anchor a model plant on
    // the ground (docs/TreeSystemPlan.md §2.3)
    o << "# origin " << p.origin.x << " " << p.origin.y << " " << p.origin.z << "\n";
    std::vector<uint8_t> left = p.mat;
    auto L = [&](int x, int y, int z) -> uint8_t {
        if (x < 0 || y < 0 || z < 0 || x >= p.dim.x || y >= p.dim.y || z >= p.dim.z) return 0;
        return left[p.idx({x, y, z})];
    };
    for (int y = 0; y < p.dim.y; ++y)
        for (int x = 0; x < p.dim.x; ++x)
            for (int z = 0; z < p.dim.z; ++z) {
                const uint8_t m = L(x, y, z);
                if (!m) continue;
                int sz = 1;
                while (L(x, y, z + sz) == m) ++sz;
                auto rowFree = [&](int xx, int yy) {
                    for (int k = 0; k < sz; ++k) if (L(xx, yy, z + k) != m) return false;
                    return true;
                };
                int sy = 1;
                while (rowFree(x, y + sy)) ++sy;
                auto slabFree = [&](int xx) {
                    for (int j = 0; j < sy; ++j) if (!rowFree(xx, y + j)) return false;
                    return true;
                };
                int sx = 1;
                while (slabFree(x + sx)) ++sx;
                for (int i = 0; i < sx; ++i)
                    for (int j = 0; j < sy; ++j)
                        for (int k = 0; k < sz; ++k) left[p.idx({x + i, y + j, z + k})] = 0;
                if (sx == 1 && sy == 1 && sz == 1)
                    o << "V " << x << " " << y << " " << z << " " << p.palette[m] << "\n";
                else
                    o << "B " << x << " " << y << " " << z << " " << sx << " " << sy << " " << sz << " "
                      << p.palette[m] << "\n";
            }
    return o.str();
}

// ================================================================== cache
FloraCache::Ptr FloraCache::inflateLocked(Slot& s) {
    Ptr v = s.value ? s.value : s.weak.lock();
    if (!v) {   // decompress the run-length copy
        ForgedPlant p = s.meta;
        p.mat.resize(size_t(p.dim.x) * size_t(p.dim.y) * size_t(p.dim.z));
        size_t at = 0;
        for (uint32_t r : s.rle) {
            const size_t n = r >> 8;
            std::memset(p.mat.data() + at, int(r & 0xFF), n);
            at += n;
        }
        v = std::make_shared<const ForgedPlant>(std::move(p));
        ++m_decompressions;
    }
    s.weak = v;
    if (!s.hot) {
        s.value = v;
        s.hot = true;
        m_hot.push_front(*s.lru);
        s.hotIt = m_hot.begin();
        m_hotBytes += s.denseBytes;
    } else {
        m_hot.splice(m_hot.begin(), m_hot, s.hotIt);
    }
    return v;
}

void FloraCache::trimLocked() {
    while (m_hotBytes > m_hotCap && m_hot.size() > 1) {   // the hot tier drops dense plants (the copy stays)
        auto it = m_map.find(m_hot.back());
        m_hot.pop_back();
        if (it != m_map.end() && it->second->hot) {
            it->second->hot = false;
            it->second->value.reset();
            m_hotBytes -= it->second->denseBytes;
        }
    }
    while (m_bytes > m_cap && m_lru.size() > 1) {   // whole entries go, least recently used first
        const std::string victim = m_lru.back();
        m_lru.pop_back();
        auto vit = m_map.find(victim);
        if (vit != m_map.end() && vit->second->ready) {
            Slot& s = *vit->second;
            m_bytes -= s.rleBytes;
            if (s.hot) { m_hot.erase(s.hotIt); m_hotBytes -= s.denseBytes; }
            m_map.erase(vit);
        }
    }
}

FloraCache::Ptr FloraCache::get(const std::string& key, const std::function<ForgedPlant()>& make) {
    for (;;) {
        std::shared_ptr<Slot> slot;
        {
            std::unique_lock<std::mutex> lk(m_mu);
            auto it = m_map.find(key);
            if (it != m_map.end()) {
                slot = it->second;
                m_cv.wait(lk, [&] { return slot->ready; });
                if (!slot->rle.empty() || slot->value) {
                    m_lru.splice(m_lru.begin(), m_lru, slot->lru);
                    Ptr v = inflateLocked(*slot);
                    trimLocked();
                    return v;
                }
                continue;   // that generation failed (and was removed): try again, single-flight per attempt
            }
            slot = std::make_shared<Slot>();
            m_map[key] = slot;
            ++m_generations;
        }
        Ptr v;
        try {
            v = std::make_shared<const ForgedPlant>(make());
        } catch (...) {
            std::lock_guard<std::mutex> lk(m_mu);
            slot->ready = true;
            auto it = m_map.find(key);
            if (it != m_map.end() && it->second == slot) m_map.erase(it);
            m_cv.notify_all();
            throw;
        }
        // the run-length copy, built outside the lock
        std::vector<uint32_t> rle;
        for (size_t i = 0; i < v->mat.size();) {
            const uint8_t m = v->mat[i];
            size_t n = 1;
            while (i + n < v->mat.size() && v->mat[i + n] == m && n < 0xFFFFFF) ++n;
            rle.push_back(uint32_t(n << 8) | m);
            i += n;
        }
        ForgedPlant meta = *v;
        meta.mat.clear();
        meta.mat.shrink_to_fit();
        std::lock_guard<std::mutex> lk(m_mu);
        slot->rle = std::move(rle);
        if (slot->rle.empty()) slot->rle.push_back(0);   // an empty box still has an entry (never "failed")
        slot->meta = std::move(meta);
        slot->denseBytes = v->memoryBytes();
        slot->rleBytes = slot->rle.size() * sizeof(uint32_t) + sizeof(Slot) + slot->meta.palette.size() * 32;
        slot->ready = true;
        m_lru.push_front(key);
        slot->lru = m_lru.begin();
        m_bytes += slot->rleBytes;
        slot->value = v;   // hot
        slot->weak = v;
        slot->hot = true;
        m_hot.push_front(key);
        slot->hotIt = m_hot.begin();
        m_hotBytes += slot->denseBytes;
        trimLocked();
        m_cv.notify_all();
        return v;
    }
}

size_t FloraCache::generations() const { std::lock_guard<std::mutex> lk(m_mu); return m_generations; }
size_t FloraCache::bytes() const { std::lock_guard<std::mutex> lk(m_mu); return m_bytes + m_hotBytes; }
size_t FloraCache::decompressions() const { std::lock_guard<std::mutex> lk(m_mu); return m_decompressions; }
size_t FloraCache::compressedBytes() const { std::lock_guard<std::mutex> lk(m_mu); return m_bytes; }
size_t FloraCache::hotBytes() const { std::lock_guard<std::mutex> lk(m_mu); return m_hotBytes; }
size_t FloraCache::entries() const { std::lock_guard<std::mutex> lk(m_mu); return m_lru.size(); }
void FloraCache::clear() {
    std::lock_guard<std::mutex> lk(m_mu);
    for (auto it = m_map.begin(); it != m_map.end();)
        if (it->second->ready) it = m_map.erase(it); else ++it;
    m_lru.clear();
    m_hot.clear();
    m_bytes = 0;
    m_hotBytes = 0;
}
FloraCache& FloraCache::global() {
    static FloraCache c;
    return c;
}

}  // namespace Phyxel::Core::VoxFound
