// docs/TreeSystemPlan.md phase 1b: the age-aware plant model (see FloraModel.h).
#include "core/voxfound/FloraModel.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <mutex>

#include "FloraForgeInternal.h"
#include "core/MaterialRegistry.h"
#include "core/voxfound/Collides.h"

namespace Phyxel::Core::VoxFound {

using namespace ForgeDetail;

namespace {

constexpr double kRMin = 1.0 / 16.0;      // §2.2: r_min = half a voxel
constexpr int kStages = 20;

bool isTreeLike(GrowthForm f) { return f == GrowthForm::Tree || f == GrowthForm::Shrub; }

double sEff(const FloraSpecies& s) {
    return s.stylizationSet ? s.trunkStylization : autoTrunkStylization(s);
}
double trunkR(const FloraSpecies& s, double age) { return 0.5 * sEff(s) * trunkDiameterGroundedAt(s, age); }

// node-path RNG streams (§2.3): a hash of (seed, node index, purpose)
double nodeHash01(uint64_t seed, size_t node, uint64_t purpose) {
    return floraHash01(floraHash(seed, purpose), uint64_t(node));
}

}  // namespace

bool speciesForgeParams(const FloraSpecies& s, double H, ForgeParams& out) {
    ForgeRequest r;
    r.preset = s.forgePreset.empty() ? "oak" : s.forgePreset;
    r.height = std::max(0.25, H / std::max(0.1, s.forgeHeightOverParam));
    r.tier = "forest";
    return forgeParams(r, out);
}

double floraGroundRadiusM(const FloraSpecies& s, double ageYr) {
    const double H = std::max(heightAt(s, ageYr), 0.3);
    ForgeParams fp;
    const bool ok = speciesForgeParams(s, H, fp);
    const double R = std::max(trunkR(s, ageYr), kRMin);
    double flare = ok ? std::max(1.0, fp.rootFlare) : 1.0;
    double r = R * flare;
    if (isTreeLike(s.form)) {
        // root spurs are laid out at the FINAL size; spur node j is alive once the plant reaches (j+1)/n of that height
        const double Hf = std::max(heightAt(s, stageAges(s).back()), 0.3);
        ForgeParams ff;
        if (speciesForgeParams(s, Hf, ff)) {
            flare = std::max(flare, ff.rootFlare);
            const int alive = std::min(ff.rootLenMax, int(std::floor(ff.rootLenMax * H / Hf)) + 1);
            // each spur step moves (dir + wobble) x step x spread, |dir + wobble| <= 1 + 0.25 sqrt 2
            r = std::max(r, alive * ff.step * ff.rootSpread * 1.36 + R * flare * 0.85);
        }
    }
    if (s.form == GrowthForm::Shrub) r += 0.4;   // stems up to 0.4 m from the first (ART-DIRECTION in the skeleton)
    // a shrub has no bole (limbs to the ground) and a succulent's pads / arms tilt out from its base: their lowest
    // metre spreads to the crown (red: hazel 2.60 m > 2.50, prickly pear pads 0.53 m > 0.35 --
    // FloraPlan.GroundRadiusBoundsEveryPlantsLowestMetreWood)
    if (s.form == GrowthForm::Shrub || s.form == GrowthForm::Succulent) r = std::max(r, crownRadiusAt(s, ageYr));
    return r + 0.25;                             // raster floor + the capsule's half-cell
}

double autoTrunkStylization(const FloraSpecies& s) {
    // Phase-1b decision (plan Progress): s = the SMALLEST ratio forge trunk_r(h(a)) / R_grounded(a) over the ages from
    // the forge library's largest template size to maxLifespan. The trunk then never exceeds today's forge trunk at any
    // size (the forge trunk is proportional to h; a grounded DBH that keeps growing after height levels off would
    // otherwise reach 20 m diameters), and species whose DBH is proportional to height match the forge exactly.
    static std::mutex mu;
    static std::map<std::string, double> memo;
    {
        std::lock_guard<std::mutex> lk(mu);
        auto it = memo.find(s.id);
        if (it != memo.end()) return it->second;
    }
    double best = 1.0;
    if (!s.forgePreset.empty()) {
        const double hRef = s.forgeHeightParams.empty() ? 15.0 : s.forgeHeightParams.back();
        const double Href = hRef * s.forgeHeightOverParam;
        const double a0 = ageAtHeightFraction(s, s.hmax > 0 ? std::min(0.999, Href / s.hmax) : 0.5);
        best = 1e300;
        for (int i = 0; i <= 40; ++i) {
            const double a = a0 + (s.maxLifespanYr - a0) * i / 40.0;
            ForgeParams p;
            if (!speciesForgeParams(s, std::max(heightAt(s, a), 0.3), p)) continue;
            const double rg = 0.5 * trunkDiameterGroundedAt(s, a);
            if (rg > 1e-4) best = std::min(best, p.trunkR / rg);
        }
        if (best > 1e299) best = 1.0;
    }
    std::lock_guard<std::mutex> lk(mu);
    memo[s.id] = best;
    return best;
}

// ===================================================================================== tree / shrub skeleton
std::shared_ptr<const PlantSkeleton> growPlantSkeleton(const FloraSpecies& s, uint64_t seed) {
    auto sk = std::make_shared<PlantSkeleton>();
    sk->species = s.id;
    sk->seed = seed;
    sk->stageAges = stageAges(s);
    sk->lifespan = lifespanOf(s, seed);
    sk->snapFrac = 0.5 + 0.3 * floraHash01(seed, 0x5A4Bu);
    const char* stubEnv = std::getenv("PHYXEL_FLORAMODEL_STUB");
    if (!isTreeLike(s.form) || (stubEnv && stubEnv[0] == '1')) return sk;
    Rng rng(floraHash(seed, 0xF10Au));
    auto& nodes = sk->nodes;
    const bool shrub = s.form == GrowthForm::Shrub;

    // ---- roots of the skeleton: one stem (tree) or 2..5 stems from the ground (shrub, ART-DIRECTION)
    std::vector<int> stems;
    if (shrub) {
        const int n = 2 + int(floraHash01(seed, 0x57E3u) * 4.0);
        for (int i = 0; i < n; ++i) {
            const double ang = 2 * kPi * (i + rng.uniform(-0.3, 0.3)) / n;
            const double d = (i == 0) ? 0.0 : rng.uniform(0.15, 0.4);
            SkelNode nd;
            nd.pos = {d * std::cos(ang), 0.0, d * std::sin(ang)};
            nd.trunk = true;
            nd.birth = 0;
            stems.push_back(int(nodes.size()));
            nodes.push_back(nd);
        }
    } else {
        SkelNode nd;
        nd.trunk = true;
        stems.push_back(0);
        nodes.push_back(nd);
    }
    int leaderTip = stems[0];
    double dvx = 0, dvz = 0;

    struct Att { glm::dvec3 p; bool dead = false; };
    std::vector<Att> att;
    size_t sampled = 0;
    std::vector<double> minD;      // nearest live node per attractor (kept across steps)
    std::vector<int> minI;
    size_t scanned = 0;            // nodes [0, scanned) are folded into minD / minI

    for (int st = 0; st < kStages; ++st) {
        const double t = sk->stageAges[size_t(st)];
        const double H = std::max(heightAt(s, t), 0.3);
        ForgeParams fp;
        speciesForgeParams(s, H, fp);
        sk->forgeH.push_back(H / std::max(0.1, s.forgeHeightOverParam));
        // crown base: the forge envelope's bottom, lowered toward the ground for young plants (§2.1)
        const double bFrac = s.crownBaseMature > 1e-6 ? std::clamp(crownBaseAt(s, t) / (H * s.crownBaseMature), 0.0, 1.0)
                                                        : 0.0;
        double botF, topF;
        envelopeExtent(fp.envelope, fp.crownCenter, fp.canopyH, botF, topF);
        const double bot = shrub ? 0.0 : botF * bFrac;
        auto mapY = [&](double y) { return (topF - botF) > 1e-9 ? bot + (y - botF) * (topF - bot) / (topF - botF) : y; };

        // ---- attractors: top up so the CURRENT envelope (above its crown base) holds the forge's count for this size
        // (12 h(t)); attractors left below the rising crown base belong to pruned limbs and no longer count. Scattered
        // on a fixed schedule from the plant's own RNG, so the result is a pure function of (species, seed).
        const size_t target = size_t(std::max(0, fp.attractors));
        size_t inside = 0;
        for (const auto& at : att) if (at.p.y >= bot) ++inside;
        const size_t want = target > inside ? target - inside : 0;
        size_t added = 0;
        int tries = 0;
        const int maxTries = int(std::max<size_t>(1, want)) * 40;
        while (added < want && tries < maxTries) {
            ++tries;
            const double u = rng.uniform(-1, 1), w = rng.uniform(-1, 1), ev = rng.uniform(0, 1);
            glm::dvec3 q;
            if (!envelopeSample(fp.envelope, fp.crownCenter, fp.canopyR, fp.canopyH, u, w, ev, q)) continue;
            q.y = mapY(q.y);
            q.x += nodes[size_t(stems[0])].pos.x;
            q.z += nodes[size_t(stems[0])].pos.z;
            att.push_back({q});
            ++sampled;
            ++added;
        }
        // ---- the leader (tree): the forge's pre-grown bole, extended to the forge crown base of this size
        if (!shrub) {
            const double leadTo = fp.crownCenter.y - fp.canopyH;
            // The pre-grown bole can lose the main axis to a crown limb that out-reaches it, and is then pruned; the
            // leader continues from the highest live main-axis node, never from the dead tip (red: acacia seed 5 grew
            // a live bole off pruned wood -> orphaned pipe sums -> a 9,716 m branch radius -> bad_alloc)
            if (nodes[size_t(leaderTip)].death <= t) {
                int best = -1;
                for (size_t i = 0; i < nodes.size(); ++i)
                    if (nodes[i].trunk && nodes[i].death > t && !nodes[i].root && (best < 0 || nodes[i].pos.y > nodes[size_t(best)].pos.y)) best = int(i);
                if (best >= 0) leaderTip = best;
            }
            while (nodes[size_t(leaderTip)].death > t && nodes[size_t(leaderTip)].pos.y < leadTo - fp.step) {
                dvx = dvx * 0.82 + rng.uniform(-fp.crook, fp.crook) * fp.step * 0.5;
                dvz = dvz * 0.82 + rng.uniform(-fp.crook, fp.crook) * fp.step * 0.5;
                SkelNode nd;
                const glm::dvec3 tp = nodes[size_t(leaderTip)].pos;
                nd.pos = {tp.x + dvx, tp.y + fp.step, tp.z + dvz};
                nd.parent = leaderTip;
                nd.trunk = true;
                nd.birth = t;
                leaderTip = int(nodes.size());
                nodes.push_back(nd);
            }
        }
        // ---- colonization at this step (step / influence / kill scale with THIS size; iterations capped)
        const int iters = (st == kStages - 1) ? 120 : 25;
        const double ck = fp.crook * 0.35;
        // Nearest live node per attractor, kept ACROSS steps (cost, §9): new attractors and attractors whose nearest
        // node has died since are rescanned over the live nodes; nodes added since the last update are folded in. Exact:
        // the same answer as a full rescan (live nodes only, lowest index at the minimum).
        minD.resize(att.size(), 1e300);
        minI.resize(att.size(), -1);
        {
            for (size_t a = 0; a < att.size(); ++a) {
                if (att[a].dead) continue;
                const bool stale = minI[a] < 0 || nodes[size_t(minI[a])].death <= t;
                if (stale) {
                    minD[a] = 1e300; minI[a] = -1;
                    for (size_t n = 0; n < nodes.size(); ++n) {
                        if (nodes[n].death <= t || nodes[n].root) continue;
                        const double d = glm::length(att[a].p - nodes[n].pos);
                        if (d < minD[a]) { minD[a] = d; minI[a] = int(n); }
                    }
                } else {
                    for (size_t n = scanned; n < nodes.size(); ++n) {
                        if (nodes[n].death <= t || nodes[n].root) continue;
                        const double d = glm::length(att[a].p - nodes[n].pos);
                        if (d < minD[a] || (d == minD[a] && int(n) < minI[a])) { minD[a] = d; minI[a] = int(n); }
                    }
                }
            }
            scanned = nodes.size();
        }
        std::vector<int> order, slotOf;
        std::vector<glm::dvec3> sum;
        for (int it = 0; it < iters; ++it) {
            order.clear(); sum.clear();
            slotOf.assign(nodes.size(), -1);
            for (size_t a = 0; a < att.size(); ++a) {
                if (att[a].dead || att[a].p.y < bot || minI[a] < 0 || !(minD[a] < fp.influence)) continue;
                const int b = minI[a];
                if (slotOf[size_t(b)] < 0) { slotOf[size_t(b)] = int(order.size()); order.push_back(b); sum.push_back(glm::dvec3(0)); }
                sum[size_t(slotOf[size_t(b)])] += norm3(att[a].p - nodes[size_t(b)].pos);
            }
            if (order.empty()) break;
            const size_t before = nodes.size();
            for (size_t i = 0; i < order.size(); ++i) {
                glm::dvec3 d = norm3(sum[i]);
                const double nx = d.x + rng.uniform(-fp.jitter, fp.jitter) + rng.uniform(-ck, ck);
                const double ny = d.y + fp.upTropism + rng.uniform(-fp.jitter, fp.jitter);
                const double nz = d.z + rng.uniform(-fp.jitter, fp.jitter) + rng.uniform(-ck, ck);
                d = norm3({nx, ny, nz});
                SkelNode nd;
                nd.pos = nodes[size_t(order[i])].pos + d * fp.step;
                if (nd.pos.y < 0.0) nd.pos.y = 0.0;
                nd.parent = order[i];
                nd.birth = t;
                nodes.push_back(nd);
            }
            for (size_t a = 0; a < att.size(); ++a) {
                if (att[a].dead) continue;
                for (size_t n = before; n < nodes.size(); ++n) {
                    const double d = glm::length(att[a].p - nodes[n].pos);
                    if (d < minD[a]) { minD[a] = d; minI[a] = int(n); }
                }
                if (minD[a] <= fp.kill) att[a].dead = true;
            }
            scanned = nodes.size();
        }
        // ---- the leader reaches the crown top: a cone's narrow apex holds few attractors, so the top would lag the
        // envelope; the highest live node is extended upward (forge crook walk, step of this size) to the envelope top
        if (fp.envelope == "cone" || fp.envelope == "column") {   // excurrent crowns only (conifers, redwood)
            // never above the true height H(t) (the forge envelope top can sit above what its trees reach)
            const double topTarget = std::min(topF - fp.kill, H - 0.5 * fp.leafR);
            int tip = -1;
            for (size_t i = 0; i < nodes.size(); ++i)
                if (nodes[i].death > t && !nodes[i].root && (tip < 0 || nodes[i].pos.y > nodes[size_t(tip)].pos.y)) tip = int(i);
            double lvx = 0, lvz = 0;
            while (tip >= 0 && nodes[size_t(tip)].pos.y < topTarget - fp.step) {
                lvx = lvx * 0.82 + rng.uniform(-fp.crook, fp.crook) * fp.step * 0.5;
                lvz = lvz * 0.82 + rng.uniform(-fp.crook, fp.crook) * fp.step * 0.5;
                SkelNode nd;
                const glm::dvec3 tp = nodes[size_t(tip)].pos;
                nd.pos = {tp.x + lvx, tp.y + fp.step, tp.z + lvz};
                nd.parent = tip;
                nd.birth = t;
                tip = int(nodes.size());
                nodes.push_back(nd);
            }
        }
        // ---- the main axis: from each stem, follow the child whose subtree reaches highest (sticky: once trunk,
        // always trunk). Then self-pruning (§2.1.4): limbs attached to the axis below the prune height die at t. The
        // prune height is the forge's bole top (where today's forge starts its limbs) ramped from 0 for saplings, so the
        // mature shape keeps the forge look.
        for (auto& nd : nodes) nd.children.clear();
        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].parent >= 0) nodes[size_t(nodes[i].parent)].children.push_back(int(i));
        {
            std::vector<double> reachY(nodes.size(), -1e300);
            for (size_t k = nodes.size(); k-- > 0;) {
                if (nodes[k].death <= t || nodes[k].root) continue;
                reachY[k] = std::max(reachY[k], nodes[k].pos.y);
                if (nodes[k].parent >= 0) reachY[size_t(nodes[k].parent)] = std::max(reachY[size_t(nodes[k].parent)], reachY[k]);
            }
            for (auto& nd : nodes) nd.trunk = false;   // the axis is recomputed fresh each step (not sticky)
            for (int stem : stems) {
                int cur = stem;
                for (;;) {
                    nodes[size_t(cur)].trunk = true;
                    int best = -1;
                    for (int c : nodes[size_t(cur)].children)
                        if (!nodes[size_t(c)].root && nodes[size_t(c)].death > t && (best < 0 || reachY[size_t(c)] > reachY[size_t(best)])) best = c;
                    if (best < 0) break;
                    cur = best;
                }
            }
        }
        if (!shrub) {
            const double Bp = bFrac * std::max(0.0, fp.crownCenter.y - fp.canopyH);
            sk->pruneY.push_back(Bp);
            for (size_t i = 0; i < nodes.size(); ++i) {
                if (!nodes[i].trunk || nodes[i].pos.y >= Bp) continue;
                for (int c : nodes[i].children) {
                    if (nodes[size_t(c)].trunk || nodes[size_t(c)].death <= t) continue;
                    std::vector<int> stack{c};
                    while (!stack.empty()) {
                        const int k = stack.back();
                        stack.pop_back();
                        if (nodes[size_t(k)].death > t) nodes[size_t(k)].death = t;
                        for (int g : nodes[size_t(k)].children) stack.push_back(g);
                    }
                }
            }
        } else {
            sk->pruneY.push_back(0.0);
        }
    }
    for (auto& nd : nodes) nd.children.clear();
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].parent >= 0) nodes[size_t(nodes[i].parent)].children.push_back(int(i));

    // ---- old-age dieback (§2.7): a hashed quarter of the limbs die in the last 15 % of this individual's life
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!nodes[i].trunk) continue;
        for (int c : nodes[i].children) {
            if (nodes[size_t(c)].trunk || nodes[size_t(c)].death < 1e299) continue;
            if (nodeHash01(seed, size_t(c), 0xD1EBu) >= 0.25) continue;
            const double td = sk->lifespan * (0.85 + 0.14 * nodeHash01(seed, size_t(c), 0xD1EAu));
            std::vector<int> stack{c};
            while (!stack.empty()) {
                const int k = stack.back();
                stack.pop_back();
                if (nodes[size_t(k)].birth < td) nodes[size_t(k)].death = std::min(nodes[size_t(k)].death, td);
                else nodes[size_t(k)].death = nodes[size_t(k)].birth;   // never alive
                for (int g : nodes[size_t(k)].children) stack.push_back(g);
            }
        }
    }

    // ---- root spurs (forge add_roots, at the final size); spur node j is born when the plant reaches (j+1)/n of
    // its final height, so young plants have short spurs and wood stays nested
    {
        ForgeParams fp;
        speciesForgeParams(s, std::max(heightAt(s, sk->stageAges.back()), 0.3), fp);
        const int rc = rng.randint(fp.rootCountMin, fp.rootCountMax);
        for (int k = 0; k < rc; ++k) {
            const double ang = 2 * kPi * (k + rng.uniform(-0.35, 0.35)) / rc;
            const double dx = std::cos(ang), dz = std::sin(ang);
            double px = 0, pz = 0;
            int parent = stems[0];
            const int n = rng.randint(fp.rootLenMin, fp.rootLenMax);
            const double rr = rng.uniform(0.7, 1.0);
            for (int j = 0; j < n; ++j) {
                const double tt = double(j + 1) / n;
                const double wob = rng.uniform(-0.25, 0.25);
                px += (dx + wob) * fp.step * fp.rootSpread;
                pz += (dz - wob) * fp.step * fp.rootSpread;
                SkelNode nd;
                nd.pos = {px, -tt * rng.uniform(0.05, 0.3), pz};
                nd.parent = parent;
                nd.root = true;
                nd.birth = ageAtHeightFraction(s, std::min(0.999, tt * heightAt(s, sk->stageAges.back()) / std::max(1e-6, s.hmax)));
                // the spur's relative radius rides in .death's place? no -- kept in a side table below
                parent = int(nodes.size());
                nodes.push_back(nd);
                nodes[size_t(nd.parent)].children.push_back(parent);
                (void)rr;
            }
        }
    }

    // ---- radii per stage: pipe model over the alive nodes, mapped to R(a); never shrinking (§2.2)
    sk->radius.assign(kStages, std::vector<float>(nodes.size(), 0.0f));
    std::vector<double> pipe(nodes.size());
    for (int st = 0; st < kStages; ++st) {
        const double t = sk->stageAges[size_t(st)];
        ForgeParams fp;
        speciesForgeParams(s, std::max(heightAt(s, t), 0.3), fp);
        for (size_t k = nodes.size(); k-- > 0;) {
            if (!sk->aliveAt(k, t) || nodes[k].root) { pipe[k] = 0; continue; }
            double sum = 0;
            for (int c : nodes[k].children)
                if (!nodes[size_t(c)].root && pipe[size_t(c)] > 0) sum += std::pow(pipe[size_t(c)], fp.murrayN);
            pipe[k] = sum > 0 ? std::pow(sum, 1.0 / fp.murrayN) : kRMin;
        }
        double rootPipe = kRMin + 1e-6;
        for (int sNode : stems) rootPipe = std::max(rootPipe, pipe[size_t(sNode)]);
        const double R = std::max(trunkR(s, t), kRMin);
        const double span = rootPipe - kRMin;
        const double scale = span > 1e-6 ? (R - kRMin) / span : 1.0;
        const double fh = fp.rootFlareH * (std::max(heightAt(s, t), 0.3) / std::max(0.3, heightAt(s, t)));
        for (size_t k = 0; k < nodes.size(); ++k) {
            double r = 0;
            if (nodes[k].root) {
                if (sk->aliveAt(k, t)) {
                    // spur: thick at the trunk, tapering (forge: base_r x U(0.7,1) x (1 - 0.8 t)); position along
                    // the spur from its order in the chain
                    int depth = 0;
                    for (int q = nodes[k].parent; q >= 0 && nodes[size_t(q)].root; q = nodes[size_t(q)].parent) ++depth;
                    r = std::max(kRMin, R * fp.rootFlare * 0.85 * (1.0 - 0.8 * (depth + 1) / 4.0));
                }
            } else if (pipe[k] > 0) {
                r = std::max(kRMin, kRMin + (pipe[k] - kRMin) * scale);
                const double y = nodes[k].pos.y;
                if (nodes[k].trunk && y >= 0 && y < fh) r *= 1.0 + (fp.rootFlare - 1.0) * std::pow(1.0 - y / fh, 1.5);
            }
            if (st > 0 && r > 0) r = std::max(r, double(sk->radius[size_t(st - 1)][k]));   // wood never shrinks
            sk->radius[size_t(st)][k] = float(r);
        }
    }
    return sk;
}

std::shared_ptr<const PlantSkeleton> plantSkeleton(const FloraSpecies& s, uint64_t seed) {
    struct Slot { std::shared_ptr<const PlantSkeleton> v; bool ready = false; };
    static std::mutex mu;
    static std::condition_variable cv;
    static std::map<std::pair<std::string, uint64_t>, std::shared_ptr<Slot>> cache;
    static std::deque<std::pair<std::string, uint64_t>> order;
    // keyed by (species, seed, generator version, species-table version): node ids are stable per that key (§2.3)
    const auto key = std::make_pair(s.id + ":v" + std::to_string(kFloraGeneratorVersion) + ":t" +
                                        std::to_string(s.tableVersion) + ":h" + std::to_string(s.tableHash), seed);
    std::shared_ptr<Slot> slot;
    {
        std::unique_lock<std::mutex> lk(mu);
        auto it = cache.find(key);
        if (it != cache.end()) {
            slot = it->second;
            cv.wait(lk, [&] { return slot->ready; });
            return slot->v;
        }
        slot = std::make_shared<Slot>();
        cache[key] = slot;
        order.push_back(key);
        while (order.size() > 4096) { cache.erase(order.front()); order.pop_front(); }
    }
    auto v = growPlantSkeleton(s, seed);
    {
        std::lock_guard<std::mutex> lk(mu);
        slot->v = v;
        slot->ready = true;
    }
    cv.notify_all();
    return v;
}

// ===================================================================================== rasterization
namespace {

struct Builder {
    Canvas cv;
    ForgedPlant out;
    std::map<std::string, uint8_t> ids;
    uint8_t id(const std::string& n) {
        auto it = ids.find(n);
        if (it != ids.end()) return it->second;
        const uint8_t v = uint8_t(out.palette.size());
        out.palette.push_back(n);
        ids.emplace(n, v);
        return v;
    }
    void init(glm::dvec3 minM, glm::dvec3 maxM) {
        cv.init(glm::ivec3(glm::floor(minM * 8.0)) - 6, glm::ivec3(glm::ceil(maxM * 8.0)) + 6);
    }
    // Rasterized radius floor kRasterMin: a capsule catches the cells whose centres lie within r + 0.15 cell of its
    // axis, and only r >= sqrt(3)/2 - 0.15 cell (0.0895 m) makes every axis direction yield a 6-connected chain. The
    // model's pipe radii keep r_min = 1/16 m (§2.2); this floor is only how thin wood is drawn (red:
    // docs/evidence/flora/p1b_red_stranded.txt -- 55 stranded-cell failures across 20 species at 1/16 m).
    static constexpr double kRasterMin = 0.09;
    void cap(glm::dvec3 a, glm::dvec3 b, double ra, double rb, const std::string& m, bool over = true) {
        capsule(cv, a * 8.0, b * 8.0, std::max(ra, kRasterMin) * 8.0, std::max(rb, kRasterMin) * 8.0, 1, id(m), over);
    }
    void sph(glm::dvec3 c, double r, int vs, const std::string& m, bool over) { sphere(cv, c * 8.0, r * 8.0, vs, id(m), over); }
    void ell(glm::dvec3 c, glm::dvec3 r, const std::string& m, bool over) { ellipsoid(cv, c * 8.0, r * 8.0, id(m), over); }
    // ground clip (y < 0), keep what is 6-connected to the seed cells, crop (the shared fast finisher)
    ForgedPlant finish(bool clip, const std::vector<glm::ivec3>& seeds, const std::vector<std::string>& woodNames) {
        std::vector<char> wood(out.palette.size(), 0);
        for (size_t i = 0; i < out.palette.size(); ++i)
            wood[i] = std::find(woodNames.begin(), woodNames.end(), out.palette[i]) != woodNames.end();
        return finishCanvas(cv, out.palette, seeds, clip, wood);
    }
};

// The skeleton step whose age is the latest at or before `age` (a seedling younger than the first step shows step 0).
int stageIndexOf(const PlantSkeleton& sk, double age) {
    int st = 0;
    for (size_t i = 0; i < sk.stageAges.size(); ++i)
        if (age >= sk.stageAges[i]) st = int(i);
    return st;
}

ForgedPlant treePlant(const FloraSpecies& s, const PlantRequest& r) {
    const auto sk = plantSkeleton(s, r.seed);
    // SEEDLING form, below the first skeleton stage at least 1.5 m tall (the forge's minimum step and kill distances,
    // 0.5 / 0.8 m, cannot shape a smaller plant): that stage's own main axis -- same node positions, radii no larger
    // than that stage's -- cleared above the seedling's height, plus a leaf tuft. Its wood is therefore a subset of the
    // first skeleton stage's (nested across the switch) and the plant never shrinks when it graduates.
    {
        size_t first = 0;
        while (first + 1 < sk->stageAges.size() && heightAt(s, sk->stageAges[first]) < 1.5) ++first;
        if (r.age < sk->stageAges[first] && r.onlyNodesAliveAt < 0) {
            const double tFirst = sk->stageAges[first];
            const auto& N = sk->nodes;
            const auto& radF = sk->radius[first];
            std::vector<double> reach(N.size(), -1e300);
            for (size_t k = N.size(); k-- > 0;) {
                if (!sk->aliveAt(k, tFirst) || N[k].root) continue;
                reach[k] = std::max(reach[k], N[k].pos.y);
                if (N[k].parent >= 0) reach[size_t(N[k].parent)] = std::max(reach[size_t(N[k].parent)], reach[k]);
            }
            std::vector<int> axis{0};
            for (int cur = 0;;) {
                int best = -1;
                for (int c : N[size_t(cur)].children)
                    if (sk->aliveAt(size_t(c), tFirst) && !N[size_t(c)].root && (best < 0 || reach[size_t(c)] > reach[size_t(best)])) best = c;
                if (best < 0) break;
                axis.push_back(best);
                cur = best;
            }
            double axisTop = 0;
            for (int a : axis) axisTop = std::max(axisTop, N[size_t(a)].pos.y);
            // the drawn height: the modelled height, but never above the first stage's own axis (nesting)
            const double H = std::min(heightAt(s, r.age), axisTop);
            ForgeParams fp;
            speciesForgeParams(s, std::max(H, 0.3), fp);
            const int ds = r.decayStage;
            const double snap = H * sk->snapFrac;
            double top = H;
            if (ds >= 6) top = std::min(top, snap);
            if (ds >= 7) top = std::min(top, std::min(std::clamp(0.05 * H, 0.5, 1.5), snap));
            const std::string wood = ds >= 5 ? "LogWeathered" : fp.logMat;
            const double rSeed = std::max(trunkR(s, r.age), kRMin);
            Builder b;
            b.init(glm::dvec3(-2.0, -0.5, -2.0) + glm::dvec3(N[0].pos.x, 0, N[0].pos.z),
                   glm::dvec3(2.0, H + 1.5, 2.0) + glm::dvec3(N[0].pos.x, 0, N[0].pos.z));
            glm::dvec3 tip = N[0].pos;
            for (size_t i = 1; i < axis.size(); ++i) {
                const size_t a0 = size_t(axis[i - 1]), a1 = size_t(axis[i]);
                if (N[a0].pos.y >= top) break;
                b.cap(N[a0].pos, N[a1].pos, std::min(rSeed, double(radF[a0])), std::min(rSeed, double(radF[a1])), wood);
                tip = N[a1].pos;
                if (N[a1].pos.y >= top) {   // the point on this segment at height `top`
                    const double f = (top - N[a0].pos.y) / std::max(1e-9, N[a1].pos.y - N[a0].pos.y);
                    tip = N[a0].pos + (N[a1].pos - N[a0].pos) * f;
                }
            }
            const int cutCell = int(std::ceil(top * 8.0));
            for (int x = b.cv.lo.x; x < b.cv.lo.x + b.cv.dim.x; ++x)
                for (int y = std::max(cutCell, b.cv.lo.y); y < b.cv.lo.y + b.cv.dim.y; ++y)
                    for (int z = b.cv.lo.z; z < b.cv.lo.z + b.cv.dim.z; ++z) b.cv.at(x, y, z) = 0;
            const double tuft = std::min(0.3, H / 3.0);
            if (!fp.leafMat.empty() && ds <= 1 && H >= 0.25)
                b.sph(tip - glm::dvec3(0, tuft, 0), tuft, 1, ds == 1 ? "LeafAutumn" : fp.leafMat, false);
            return b.finish(true, {glm::ivec3(glm::floor(N[0].pos * 8.0))}, {fp.logMat, "LogWeathered"});
        }
    }
    const int st = stageIndexOf(*sk, r.age);
    const double tStage = sk->stageAges[size_t(st)];
    // the shape age: the stage's own age (age is quantized into stages, §2.4); the seedling shows stage 0
    const double age = std::max(r.age, 0.0);
    const auto& rad = sk->radius[size_t(st)];
    ForgeParams fp;
    speciesForgeParams(s, std::max(heightAt(s, tStage), 0.3), fp);
    const int leafRes = r.leafRes > 0 ? r.leafRes : fp.leafRes;
    const int ds = r.decayStage;
    std::string logMat = fp.logMat == "enchanted_log" ? "enchanted_bark" : fp.logMat;
    if (ds >= 5) logMat = "LogWeathered";
    // §3.10 (phase 2b): limbs thinner than kTwigR are TWIG -- the bark's passable twin (same texture layers, textureOf).
    // A twig never overwrites log (drawn without `over`), so every cell any thick limb covers stays solid.
    static const std::pair<const char*, const char*> kTwigOf[] = {
        {"Log", "Twig"}, {"LogBirch", "TwigBirch"}, {"LogSpruce", "TwigSpruce"}, {"LogPine", "TwigPine"},
        {"LogJungle", "TwigJungle"}, {"LogRedwood", "TwigRedwood"}, {"LogWeathered", "TwigWeathered"},
        {"enchanted_bark", "TwigEnchanted"}};
    std::string twigMat;
    for (const auto& [l, t] : kTwigOf)
        if (logMat == l) twigMat = t;
    constexpr double kTwigR = 0.1;   // ART-DIRECTION: the raster-floor class (1-2 voxel limbs a body would snag on)
    std::string leafMat = r.leafMatOverride.empty() ? fp.leafMat : r.leafMatOverride;
    if (ds == 1 && !leafMat.empty()) leafMat = "LeafAutumn";
    const double Hs = heightAt(s, tStage);
    const double R = std::max(trunkR(s, tStage), kRMin);
    const double snapY = r.snapHeightM > 0 ? r.snapHeightM : Hs * sk->snapFrac;
    // ART-DIRECTION: the stump a snag shortens to; never above the snap cut (a decay stage never adds wood)
    const double stumpY = std::min(std::clamp(0.05 * Hs, 0.5, 1.5), snapY);
    // nodes visible at this decay stage
    const auto& nodes = sk->nodes;
    std::vector<char> keep(nodes.size(), 0);
    for (size_t i = 0; i < nodes.size(); ++i) {
        bool alive = sk->aliveAt(i, tStage) && rad[i] > 0;
        if (r.onlyNodesAliveAt >= 0) {
            const int stB = stageIndexOf(*sk, r.onlyNodesAliveAt);
            alive = alive && sk->aliveAt(i, sk->stageAges[size_t(stB)]) && sk->radius[size_t(stB)][i] > 0;
        }
        if (!alive) continue;
        bool k = true;
        if (ds >= 3 && rad[i] < 0.1 && !nodes[i].trunk && !nodes[i].root) k = false;          // twigs gone
        if (ds >= 4 && rad[i] < 0.25 * R && !nodes[i].trunk && !nodes[i].root) k = false;     // small limbs gone
        keep[i] = k;
    }
    // top snap / stump: drop every node above the cut, with its subtree
    if (ds >= 6) {
        const double cut = ds >= 7 ? stumpY : snapY;
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (!keep[i] || nodes[i].root) continue;
            if (nodes[i].pos.y > cut) {
                std::vector<int> stack{int(i)};
                while (!stack.empty()) {
                    const int q = stack.back();
                    stack.pop_back();
                    keep[size_t(q)] = 0;
                    for (int c : nodes[size_t(q)].children) stack.push_back(c);
                }
            }
        }
    }
    // §3.2 (phase 3.4): a severed node's subtree is gone (the part beyond the cut fell as debris)
    for (int sv : r.severed) {
        if (sv < 0 || size_t(sv) >= nodes.size()) continue;
        std::vector<int> stack{sv};
        while (!stack.empty()) {
            const int q = stack.back();
            stack.pop_back();
            keep[size_t(q)] = 0;
            for (int c : nodes[size_t(q)].children) stack.push_back(c);
        }
    }
    // bounds
    glm::dvec3 mn(1e300), mx(-1e300);
    const double leafReach = fp.leafR * 1.15 + 2.0 * leafRes / 8.0 + 0.25;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!keep[i]) continue;
        const double e = std::max(double(rad[i]) + 0.4, leafReach);
        mn = glm::min(mn, nodes[i].pos - e);
        mx = glm::max(mx, nodes[i].pos + e);
    }
    Builder b;
    if (mn.x > mx.x) return {};
    b.init(mn, mx);
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!keep[i] || nodes[i].parent < 0 || !keep[size_t(nodes[i].parent)]) continue;
        const size_t p = size_t(nodes[i].parent);
        glm::dvec3 tip = nodes[i].pos;
        if (ds >= 6 && !nodes[i].root) {
            const double cut = ds >= 7 ? stumpY : snapY;
            if (tip.y > cut) continue;
        }
        const bool twig = !twigMat.empty() && !nodes[i].root && std::max(rad[p], rad[i]) < kTwigR;
        if (twig) b.cap(nodes[p].pos, tip, rad[p], rad[i], twigMat, false);
        else b.cap(nodes[p].pos, tip, rad[p], rad[i], logMat);
    }
    // shrub stool: the stem bases joined at the ground
    if (s.form == GrowthForm::Shrub)
        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].parent < 0 && keep[i] && i > 0) b.cap(nodes[0].pos, nodes[i].pos, rad[0], rad[i], logMat);
    // leaves (stages 0..1 of decay only)
    if (!leafMat.empty() && ds <= 1 && r.onlyNodesAliveAt < 0) {
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (!keep[i] || nodes[i].root) continue;
            if (rad[i] > fp.leafBelowR) continue;
            bool hasLiveChild = false;
            for (int c : nodes[i].children) if (keep[size_t(c)] && !nodes[size_t(c)].root) { hasLiveChild = true; break; }
            if (hasLiveChild && nodeHash01(r.seed, i, 0x1EAFu) > fp.leafDensity) continue;
            // §3.2: a removed leaf cluster (broken leaves follow the node, so the hole follows growth)
            if (std::find(r.removedLeafClusters.begin(), r.removedLeafClusters.end(), int(i)) != r.removedLeafClusters.end())
                continue;
            const double lr = fp.leafR * (0.7 + 0.45 * nodeHash01(r.seed, i, 0x1EA2u));
            b.sph(nodes[i].pos, lr, leafRes, leafMat, false);
        }
    }
    // fruit clusters past the fruiting age (§2.6: visual only, no harvest), alive plants only: a hashed tenth of
    // the leaf-bearing twig tips carry a one-voxel fruit (ART-DIRECTION: fraction and material)
    if (s.fruitingAgeYr > 0 && tStage >= s.fruitingAgeYr && ds == 0 && r.onlyNodesAliveAt < 0 && !leafMat.empty()) {
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (!keep[i] || nodes[i].root || rad[i] > fp.leafBelowR || !nodes[i].children.empty()) continue;
            if (nodeHash01(r.seed, i, 0xF417u) >= 0.1) continue;
            b.sph(nodes[i].pos - glm::dvec3(0, fp.leafR * 0.8, 0), 0.0625, 1, "Fruit", true);
        }
    }
    (void)age;
    std::vector<glm::ivec3> seeds;
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].parent < 0 && keep[i]) seeds.push_back(glm::ivec3(glm::floor(nodes[i].pos * 8.0)));
    ForgedPlant out = b.finish(true, seeds, {logMat, "LogWeathered", twigMat, "TwigWeathered"});
    out.nodes = nodes.size();
    return out;
}

// ---- palm: a crooked unbranched trunk (constant diameter) to H(a) plus a frond crown (§2.6)
ForgedPlant palmPlant(const FloraSpecies& s, const PlantRequest& r) {
    const double H = std::max(heightAt(s, r.age), 0.3);
    ForgeParams fp;
    speciesForgeParams(s, H, fp);
    Rng rng(floraHash(r.seed, 0xBA1Au));
    const double tr = std::max(kRMin, 0.5 * sEff(s) * trunkDiameterGroundedAt(s, r.age));
    const int ds = r.decayStage;
    const std::string wood = ds >= 5 ? "LogWeathered" : fp.logMat;
    // the trunk: final-shape polyline (crook walk), drawn up to H(a) -- positions are fixed, so wood stays nested
    const double Hfinal = std::max(heightAt(s, s.maxLifespanYr), H);
    std::vector<glm::dvec3> pts{{0, 0, 0}};
    double dvx = 0, dvz = 0, y = 0;
    const double step = 0.5;
    while (y < Hfinal) {
        y += step;
        dvx = dvx * 0.82 + rng.uniform(-fp.crook, fp.crook) * step * 0.5;
        dvz = dvz * 0.82 + rng.uniform(-fp.crook, fp.crook) * step * 0.5;
        pts.push_back({pts.back().x + dvx, y, pts.back().z + dvz});
    }
    double top = H;
    if (ds >= 6) top = std::min(top, r.snapHeightM > 0 ? r.snapHeightM : H * (0.5 + 0.3 * floraHash01(r.seed, 0x5A4Bu)));
    if (ds >= 7) top = std::min(top, 1.0);
    // apex = the trunk point at height `top`
    glm::dvec3 apex(0.0);
    for (size_t i = 1; i < pts.size(); ++i)
        if (pts[i].y >= top) {
            const double f = (top - pts[i - 1].y) / (pts[i].y - pts[i - 1].y);
            apex = pts[i - 1] + (pts[i] - pts[i - 1]) * f;
            break;
        }
    const double frondLen = std::max(0.5, std::min(fp.frondLen, 0.75 * H + 0.5));
    Builder b;
    b.init(glm::dvec3(-frondLen - 1.5, -0.5, -frondLen - 1.5) + glm::dvec3(apex.x, 0, apex.z),
           glm::dvec3(frondLen + 1.5, std::max(top, H) + frondLen + 1.0, frondLen + 1.5) + glm::dvec3(apex.x, 0, apex.z));
    const double flareR = tr * fp.rootFlare;
    // the trunk is drawn UNCUT to the plant's height H, then every cell above the cut is cleared: a decay cut is a
    // subset of the uncut trunk by construction (a cut capsule's end cap poked past the flare taper)
    for (size_t i = 1; i < pts.size() && pts[i - 1].y < H; ++i) {
        const glm::dvec3 a = pts[i - 1], cFull = pts[i];
        const double ra = a.y < 1.0 ? flareR + (tr - flareR) * a.y : tr;
        const double rcFull = cFull.y < 1.0 ? flareR + (tr - flareR) * cFull.y : tr;
        glm::dvec3 c = cFull;
        double rc = rcFull;
        if (cFull.y > H) {
            const double f = (H - a.y) / std::max(1e-9, cFull.y - a.y);
            c = a + (cFull - a) * f;
            rc = ra + (rcFull - ra) * f;
        }
        b.cap(a, c, ra, rc, wood);
    }
    if (top < H) {
        const int cutCell = int(std::ceil(top * 8.0));
        for (int x = b.cv.lo.x; x < b.cv.lo.x + b.cv.dim.x; ++x)
            for (int y = std::max(cutCell, b.cv.lo.y); y < b.cv.lo.y + b.cv.dim.y; ++y)
                for (int z = b.cv.lo.z; z < b.cv.lo.z + b.cv.dim.z; ++z) b.cv.at(x, y, z) = 0;
    }
    if (ds <= 2) {
        const std::string fm = ds == 1 ? "LeafAutumn" : fp.frondMat;
        const int count = rng.randint(fp.frondsMin, fp.frondsMax);
        for (int k = 0; k < count; ++k) {
            const double ang = 2 * kPi * (k + rng.uniform(-0.3, 0.3)) / fp.frondsMax;
            const double dx = std::cos(ang), dz = std::sin(ang);
            const double elev = rng.uniform(0.55, 0.95);
            glm::dvec3 p = apex;
            const int nseg = std::max(3, int(frondLen / 0.5));
            const double rr = fp.frondR * rng.uniform(0.8, 1.1);
            const double segLen = frondLen / nseg;
            for (int sgi = 0; sgi < nseg; ++sgi) {
                const double t = double(sgi + 1) / nseg;
                const double e = std::max(elev - t * t * 2.1, -1.2);
                const glm::dvec3 q = p + glm::dvec3(dx * std::cos(e), std::sin(e), dz * std::cos(e)) * segLen;
                if (ds < 2) b.cap(p, q, std::max(kRMin, rr * (1 - 0.75 * (t - 1.0 / nseg))), std::max(kRMin, rr * (1 - 0.75 * t)), fm, false);
                p = q;
            }
        }
    }
    ForgedPlant out = b.finish(true, {{0, 0, 0}}, {wood, "LogWeathered"});
    return out;
}

double sizeFrac(const FloraSpecies& s, double age) {
    const double h = heightAt(s, age);
    return s.hmax > 0 ? std::clamp(h / s.hmax, 0.05, 1.0) : 1.0;
}

ForgedPlant herbPlant(const FloraSpecies& s, const PlantRequest& r) {
    const double H = std::max(heightAt(s, r.age), 0.125);
    Rng rng(floraHash(r.seed, 0x4E2Bu));
    const bool wilt = r.decayStage >= 1;
    Builder b;
    b.init(glm::dvec3(-H - 1, -0.5, -H - 1), glm::dvec3(H + 1, H + 1, H + 1));
    if (s.subform == "stalk") {
        // rosette (year 1) + a flowering spike from year 2 (foxglove: biennial)
        const double rosette = s.extra.count("rosette_leaf_m") ? s.extra.at("rosette_leaf_m") : 0.3;
        const std::string leaf = wilt ? "LeafAutumn" : "Leaf";
        const int nl = 5 + rng.randint(0, 3);
        for (int k = 0; k < nl; ++k) {
            const double ang = 2 * kPi * (k + rng.uniform(-0.3, 0.3)) / nl;
            const double L = rosette * std::min(1.0, 0.3 + r.age);
            b.cap({0.0625, 0.0625, 0.0625}, {0.0625 + L * std::cos(ang), 0.0625, 0.0625 + L * std::sin(ang)}, kRMin, kRMin, leaf);
        }
        if (r.age >= 1.0) {
            const double spike = H;
            // one-voxel stalks run along cell CENTRES (0.0625 m): an axis on a cell corner catches no cell centre
            b.cap({0.0625, 0, 0.0625}, {0.0625, spike, 0.0625}, kRMin, kRMin, leaf);
            const std::string fl = wilt ? "LeafAutumn" : "FlowerPurple";
            for (double y = spike * 0.55; y < spike; y += 0.125)
                b.cap({0.0625, y, 0.0625}, {0.1875, y - 0.06, 0.0625}, kRMin, kRMin, fl, true);
        }
    } else {
        // fronds: arching arcs from the crown (bracken, ferns)
        const std::string m = wilt ? "LeafAutumn" : "Fern";
        const int n = 5 + rng.randint(0, 4);
        for (int k = 0; k < n; ++k) {
            const double ang = 2 * kPi * (k + rng.uniform(-0.3, 0.3)) / n;
            const double elev = rng.uniform(0.9, 1.3);
            glm::dvec3 p(0.0625, 0.0, 0.0625);
            const int nseg = 6;
            const double segLen = H / nseg * 1.1;
            for (int sgi = 0; sgi < nseg; ++sgi) {
                const double t = double(sgi + 1) / nseg;
                const double e = std::max(elev - t * t * 1.6, -0.6);
                const glm::dvec3 q = p + glm::dvec3(std::cos(ang) * std::cos(e), std::sin(e), std::sin(ang) * std::cos(e)) * segLen;
                b.cap(p, q, kRMin, kRMin, m);
                p = q;
            }
        }
    }
    return b.finish(true, {{0, 0, 0}, {-1, 0, 0}, {0, 0, -1}, {-1, 0, -1}}, {});
}

ForgedPlant fungusPlant(const FloraSpecies& s, const PlantRequest& r) {
    const double f = sizeFrac(s, r.age);
    const double stemH = std::max(0.125, (s.extra.count("stem_height_m") ? s.extra.at("stem_height_m") : 0.135) * f);
    const double capR = std::max(0.0625, 0.5 * (s.extra.count("cap_diameter_m") ? s.extra.at("cap_diameter_m") : 0.125) * f);
    const bool wilt = r.decayStage >= 1;
    Builder b;
    b.init(glm::dvec3(-capR - 1, -0.5, -capR - 1), glm::dvec3(capR + 1, stemH + capR + 1, capR + 1));
    b.cap({0.0625, 0, 0.0625}, {0.0625, stemH, 0.0625}, kRMin, kRMin, wilt ? "LeafAutumn" : "MushroomStem");
    b.ell({0.0625, stemH + 0.03, 0.0625}, {capR, std::max(0.0625, capR * 0.4), capR}, wilt ? "LeafAutumn" : "MushroomCap", true);
    return b.finish(true, {{0, 0, 0}}, {});
}

ForgedPlant succulentPlant(const FloraSpecies& s, const PlantRequest& r) {
    const double H = std::max(heightAt(s, r.age), 0.125);
    Rng rng(floraHash(r.seed, 0xCAC7u));
    const int ds = r.decayStage;
    if (ds >= 7) return {};                                     // a succulent collapses, then is gone
    const bool collapse = ds >= 4;
    Builder b;
    if (s.subform == "pad") {
        // a branching chain of flat pads (prickly pear); tier count grows with height, pads born in tier order
        const double padL = 0.5 * (s.extra.count("pad_length_m") ? s.extra.at("pad_length_m") : 0.45);
        const double padW = 0.15;                              // ART-DIRECTION: wider than the cited 6-12 cm, so it reads
        b.init(glm::dvec3(-H - 1, -0.5, -H - 1), glm::dvec3(H + 1, H + 1, H + 1));
        struct Pad { glm::dvec3 base, dir; };
        std::vector<Pad> tier{{{0, 0, 0}, {0, 1, 0}}};
        const int tiers = std::max(1, int(H / (2 * padL * 0.85)));
        for (int t = 0; t < tiers; ++t) {
            std::vector<Pad> next;
            for (const auto& p : tier) {
                const glm::dvec3 c = p.base + p.dir * padL;
                const double yaw = rng.uniform(0, kPi);
                const glm::dvec3 ax(std::cos(yaw), 0, std::sin(yaw));
                // a pad = a flat ellipse long along dir, wide along ax, one voxel thick: a fan of parallel capsules
                // (each with the raster radius floor, so the pad is 6-connected whatever its tilt)
                for (double v = -padW; v <= padW + 1e-9; v += 0.0625) {
                    const double half = padL * std::sqrt(std::max(0.0, 1.0 - (v * v) / (padW * padW)));
                    const glm::dvec3 o = c + ax * v;
                    b.cap(o - p.dir * half, o + p.dir * half, 0.0, 0.0, collapse ? "LeafAutumn" : "CactusPad");
                }
                const int kids = 1 + (rng.random() < 0.6 ? 1 : 0);
                for (int k = 0; k < kids; ++k) {
                    const double tilt = rng.uniform(-0.6, 0.6);
                    next.push_back({c + p.dir * padL * 0.9, norm3(p.dir + ax * tilt)});
                }
            }
            tier = std::move(next);
        }
        return b.finish(true, {{0, 0, 0}, {-1, 0, 0}, {0, 0, -1}, {-1, 0, -1}}, {});
    }
    if (s.subform == "barrel") {
        const double d = s.constantDiameterM > 0 ? s.constantDiameterM : 0.35;
        const double rad = 0.5 * d * std::min(1.0, 0.3 + H / 0.75);
        b.init(glm::dvec3(-rad - 1, -0.5, -rad - 1), glm::dvec3(rad + 1, H + 1, rad + 1));
        const std::string m = collapse ? "LeafAutumn" : "Cactus";
        b.ell({0, H * 0.5 - 0.125, 0}, {rad, H * 0.5 + 0.125, rad}, m, true);   // sunk one cell: sits on the ground
        // ribs: shallow grooves every other sector (subtractive)
        for (int x = b.cv.lo.x; x < b.cv.lo.x + b.cv.dim.x; ++x)
            for (int y = b.cv.lo.y; y < b.cv.lo.y + b.cv.dim.y; ++y)
                for (int z = b.cv.lo.z; z < b.cv.lo.z + b.cv.dim.z; ++z) {
                    if (!b.cv.at(x, y, z)) continue;
                    const double ang = std::atan2(z + 0.5, x + 0.5);
                    const double rr = std::hypot(x + 0.5, z + 0.5) / 8.0;
                    if (rad * 8.0 >= 3.0 && rr * 8.0 > rad * 8.0 - 1.0 && int(std::floor((ang + kPi) / (2 * kPi) * 16)) % 2 == 0) b.cv.at(x, y, z) = 0;
                }
        return b.finish(true, {{0, 0, 0}, {-1, 0, 0}, {0, 0, -1}, {-1, 0, -1}}, {});
    }
    // columnar (saguaro): a trunk to H(a) plus arms past the arm-onset height, polylines fixed (wood nested)
    const double sr = 0.5 * (s.constantDiameterM > 0 ? s.constantDiameterM : 0.45);
    const double onset = s.extra.count("arm_onset_height_m") ? s.extra.at("arm_onset_height_m") : 4.4;
    const double below = s.extra.count("arm_below_apex_m") ? s.extra.at("arm_below_apex_m") : 1.75;
    const double meanArms = s.extra.count("arm_count_adult") ? s.extra.at("arm_count_adult") : 3.0;
    const int arms = int(std::floor(floraHash01(r.seed, 0xA4A5u) * 2.0 * meanArms + 0.5));
    const double Hmax = std::max(heightAt(s, s.maxLifespanYr), H);
    double top = H;
    if (ds >= 6) top = std::min(top, H * 0.6);
    b.init(glm::dvec3(-3.5, -0.5, -3.5), glm::dvec3(3.5, top + 1, 3.5));
    const std::string m = collapse ? "LeafAutumn" : "Cactus";
    b.cap({0, 0, 0}, {0, top, 0}, sr * std::min(1.0, 0.4 + H / 3.0), sr * std::min(1.0, 0.4 + H / 3.0), m);
    for (int k = 0; k < arms && ds < 5; ++k) {
        const double startH = onset + 0.4 * k;                // the plant height at which arm k starts
        if (H < startH || Hmax < startH) continue;
        const double attachY = startH - below;
        const double grow = std::min(2.5, (H - startH) * 0.8);
        const double ang = 2 * kPi * floraHash01(r.seed, 0xA400u + k);
        const glm::dvec3 dir(std::cos(ang), 0, std::sin(ang));
        const double armR = sr * 0.75;
        const glm::dvec3 a0(0, attachY, 0), a1 = a0 + dir * (sr + 0.5) + glm::dvec3(0, 0.25, 0);
        if (attachY > top) continue;
        b.cap(a0, a1, armR, armR, m);
        if (grow > 0.05) b.cap(a1, a1 + glm::dvec3(0, grow, 0), armR, armR, m);
    }
    return b.finish(true, {{0, 0, 0}, {-1, 0, 0}, {0, 0, -1}, {-1, 0, -1}}, {});
}

ForgedPlant aquaticPlant(const FloraSpecies& s, const PlantRequest& r) {
    const double f = sizeFrac(s, r.age);
    const double depth = std::max(0.0, r.waterDepthM);
    Rng rng(floraHash(r.seed, 0xA9A7u));
    const bool wilt = r.decayStage >= 1;
    Builder b;
    const double H = std::max(0.25, heightAt(s, r.age));
    b.init(glm::dvec3(-2.5, -0.5, -2.5), glm::dvec3(2.5, std::max(H, depth) + 1.5, 2.5));
    if (s.subform == "floating") {
        // a rooted stem from the bed to the surface, then pads ON the surface (§2.6)
        const double spread = 0.5 * (s.extra.count("spread_m") ? s.extra.at("spread_m") : 1.5) * f;
        const double padR = 0.5 * (s.extra.count("pad_diameter_m") ? s.extra.at("pad_diameter_m") : 0.3);
        const int n = 3 + rng.randint(0, 4);
        for (int k = 0; k < n; ++k) {
            const double ang = 2 * kPi * (k + rng.uniform(-0.3, 0.3)) / n;
            const double d = spread * rng.uniform(0.2, 1.0);
            const glm::dvec3 top(d * std::cos(ang), depth, d * std::sin(ang));
            b.cap({0.0625, 0, 0.0625}, top, kRMin, kRMin, wilt ? "LeafAutumn" : "Pondweed");
            b.ell(top + glm::dvec3(0, 0.0625, 0), {padR, 0.0625, padR}, wilt ? "LeafAutumn" : "LilyPad", true);
        }
    } else if (s.subform == "submerged") {
        const double len = std::max(0.25, std::min(H, depth - 0.25));
        const int n = 3 + rng.randint(0, 3);
        const std::string m = wilt ? "LeafAutumn" : (s.id == "giant_kelp" ? "Kelp" : "Pondweed");
        for (int k = 0; k < n; ++k) {
            glm::dvec3 p(0.0625 + rng.uniform(-0.2, 0.2), 0, 0.0625 + rng.uniform(-0.2, 0.2));
            const int nseg = 6;
            for (int sgi = 0; sgi < nseg; ++sgi) {
                const glm::dvec3 q = p + glm::dvec3(rng.uniform(-0.1, 0.1), len / nseg, rng.uniform(-0.1, 0.1));
                b.cap(p, q, kRMin, kRMin, m);
                p = q;
            }
        }
        b.cap({0, 0, 0}, {0.125, 0, 0.125}, kRMin, kRMin, m);
    } else {
        // emergent: stalks from the bed, through and above the surface (reed, cattail)
        const int n = 12 + rng.randint(0, 8);
        const std::string m = wilt ? "LeafAutumn" : "Reed";
        for (int k = 0; k < n; ++k) {
            const double ang = rng.uniform(0, 2 * kPi), d = rng.uniform(0, 0.45);
            const double h = H * rng.uniform(0.75, 1.0);
            const glm::dvec3 base(d * std::cos(ang), 0, d * std::sin(ang));
            const glm::dvec3 tip = base + glm::dvec3(rng.uniform(-0.15, 0.15), h, rng.uniform(-0.15, 0.15));
            b.cap({0.0625, 0, 0.0625}, base, kRMin, kRMin, m);
            b.cap(base, tip, kRMin, kRMin, m);
            if (s.id == "cattail" && k % 2 == 0 && !wilt)
                b.cap(tip - glm::dvec3(0, 0.25, 0), tip - glm::dvec3(0, 0.05, 0), kRMin, kRMin, "CattailHead");
        }
    }
    return b.finish(true, {{0, 0, 0}}, {});
}

}  // namespace

// §3.2 (phase 3.4): the record's cuts on the drawn plant, any form. Fell: every cell at or above the cut height goes
// (the stump remains). Notch: a wedge from the stem at the notch height (+- kNotchHalfCells, ART-DIRECTION), on the side
// facing `dir`, to `fraction` of the stem's diameter measured in that band (the axis = the band's cells within 2 m of
// the stem column) -- a fraction < 1 always leaves a hinge, so the crown stays connected.
static void applyRecordedCuts(ForgedPlant& p, const PlantRequest& r) {
    constexpr int kNotchHalfCells = 2;
    auto cellAt = [&](int x, int y, int z) -> uint8_t& { return p.mat[p.idx({x, y, z})]; };
    if (r.cutHeightM >= 0) {
        const int cut = int(std::ceil(r.cutHeightM * 8.0));
        for (int x = 0; x < p.dim.x; ++x)
            for (int y = std::max(0, cut - p.origin.y); y < p.dim.y; ++y)
                for (int z = 0; z < p.dim.z; ++z) cellAt(x, y, z) = 0;
    }
    // §3.2: "A notched dead tree loses everything above its notch at decay stage 6, as a decay step" -- removed, no
    // debris (decay never spawns debris). The notch band itself goes with it: nothing stands at or above the notch.
    if (r.notch.has && r.notch.fraction > 0 && r.decayStage >= 6) {
        const int cut = int(std::floor(r.notch.height * 8.0));
        for (int x = 0; x < p.dim.x; ++x)
            for (int y = std::max(0, cut - p.origin.y); y < p.dim.y; ++y)
                for (int z = 0; z < p.dim.z; ++z) cellAt(x, y, z) = 0;
    }
    if (r.notch.has && r.notch.fraction > 0) {
        const int yc = int(std::floor(r.notch.height * 8.0));
        const int y0 = yc - kNotchHalfCells - p.origin.y, y1 = yc + kNotchHalfCells - p.origin.y;
        double sx = 0, sz = 0;
        int n = 0;
        for (int x = 0; x < p.dim.x; ++x)
            for (int y = std::max(0, y0); y < std::min(p.dim.y, y1); ++y)
                for (int z = 0; z < p.dim.z; ++z) {
                    if (!cellAt(x, y, z)) continue;
                    const double cx = x + p.origin.x + 0.5, cz = z + p.origin.z + 0.5;
                    if (cx * cx + cz * cz > 16.0 * 16.0) continue;   // 2 m of the stem column
                    sx += cx; sz += cz; ++n;
                }
        if (n) {
            const double ax = sx / n, az = sz / n;
            double R = 0;
            for (int x = 0; x < p.dim.x; ++x)
                for (int y = std::max(0, y0); y < std::min(p.dim.y, y1); ++y)
                    for (int z = 0; z < p.dim.z; ++z) {
                        if (!cellAt(x, y, z)) continue;
                        const double dx = x + p.origin.x + 0.5 - ax, dz = z + p.origin.z + 0.5 - az;
                        if ((x + p.origin.x + 0.5) * (x + p.origin.x + 0.5) + (z + p.origin.z + 0.5) * (z + p.origin.z + 0.5) > 256.0) continue;
                        R = std::max(R, std::sqrt(dx * dx + dz * dz));
                    }
            const double ux = std::cos(r.notch.dir), uz = std::sin(r.notch.dir);
            const double f = std::min(r.notch.fraction, 0.95);   // the hinge: a notch never severs the stem by itself
            const double keepBelow = R * (1.0 - 2.0 * f);        // carve cells deeper than this along dir
            for (int x = 0; x < p.dim.x; ++x)
                for (int y = std::max(0, y0); y < std::min(p.dim.y, y1); ++y)
                    for (int z = 0; z < p.dim.z; ++z) {
                        if (!cellAt(x, y, z)) continue;
                        const double dx = x + p.origin.x + 0.5 - ax, dz = z + p.origin.z + 0.5 - az;
                        if (dx * dx + dz * dz > (R + 0.5) * (R + 0.5)) continue;
                        if (dx * ux + dz * uz > keepBelow) cellAt(x, y, z) = 0;
                    }
        }
    }
    size_t cells = 0;
    for (uint8_t m : p.mat) cells += m != 0;
    p.cells = cells;
}

ForgedPlant floraPlant(const PlantRequest& r) {
    // Negative control: PHYXEL_FLORAMODEL_STUB=1 returns nothing (every FloraModel voxel test must fail).
    static const bool stub = [] {
        const char* e = std::getenv("PHYXEL_FLORAMODEL_STUB");
        return e && e[0] == '1';
    }();
    if (stub || !r.species || r.decayStage >= 8) return {};
    const FloraSpecies& s = *r.species;
    if (heightAt(s, r.age) < 0.125 && r.onlyNodesAliveAt < 0) return {};   // smaller than one voxel: nothing to draw
    if (s.form == GrowthForm::Aquatic) {
        // the species' depth band (§2.6): floating and submerged plants need water; nothing grows outside its band
        const bool needsWater = s.subform == "floating" || s.subform == "submerged";
        if (needsWater && r.waterDepthM <= 0.0) return {};
        if (s.depthMaxM > 0 && r.waterDepthM > s.depthMaxM) return {};
        if (s.depthMinM > 0 && r.waterDepthM < s.depthMinM) return {};
    }
    ForgedPlant out;
    switch (s.form) {
        case GrowthForm::Tree:
        case GrowthForm::Shrub: out = treePlant(s, r); break;
        case GrowthForm::Palm: out = palmPlant(s, r); break;
        case GrowthForm::Herb: out = r.decayStage >= 2 ? ForgedPlant{} : herbPlant(s, r); break;
        case GrowthForm::Fungus: out = r.decayStage >= 2 ? ForgedPlant{} : fungusPlant(s, r); break;
        case GrowthForm::Succulent: out = succulentPlant(s, r); break;
        case GrowthForm::Aquatic: out = r.decayStage >= 2 ? ForgedPlant{} : aquaticPlant(s, r); break;
    }
    if (out.cells && (r.cutHeightM >= 0 || r.notch.has)) applyRecordedCuts(out, r);
    return out;
}

PlantShape plantShapeAt(const FloraSpecies& s, uint64_t seed, double age) {
    PlantShape sh;
    sh.heightM = heightAt(s, age);
    sh.crownRadiusM = crownRadiusAt(s, age);
    sh.trunkDiameterM = 2.0 * std::max(trunkR(s, age), 0.0);
    sh.crownBaseM = crownBaseAt(s, age);
    sh.stage = growthStage(s, age);
    if (isTreeLike(s.form)) {
        const auto sk = plantSkeleton(s, seed);
        const int st = stageIndexOf(*sk, age);
        for (size_t i = 0; i < sk->nodes.size(); ++i)
            if (sk->aliveAt(i, sk->stageAges[size_t(st)])) ++sh.nodesAlive;
    }
    return sh;
}

std::vector<PlantGlowLight> plantGlowLights(const FloraSpecies& s, const ForgedPlant& plant, uint64_t seed, double age,
                                            int decayStage) {
    std::vector<PlantGlowLight> out;
    if (s.glow.maxLights <= 0 || s.glow.strength <= 0 || !plant.cells || decayStage < 0) return out;
    const double fade = decayStage >= 8 ? 0.0 : kFloraGlowDecayFade[decayStage];
    if (fade <= 0) return out;
    // the glow part's cells: a floraGlow material of the species' part (wood = wood + twig; leaf)
    auto& reg = MaterialRegistry::instance();
    std::vector<uint8_t> glowing(plant.palette.size(), 0);
    for (size_t m = 1; m < plant.palette.size(); ++m) {
        const MaterialDef* md = reg.getMaterial(plant.palette[m]);
        if (!md || !md->floraGlow) continue;
        const bool part = s.glow.part == "leaf" ? isFloraLeaf(plant.palette[m]) : isFloraWood(plant.palette[m]);
        glowing[m] = part ? 1 : 0;
    }
    std::vector<glm::dvec3> cells;
    for (int x = 0; x < plant.dim.x; ++x)
        for (int y = 0; y < plant.dim.y; ++y)
            for (int z = 0; z < plant.dim.z; ++z) {
                const uint8_t m = plant.mat[plant.idx({x, y, z})];
                if (m && glowing[m]) cells.push_back((glm::dvec3(glm::ivec3(x, y, z) + plant.origin) + 0.5) / 8.0);
            }
    if (cells.empty()) return out;
    // K clusters: one per ~256 glowing cells (a 1 m block's worth at a third full), at most maxLights
    const size_t K = std::min<size_t>(size_t(s.glow.maxLights), std::max<size_t>(1, cells.size() / 256));
    std::vector<glm::dvec3> ctr;
    for (size_t k = 0; k < K; ++k)   // seeds from the plant's own RNG stream (distinct cells)
        ctr.push_back(cells[size_t(floraHash(seed, 0x6107u + k) % cells.size())]);
    std::vector<size_t> owner(cells.size(), 0);
    for (int it = 0; it < 8; ++it) {   // Lloyd iterations: deterministic for a given plant
        std::vector<glm::dvec3> sum(K, glm::dvec3(0));
        std::vector<size_t> n(K, 0);
        for (size_t c = 0; c < cells.size(); ++c) {
            size_t best = 0;
            double bd = 1e300;
            for (size_t k = 0; k < K; ++k) {
                const glm::dvec3 d = cells[c] - ctr[k];
                const double dd = glm::dot(d, d);
                if (dd < bd) { bd = dd; best = k; }
            }
            owner[c] = best;
            sum[best] += cells[c];
            ++n[best];
        }
        for (size_t k = 0; k < K; ++k)
            if (n[k]) ctr[k] = sum[k] / double(n[k]);
    }
    const double hFinal = std::max(heightAt(s, s.maxLifespanYr), 0.1);
    const double growth = std::clamp(heightAt(s, age) / (0.5 * hFinal), 0.25, 1.0);
    std::vector<double> ext(K, 0.0);
    std::vector<size_t> cnt(K, 0);
    for (size_t c = 0; c < cells.size(); ++c) {
        ext[owner[c]] = std::max(ext[owner[c]], glm::length(cells[c] - ctr[owner[c]]));
        ++cnt[owner[c]];
    }
    for (size_t k = 0; k < K; ++k) {
        if (!cnt[k]) continue;
        PlantGlowLight l;
        l.pos = glm::vec3(ctr[k]);
        l.color = s.glow.color;
        l.intensity = float(s.glow.strength * growth * fade);
        l.radius = float(std::clamp(4.0 + 2.0 * ext[k], 4.0, 16.0));   // ART-DIRECTION: reach past the cluster
        out.push_back(l);
    }
    std::sort(out.begin(), out.end(), [](const PlantGlowLight& a, const PlantGlowLight& b) {
        if (a.pos.y != b.pos.y) return a.pos.y < b.pos.y;
        if (a.pos.x != b.pos.x) return a.pos.x < b.pos.x;
        return a.pos.z < b.pos.z;
    });
    return out;
}

}  // namespace Phyxel::Core::VoxFound
