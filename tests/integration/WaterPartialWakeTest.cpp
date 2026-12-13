// WaterCore 26.31 (c) THE PARTIAL WAKE - gate, red first. Needs a Vulkan device: the fixture GTEST_SKIPs without one.
//
// A disturbance woke the whole volume and every pass stepped every stored brick. With the partial wake a brick column (8 x 8
// cells) that passes the volume's own sleep test, more than kPartialWakeMargin columns from any moving one, FREEZES: it is not
// stepped and is a wall to the awake columns (closed faces, no pressure read from it). The look must not change: the same
// pond and stone run with the partial wake ON and OFF (the control: the whole body, as before) must agree -
//   predictions written before the first run (docs/WaterCore.md 26.31): mass equal (relative 1e-6), every wet column's surface
//   within 1 mm of the OFF run at every tick, more than half of the stored columns frozen over the first 0.5 s after the stone.
//   The first run MISSED the first two (214 mm, 1.8e-6) - and so did the whole body against itself with the stone 1e-5 stronger
//   (273 mm, 2.8e-6): a splash amplifies any change, and the whole body loses ~1.3e-3 m^3 in 5 s to the residue sweep, which a
//   frozen column does not run. The bound is now that FLOOR (below), on the books (mass + residue dropped).
// Red: the same run with the interface left OPEN (frozen columns skipped but read as water by their awake neighbours,
// WaterCoreGpu::s_partialWakeOpenInterfaceForTest) must break the bound - the wall is what keeps the books and the surface.
#include <gtest/gtest.h>
#include "IntegrationTestFixture.h"
#include "core/water/WaterCore.h"
#include "core/water/WaterCoreGpu.h"
#include "core/water/WaterLattice.h"
#include "core/water/WaterSurfaceMesh.h"
#include "core/water/WaterCoreManager.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <vector>

using namespace Phyxel::Core::Water;
using Phyxel::Testing::VulkanTestFixture;

namespace {

struct WakeRun {
    std::vector<std::vector<float>> tops;   // per tick, per column: the top run's top (NaN = dry)
    std::vector<double> mass;               // per tick (m^3)
    std::vector<int> awake;                 // per tick: awake columns
    std::vector<double> books;              // per tick: mass + residue dropped (m^3) - what no transport may change
    double frozenShareFirst = 0.0;          // mean frozen / stored columns over the first 30 ticks after the stone
    int wakeColumnsMax = 0;
    int stepSlotsMin = 1 << 30, bricksAtMin = 0;   // 26.31 step 2: the fewest slots a call stepped (the partition at work)
    bool ok = false;
};

}  // namespace

class WaterPartialWakeTest : public VulkanTestFixture {
public:
    // a 20 x 10 m pond at the canonical 1/8 m pitch, 1 m deep, walled by its box; settled for 2 s, then a stone at the west end (x 2 m, z 5 m);
    // 5 s recorded tick by tick
    WakeRun run(bool partial, bool openInterface, float strength = 4.0f, bool droplets = true) {
        WakeRun out;
        auto state = [](const glm::ivec3& m) -> int { return m.y < 0 ? 1 : 0; };
        WaterCoreManager mgr(state);
        std::string err;
        if (!mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) { ADD_FAILURE() << err; return out; }
        mgr.setDroplets(droplets);
        const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(19, 1, 9), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
        if (!id) { ADD_FAILURE() << err; return out; }
        if (partial && !mgr.setPartialWake(id, true)) { ADD_FAILURE() << "partial wake refused (not a sparse GPU volume?)"; return out; }
        mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(19, 0, 9), 1.0f, nullptr);
        WaterCoreGpu::s_partialWakeOpenInterfaceForTest = openInterface;
        AvRecord rec;
        const float dt = 1.0f / 60.0f;
        for (int k = 0; k < 120; ++k) mgr.step(id, 1, dt, &rec);
        mgr.addImpulse(glm::vec3(2.0f, 0.9f, 5.0f), 1.0f / 3.0f, strength, glm::vec3(0.0f, -1.0f, 0.0f));
        double frozenSum = 0.0;
        for (int k = 0; k < 300; ++k) {
            mgr.step(id, 1, dt, &rec);
            const AvRecord* r = mgr.find(id);
            if (k < 30 && r && r->awakeColumns + r->frozenColumns > 0) frozenSum += static_cast<double>(r->frozenColumns) / (r->awakeColumns + r->frozenColumns);
            if (r) out.wakeColumnsMax = std::max(out.wakeColumnsMax, r->awakeColumns);
            if (r && r->stepSlots > 0 && r->stepSlots < out.stepSlotsMin) { out.stepSlotsMin = r->stepSlots; out.bricksAtMin = r->gpuBricks; }
            out.awake.push_back(r ? r->awakeColumns : -1);
            const WaterSurfaceField& f = *mgr.surfaceFields()[0];
            std::vector<float> t(f.cols.size(), std::nanf(""));
            for (size_t i = 0; i < f.cols.size(); ++i) {
                const int runs = std::min(static_cast<int>(f.cols[i].runs + 0.5f), kSurfaceMaxRuns);
                if (runs > 0) t[i] = f.cols[i].top[runs - 1];
            }
            out.tops.push_back(std::move(t));
            out.mass.push_back(rec.mass);
            out.books.push_back(rec.mass + (r ? r->residueDropped : 0.0));   // the water in the grid + what the residue sweep dropped
        }
        WaterCoreGpu::s_partialWakeOpenInterfaceForTest = false;
        out.frozenShareFirst = frozenSum / 30.0;
        out.ok = true;
        return out;
    }
    struct Diff { float maxSurf = 0.0f, maxFar = 0.0f; double maxMassRel = 0.0; int worstTick = -1, worstCol = -1; };
    // far = columns more than 3 m from the stone (the linear waves; the splash is chaotic)
    static Diff compare(const WakeRun& a, const WakeRun& b) {
        Diff d;
        const int nx = 20 * kWaterCellsPerMeter;
        for (size_t k = 0; k < a.tops.size() && k < b.tops.size(); ++k) {
            for (size_t i = 0; i < a.tops[k].size(); ++i) {
                const float x = a.tops[k][i], y = b.tops[k][i];
                if (std::isnan(x) || std::isnan(y)) continue;
                const float e = std::abs(x - y);
                if (e > d.maxSurf) { d.maxSurf = e; d.worstTick = static_cast<int>(k); d.worstCol = static_cast<int>(i); }
                const float cx = (static_cast<int>(i) % nx + 0.5f) * kWaterCellSizeM;
                const float cz = (static_cast<int>(i) / nx + 0.5f) * kWaterCellSizeM;
                if ((cx - 2.0f) * (cx - 2.0f) + (cz - 5.0f) * (cz - 5.0f) > 9.0f) d.maxFar = std::max(d.maxFar, e);
            }
            d.maxMassRel = std::max(d.maxMassRel, std::abs(a.books[k] - b.books[k]) / std::max(1e-9, b.books[k]));
        }
        return d;
    }
};

// Measured on the first run (2026-10-18), and the reason the bound is the FLOOR, not 1 mm: the whole-body run is bit-repeatable
// (itself: 0), but a stone 1e-5 stronger moves its splash by 273 mm and the far field by 1.6 mm, the mass by 2.8e-6 (films the
// residue sweep drops, droplets) - a splash amplifies ANY change. So each case compares ON vs OFF against OFF vs OFF-perturbed
// (the same run, the push 1e-5 stronger): ON may differ no more than 2x that floor (+ a small absolute allowance), and the red
// control (the interface left open) must exceed the bound on the surface or the mass.
struct Verdict { WaterPartialWakeTest::Diff on, floor, open; };
static void report(const char* name, const Verdict& v) {
    std::printf("  %s: ON vs OFF max %.3f mm (tick %d col %d), far %.3f mm, mass %.2e | floor (OFF vs OFF push +1e-5) max %.3f, far %.3f mm, mass %.2e | OPEN max %.3f, far %.3f mm, mass %.2e\n",
                name, 1000.0f * v.on.maxSurf, v.on.worstTick, v.on.worstCol, 1000.0f * v.on.maxFar, v.on.maxMassRel, 1000.0f * v.floor.maxSurf, 1000.0f * v.floor.maxFar, v.floor.maxMassRel,
                1000.0f * v.open.maxSurf, 1000.0f * v.open.maxFar, v.open.maxMassRel);
}

TEST_F(WaterPartialWakeTest, AStoneWakesAPatchAndTheSurfaceMatchesTheWholeBody) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    for (const float strength : {0.4f, 4.0f}) {   // a gentle push (small, linear waves) and the bench's stone (a splash)
        const WakeRun off = run(false, false, strength), offP = run(false, false, strength * (1.0f + 1e-5f));
        const WakeRun on = run(true, false, strength), open = run(true, true, strength);
        ASSERT_TRUE(off.ok && offP.ok && on.ok && open.ok);
        Verdict v{compare(on, off), compare(offP, off), compare(open, off)};
        const std::string name = strength < 1.0f ? "PUSH 0.4" : "STONE 4";
        report(name.c_str(), v);
        std::printf("    frozen share over the first 0.5 s %.1f %%, most awake columns %d; fewest slots stepped %d (of %d bricks)\n", 100.0 * on.frozenShareFirst, on.wakeColumnsMax, on.stepSlotsMin, on.bricksAtMin);
        EXPECT_LT(on.stepSlotsMin, on.bricksAtMin) << name << ": step 2 - the step covered fewer slots than bricks stored (frozen bricks get no threads)";
        const float surfBound = 2.0f * v.floor.maxSurf + 1e-3f, farBound = 2.0f * v.floor.maxFar + 1e-3f;
        const double massBound = 2.0 * v.floor.maxMassRel + 1e-7;
        EXPECT_GT(on.frozenShareFirst, 0.5) << name << ": the push wakes a patch - most of the pond stays frozen at first";
        EXPECT_LE(v.on.maxSurf, surfBound) << name << ": the surface within the floor";
        EXPECT_LE(v.on.maxFar, farBound) << name << ": the far field within the floor";
        EXPECT_LE(v.on.maxMassRel, massBound) << name << ": the books (mass + residue dropped) within the floor";
        EXPECT_TRUE(v.open.maxSurf > surfBound || v.open.maxFar > farBound || v.open.maxMassRel > massBound)
            << name << ": control - without the wall the bound must break (the test must see the interface)";
    }
}

// 26.33 / 62.11 (WaterCore.md): with the partial wake the GPU surface kernel and transfer cover the AWAKE columns only. Collection
// patches those records into the authoritative dense host surface, and readSurface copies that dense surface without decoding the
// packed records a second time. The water is the same either way and the run is bit-repeatable, so the resulting field must be
// BYTE-equal to the every-column run at every tick of the stone run (apart from the tolerated border flow noted below).
TEST_F(WaterPartialWakeTest, TheSurfaceOverTheAwakeColumnsKeepsTheFrozenOnes) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    struct SurfaceRun {
        std::vector<std::vector<SurfaceColumn>> fields;
        long partialCollections = 0, denseCopies = 0, packedDecodes = 0;
    };
    auto record = [&](bool partialSurface) {
        SurfaceRun out;
        auto state = [](const glm::ivec3& m) -> int { return m.y < 0 ? 1 : 0; };
        WaterCoreManager mgr(state);
        std::string err;
        if (!mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) { ADD_FAILURE() << err; return out; }
        const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(19, 1, 9), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
        if (!id || !mgr.setPartialWake(id, true)) { ADD_FAILURE() << err; return out; }
        mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(19, 0, 9), 1.0f, nullptr);
        WaterCoreGpu::s_partialSurface = partialSurface;
        WaterCoreGpu::s_callLogRows.clear(); WaterCoreGpu::s_callLog = true;
        const long dense0 = WaterCoreGpu::s_surfaceDenseCopiesForTest;
        const long packed0 = WaterCoreGpu::s_surfacePackedRecordsDecodedForTest;
        AvRecord rec;
        const float dt = 1.0f / 60.0f;
        for (int k = 0; k < 120; ++k) { mgr.step(id, 1, dt, &rec); (void)mgr.surfaceFields(); }
        mgr.addImpulse(glm::vec3(2.0f, 0.9f, 5.0f), 1.0f / 3.0f, 4.0f, glm::vec3(0.0f, -1.0f, 0.0f));
        for (int k = 0; k < 180; ++k) { mgr.step(id, 1, dt, &rec); out.fields.push_back(mgr.surfaceFields()[0]->cols); }
        for (const auto& row : WaterCoreGpu::s_callLogRows) out.partialCollections += row.surfacePartial ? 1 : 0;
        out.denseCopies = WaterCoreGpu::s_surfaceDenseCopiesForTest - dense0;
        out.packedDecodes = WaterCoreGpu::s_surfacePackedRecordsDecodedForTest - packed0;
        WaterCoreGpu::s_callLog = false; WaterCoreGpu::s_callLogRows.clear(); WaterCoreGpu::s_partialSurface = true;
        return out;
    };
    // every field but the surface velocity BYTE-equal; the velocity within the tiler's flow tolerance (26.30 step 3, 1e-3 m/s): a
    // frozen column's u, w average the face it shares with an awake neighbour, which the awake side still moves (measured ~1e-6 m/s)
    struct Cmp { int ticks = 0; long cols = 0; float maxFlow = 0.0f; };
    auto compareFields = [](const std::vector<std::vector<SurfaceColumn>>& a, const std::vector<std::vector<SurfaceColumn>>& b) {
        Cmp r;
        for (size_t k = 0; k < a.size() && k < b.size(); ++k) {
            long c = a[k].size() != b[k].size() ? 1 : 0;
            for (size_t i = 0; i < a[k].size() && i < b[k].size(); ++i) {
                SurfaceColumn x = a[k][i], y = b[k][i];
                r.maxFlow = std::max(r.maxFlow, std::max(std::abs(x.u - y.u), std::abs(x.w - y.w)));
                x.u = y.u = 0.0f; x.w = y.w = 0.0f;
                c += std::memcmp(&x, &y, sizeof(SurfaceColumn)) != 0;
            }
            r.cols += c; r.ticks += c > 0;
        }
        return r;
    };
    const SurfaceRun all = record(false), part = record(true);
    ASSERT_EQ(all.fields.size(), 180u); ASSERT_EQ(part.fields.size(), 180u);
    const Cmp cp = compareFields(part.fields, all.fields);
    std::printf("  partial GPU surface collections %ld (every-column control: %ld); dense host copies %ld / %ld, packed records decoded %ld / %ld; "
                "ticks differing %d (columns %ld), largest flow difference %.2e m/s\n",
                part.partialCollections, all.partialCollections, part.denseCopies, all.denseCopies, part.packedDecodes, all.packedDecodes,
                cp.ticks, cp.cols, cp.maxFlow);
    EXPECT_EQ(all.partialCollections, 0) << "the control GPU pass covered every column";
    EXPECT_GT(part.partialCollections, 90) << "most GPU passes covered the awake columns only (the stone wakes a patch)";
    EXPECT_GT(part.denseCopies, 90) << "readSurface did not consume the authoritative dense surface";
    EXPECT_EQ(part.packedDecodes, 0) << "readSurface decoded records already assembled by collection";
    EXPECT_EQ(cp.ticks, 0) << "the kept field (heights, runs, ground, body, foam) is byte-equal to the every-column read at every tick";
    EXPECT_LE(cp.maxFlow, 1e-3f) << "the kept surface velocity within the tiler's flow tolerance";
}

// 51.11 (GPU) - droplets are COSMETIC (the owner's decision, 2026-10-11): the D-T1 scrap (a 1 m box of 1/3 m cells, one voxel at
// f 0.2 kicked up at 3 m/s) on the GPU backend - wc_column_ops mode 4 shows it, mode 5 puts its water back down its own column. The
// books (mass + residue dropped) stay constant every tick with droplets on, as with them off (the control's floor); droplets are born
// and fly. Prediction: worst drift < 1e-5 of the scrap both ways; births > 0 on, 0 off. The red is the CPU rig's (21's droplets took
// the whole scrap, 0.2 m^3, from the grid on tick 1).
TEST_F(WaterPartialWakeTest, CosmeticDropletsTakeNoGpuWater) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    for (bool droplets : {true, false}) {
        auto state = [](const glm::ivec3& m) -> int { return (m.x < 0 || m.y < 0 || m.z < 0 || m.x >= 36 || m.y >= 36 || m.z >= 36) ? 1 : 0; };
        WaterCoreManager mgr(state);
        std::string err;
        ASSERT_TRUE(mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) << err;
        mgr.setDroplets(droplets);
        mgr.setDropletSize(kWaterCellSizeM);
        const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(3, 3, 3), 1.0f / 3.0f, "eulerian", &err, "gpu", 0);
        ASSERT_NE(id, 0) << err;
        mgr.placeBox(glm::ivec3(1, 2, 1), glm::ivec3(1, 2, 1), 0.2f, nullptr);
        mgr.addImpulse(glm::vec3(1.5f, 2.5f, 1.5f), 0.6f, 3.0f, glm::vec3(0.0f, 1.0f, 0.0f));
        AvRecord rec;
        const float dt = 1.0f / 60.0f;
        mgr.step(id, 1, dt, &rec);
        double b0 = -1.0, worst = 0.0; int maxAlive = 0;
        for (int k = 0; k < 180; ++k) {
            mgr.step(id, 1, dt, &rec);
            const AvRecord* r = mgr.find(id);
            const double books = rec.mass + (r ? r->residueDropped : 0.0);
            if (b0 < 0.0) b0 = books;
            worst = std::max(worst, std::abs(books - b0));
            maxAlive = std::max(maxAlive, mgr.dropletStats().alive);
        }
        const auto& st = mgr.dropletStats();
        std::printf("  droplets %s: books %.6f m^3, worst drift %.2e m^3; births %ld (%.6f m^3 shown), max alive %d\n",
                    droplets ? "ON " : "OFF", b0, worst, st.births, st.bornM3, maxAlive);
        EXPECT_GT(b0, 0.15) << "CONTROL: the scrap is in the grid";
        EXPECT_LE(worst, 1e-5 * b0) << "the GPU grid's water changed while droplets flew - they take none";
        if (droplets) { EXPECT_GT(st.births, 0) << "CONTROL: the scrap is shown as droplets"; EXPECT_GT(maxAlive, 0); }
        else EXPECT_EQ(st.births, 0);
    }
}

// 66 - a level step passes through frozen columns without waking them. The live line (58.12: 33.9 mm inside a patch): the water inside the
// disturbance disc (51 S1: columns past 12 m from a push never wake - a wall the band's waves meet) fell as it filled a dug hole; the
// ring past the disc, quiet by its own test and never woken, kept its level for ever. The rig: a 40 x 40 m pond 1 m deep with a
// 4 x 4 m block 5/8 m tall on the bed at its centre; settled; a push at the centre (the disc); the block removed (the "dug hole":
// 10 m^3 of water falls into it, ~2 cm over the disc); 20 s. Prediction: the sharpest neighbouring step is under 2 mm with the
// exchange; over 10 mm with it off (RED: the wall holds it). The exchange wakes no extra columns, grows no pool and preserves mass.
TEST_F(WaterPartialWakeTest, ALevelStepBesideFrozenColumnsEvensOut) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    struct Out { double inner = -1, ring = -1, sharp = -1, mass0 = 0, mass1 = 0, exchangeFill = 0; int awakeMax = 0, awakeEnd = 0; long poolGrows = 0, exchangeFaces = 0; float exchangeMax = 0; };
    auto run = [&](bool exchange, int batch = 1) {
        Out o;
        const float keepWake = WaterCoreGpu::s_levelWakeMm; const bool keepExchange = WaterCoreGpu::s_levelExchange;
        WaterCoreGpu::s_levelWakeMm = 0.0f; WaterCoreGpu::s_levelExchange = exchange;
        struct Restore { float w; bool x; ~Restore() { WaterCoreGpu::s_levelWakeMm = w; WaterCoreGpu::s_levelExchange = x; } } restore{keepWake, keepExchange};
        bool block = true;
        auto state = [&block](const glm::ivec3& voxel8) -> int {
            return (voxel8.y < 0 ||
                    (block && voxel8.x >= 18 * kWaterCellsPerMeter && voxel8.x < 22 * kWaterCellsPerMeter &&
                     voxel8.z >= 18 * kWaterCellsPerMeter && voxel8.z < 22 * kWaterCellsPerMeter && voxel8.y < 5)) ? 1 : 0; };
        WaterCoreManager mgr(state);
        std::string err;
        if (!mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) { ADD_FAILURE() << err; return o; }
        mgr.setDroplets(false);
        const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(39, 1, 39), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
        if (!id || !mgr.setPartialWake(id, true)) { ADD_FAILURE() << err; return o; }
        mgr.setAutoSleep(id, false);
        mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(39, 0, 39), 1.0f, nullptr);
        AvRecord rec;
        const float dt = 1.0f / 60.0f;
        for (int k = 0; k < 180; ++k) mgr.step(id, 1, dt, &rec);
        o.mass0 = rec.mass;
        mgr.addImpulse(glm::vec3(20.0f, 0.9f, 20.0f), 1.0f / 3.0f, 2.0f, glm::vec3(0.0f, -1.0f, 0.0f));   // the push: the disc's centre
        mgr.step(id, 1, dt, &rec);
        block = false; mgr.markSolidsDirty();   // the hole
        auto ringMean = [&](float r0, float r1) {
            double s = 0.0; int n = 0;
            for (int z = 0; z < 40; ++z) for (int x = 0; x < 40; ++x) {
                const float d = std::hypot(x + 0.5f - 20.0f, z + 0.5f - 20.0f);
                if (d < r0 || d >= r1 || std::abs(x - 19.5f) < 3.0f && std::abs(z - 19.5f) < 3.0f) continue;   // not over the hole
                WaterCoreManager::ColumnSurfaceStats st; if (mgr.columnSurfaceStats(x, z, st) && st.wet > 0) { s += st.mean; ++n; } }
            return n ? s / n : -1.0;
        };
        int done = 0;
        while (done < 1200) {
            const int callTicks = std::min(batch, 1200 - done);
            mgr.step(id, callTicks, dt, &rec);
            done += callTicks;
            const AvRecord* r = mgr.find(id);
            if (r) { o.awakeMax = std::max(o.awakeMax, r->awakeColumns); o.poolGrows = std::max(o.poolGrows, r->gpuPoolGrows); }
            if (done % 120 < callTicks) std::printf("    %s x%-2d t %4.1f s: inner %.4f ring %.4f, awake %d\n", exchange ? "ON " : "OFF", batch, done / 60.0, ringMean(0.0f, 6.0f), ringMean(15.0f, 19.0f), r ? r->awakeColumns : -1);
        }
        if (const AvRecord* r = mgr.find(id)) { o.awakeEnd = r->awakeColumns; o.exchangeFaces = r->levelExchangeFaces; o.exchangeFill = r->levelExchangeFill; o.exchangeMax = r->levelExchangeMax; }
        o.mass1 = rec.mass;
        o.inner = ringMean(0.0f, 6.0f); o.ring = ringMean(15.0f, 19.0f);
        {   // the SHARPEST step: the largest difference between neighbouring 1 m columns (the line the owner saw), off the hole and the walls
            std::vector<double> top(40 * 40, -1.0);
            for (int z = 1; z < 39; ++z) for (int x = 1; x < 39; ++x) {
                if (std::abs(x - 19.5f) < 3.0f && std::abs(z - 19.5f) < 3.0f) continue;
                WaterCoreManager::ColumnSurfaceStats st; if (mgr.columnSurfaceStats(x, z, st) && st.wet > 0) top[x + 40 * z] = st.mean; }
            o.sharp = 0.0;
            for (int z = 1; z < 39; ++z) for (int x = 1; x < 38; ++x) {
                const double a = top[x + 40 * z], b = top[x + 1 + 40 * z], c = top[x + 40 * (z + 1 < 39 ? z + 1 : z)];
                if (a > 0 && b > 0) o.sharp = std::max(o.sharp, std::abs(a - b));
                if (a > 0 && c > 0) o.sharp = std::max(o.sharp, std::abs(a - c));
            }
        }
        return o;
    };
    const Out red = run(false), green = run(true), batched = run(true, 18);
    std::printf("  the hole filled: exchange OFF (red) inner %.4f ring %.4f (step %.2f mm), ON inner %.4f ring %.4f (step %.2f mm); awake columns max %d / %d, at the end %d / %d; pool grows %ld / %ld; mass %.4f -> %.4f / %.4f -> %.4f m^3\n",
                red.inner, red.ring, std::abs(red.inner - red.ring) * 1000.0, green.inner, green.ring, std::abs(green.inner - green.ring) * 1000.0,
                red.awakeMax, green.awakeMax, red.awakeEnd, green.awakeEnd, red.poolGrows, green.poolGrows, red.mass0, red.mass1, green.mass0, green.mass1);
    ASSERT_GT(red.inner, 0.0); ASSERT_GT(green.inner, 0.0);
    std::printf("  the sharpest step between neighbouring 1 m columns: OFF %.2f mm, ON %.2f mm\n", red.sharp * 1000.0, green.sharp * 1000.0);
    std::printf("  exchange booked: OFF %ld faces / %.6f fill / max %.8f, ON %ld / %.6f / %.8f\n", red.exchangeFaces, red.exchangeFill, red.exchangeMax, green.exchangeFaces, green.exchangeFill, green.exchangeMax);
    std::printf("  realtime batching (18 ticks/call): sharp step %.2f mm, exchange %ld faces / %.6f fill / max %.8f, mass %.4f m^3\n",
                batched.sharp * 1000.0, batched.exchangeFaces, batched.exchangeFill, batched.exchangeMax, batched.mass1);
    EXPECT_GT(red.sharp, 0.010) << "RED: the rig holds no step without the rule - it measures nothing";
    EXPECT_LT(green.sharp, 0.002) << "a visible step remains between neighbouring one-metre columns";
    EXPECT_LE(green.awakeMax, red.awakeMax) << "level exchange expanded the active pool";
    EXPECT_EQ(green.poolGrows, red.poolGrows) << "level exchange allocated more GPU bricks";
    EXPECT_NEAR(green.mass1, red.mass1, 1e-4 * red.mass1) << "level exchange made or lost water (the same placed water both runs)";
    EXPECT_LT(batched.sharp, 0.002) << "realtime tick batching made the level exchange unstable";
    EXPECT_NEAR(batched.mass1, red.mass1, 1e-4 * red.mass1) << "batched level exchange made or lost water";
}

// 66 sparse-sentinel control. A generated lake commonly ends exactly on a cell boundary: its top cell is full and the air brick
// above it is absent. A slightly raised live patch sends water into that full surrounding level. The maintenance pass must not put
// the overflow into sparse slot 0 (the one shared by every absent air brick), which turns the rendered patch into long water walls.
TEST_F(WaterPartialWakeTest, LevelExchangeNeverWritesTheAbsentAirSentinel) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const bool keepExchange = WaterCoreGpu::s_levelExchange;
    WaterCoreGpu::s_levelExchange = true;
    struct Restore { bool x; ~Restore() { WaterCoreGpu::s_levelExchange = x; } } restore{keepExchange};
    auto state = [](const glm::ivec3& m) -> int { return m.y < 0 ? 1 : 0; };
    WaterCoreManager mgr(state);
    std::string err;
    if (!mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) { FAIL() << err; }
    mgr.setDroplets(false);
    const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(23, 2, 23), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
    ASSERT_NE(id, 0) << err;
    ASSERT_TRUE(mgr.setPartialWake(id, true));
    mgr.setAutoSleep(id, false);
    mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(23, 0, 23), 1.0f, nullptr);   // exactly 1 m: full top cell, absent air above
    AvRecord rec; const float dt = 1.0f / 60.0f;
    for (int k = 0; k < 240; ++k) mgr.step(id, 1, dt, &rec);
    mgr.placeBox(glm::ivec3(10, 1, 10), glm::ivec3(13, 1, 13), 0.02f, nullptr);  // the patch is 20 mm higher
    ASSERT_TRUE(mgr.addImpulse(glm::vec3(12.0f, 1.0f, 12.0f), 1.0f / 3.0f, 0.0f, glm::vec3(0.0f, -1.0f, 0.0f)));
    double massMin = 1e30, massMax = -1e30; float topMax = -1e30f; bool mixed = false;
    for (int k = 0; k < 360; ++k) {
        mgr.step(id, 1, dt, &rec);
        if (const AvRecord* r = mgr.find(id)) mixed = mixed || (r->awakeColumns > 0 && r->frozenColumns > 0);
        if (k % 6 == 5) {
            const double m = mgr.totalMass(); massMin = std::min(massMin, m); massMax = std::max(massMax, m);
            for (const WaterSurfaceField* f : mgr.surfaceFields()) for (const SurfaceColumn& c : f->cols) {
                const int n = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
                if (n > 0) topMax = std::max(topMax, c.top[n - 1]);
            }
        }
    }
    std::printf("  cell-aligned lake: mixed awake/frozen %d, surface top max %.4f m, mass range %.6f..%.6f m^3\n",
                int(mixed), topMax, massMin, massMax);
    ASSERT_TRUE(mixed) << "the rig never put the raised patch beside frozen water";
    EXPECT_LT(topMax, 1.25f) << "water appeared in absent air (the rendered long-wall failure)";
    EXPECT_LT(massMax - massMin, 1e-3) << "the absent-air sentinel was counted as real water";
}

// 66 scope control. The maintenance exchange repairs a small discontinuity in one resting free surface; it is not a second flow
// solver. Two deep pools whose surfaces are metres apart across a vertical bed step have no overlapping water at that face. Their
// 8x8 aggregate levels are both "clean", so an unbounded aggregate exchange mistakes them for the lake seam and drains one into the
// other—the generated-lake clip's multi-metre troughs and walls.
TEST_F(WaterPartialWakeTest, LevelExchangeDoesNotJoinDisconnectedSurfaceHeights) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const bool keepExchange = WaterCoreGpu::s_levelExchange;
    const float keepRadius = WaterCoreGpu::s_disturbanceRadiusM;
    WaterCoreGpu::s_levelExchange = true; WaterCoreGpu::s_disturbanceRadiusM = 2.0f;
    struct Restore { bool x; float r; ~Restore() { WaterCoreGpu::s_levelExchange = x; WaterCoreGpu::s_disturbanceRadiusM = r; } } restore{keepExchange, keepRadius};
    // A one-cell solid divider makes these genuinely disconnected bodies (without it the upper pool is a waterfall into the
    // lower one): voxel8 x < 63 has bed 0 and water 0..1 m; x > 63 has bed 4 m and water 4..5 m.
    auto state = [](const glm::ivec3& voxel8) -> int {
        constexpr int dividerX = 8 * kWaterCellsPerMeter - 1;
        if (voxel8.x == dividerX && voxel8.y < 6 * kWaterCellsPerMeter) return 1;
        return voxel8.y < (voxel8.x < dividerX ? 0 : 4 * kWaterCellsPerMeter) ? 1 : 0;
    };
    WaterCoreManager mgr(state);
    std::string err;
    if (!mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) { FAIL() << err; }
    mgr.setDroplets(false);
    const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(15, 6, 7), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
    ASSERT_NE(id, 0) << err;
    ASSERT_TRUE(mgr.setPartialWake(id, true)); ASSERT_TRUE(mgr.setTallBand(id, 0.0f)); mgr.setAutoSleep(id, false);
    mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(7, 0, 7), 1.0f, nullptr);
    mgr.placeBox(glm::ivec3(8, 4, 0), glm::ivec3(15, 4, 7), 1.0f, nullptr);
    AvRecord rec; const float dt = 1.0f / 60.0f;
    for (int k = 0; k < 300; ++k) mgr.step(id, 1, dt, &rec);
    ASSERT_TRUE(mgr.addImpulse(glm::vec3(0.5f, 0.9f, 4.0f), 1.0f / 3.0f, 0.0f, glm::vec3(0.0f, -1.0f, 0.0f)));
    bool mixed = false; float lowMin = 1e30f, lowMax = -1e30f, highMin = 1e30f, highMax = -1e30f;
    for (int k = 0; k < 180; ++k) {
        mgr.step(id, 1, dt, &rec);
        if (const AvRecord* r = mgr.find(id)) mixed = mixed || (r->awakeColumns > 0 && r->frozenColumns > 0);
        if (k % 6 == 5) {
            const WaterSurfaceField& f = *mgr.surfaceFields()[0];
            for (int z = 0; z < f.nz; ++z) for (int x = 0; x < f.nx; ++x) {
                const SurfaceColumn& c = f.at(x, z); const int n = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
                if (n <= 0) continue;
                constexpr int dividerX = 8 * kWaterCellsPerMeter - 1;
                if (x == dividerX) continue;
                float& lo = x < dividerX ? lowMin : highMin; float& hi = x < dividerX ? lowMax : highMax;
                lo = std::min(lo, c.top[n - 1]); hi = std::max(hi, c.top[n - 1]);
            }
        }
    }
    const AvRecord* r = mgr.find(id); ASSERT_NE(r, nullptr);
    std::printf("  disconnected 1 m / 5 m surfaces: mixed awake/frozen %d, low %.4f..%.4f m, high %.4f..%.4f m; exchange booked %ld faces / %.6f fill, max %.6f\n",
                int(mixed), lowMin, lowMax, highMin, highMax, r->levelExchangeFaces, r->levelExchangeFill, r->levelExchangeMax);
    ASSERT_TRUE(mixed) << "the low pool never woke beside the frozen high pool";
    EXPECT_LT(lowMax, 1.25f) << "the low pool received water across the four-metre bed step";
    EXPECT_GT(highMin, 4.75f) << "the high pool lost water across the four-metre bed step";
}

// 66 control: the maintenance pass is driven only by a level difference. Waking a local patch of an exactly flat, resting pond
// with a zero impulse gives it awake/frozen faces but no step. Exchange ON and OFF must therefore produce the same frame sequence,
// book no faces, move no fill, and keep the same mass.
TEST_F(WaterPartialWakeTest, AFlatPondMovesNothingThroughLevelExchange) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    struct Out { std::vector<uint64_t> frames; double mass = 0.0, fill = 0.0; long faces = 0; bool mixed = false; };
    auto run = [&](bool exchange) {
        Out o;
        const float keepWake = WaterCoreGpu::s_levelWakeMm; const bool keepExchange = WaterCoreGpu::s_levelExchange;
        WaterCoreGpu::s_levelWakeMm = 0.0f; WaterCoreGpu::s_levelExchange = exchange;
        struct Restore { float w; bool x; ~Restore() { WaterCoreGpu::s_levelWakeMm = w; WaterCoreGpu::s_levelExchange = x; } } restore{keepWake, keepExchange};
        auto state = [](const glm::ivec3& m) -> int { return m.y < 0 ? 1 : 0; };
        WaterCoreManager mgr(state);
        std::string err;
        if (!mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) { ADD_FAILURE() << err; return o; }
        mgr.setDroplets(false);
        const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(19, 1, 19), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
        if (!id || !mgr.setPartialWake(id, true)) { ADD_FAILURE() << err; return o; }
        mgr.setAutoSleep(id, false);
        mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(19, 0, 19), 1.0f, nullptr);
        AvRecord rec; const float dt = 1.0f / 60.0f;
        for (int k = 0; k < 180; ++k) mgr.step(id, 1, dt, &rec);
        if (!mgr.addImpulse(glm::vec3(10.0f, 0.9f, 10.0f), 1.0f / 3.0f, 0.0f, glm::vec3(0.0f, -1.0f, 0.0f))) { ADD_FAILURE() << "zero impulse did not reach the pond"; return o; }
        auto hash = [](const std::vector<SurfaceColumn>& cols) {
            uint64_t h = 1469598103934665603ull;
            const auto* p = reinterpret_cast<const unsigned char*>(cols.data());
            for (size_t i = 0; i < cols.size() * sizeof(SurfaceColumn); ++i) { h ^= p[i]; h *= 1099511628211ull; }
            return h;
        };
        for (int k = 0; k < 60; ++k) {
            mgr.step(id, 1, dt, &rec);
            if (const AvRecord* r = mgr.find(id)) o.mixed = o.mixed || (r->awakeColumns > 0 && r->frozenColumns > 0);
            o.frames.push_back(hash(mgr.surfaceFields()[0]->cols));
        }
        if (const AvRecord* r = mgr.find(id)) { o.faces = r->levelExchangeFaces; o.fill = r->levelExchangeFill; }
        o.mass = mgr.totalMass();
        return o;
    };
    const Out off = run(false), on = run(true);
    std::printf("  flat pond: mixed awake/frozen %d / %d; exchange OFF %ld faces %.9f fill, ON %ld %.9f; mass %.6f / %.6f m^3\n",
                int(off.mixed), int(on.mixed), off.faces, off.fill, on.faces, on.fill, off.mass, on.mass);
    ASSERT_TRUE(off.mixed && on.mixed) << "the control never put an awake patch beside frozen water";
    EXPECT_EQ(on.faces, 0) << "equal levels booked an exchange";
    EXPECT_DOUBLE_EQ(on.fill, 0.0) << "equal levels moved water";
    EXPECT_EQ(on.frames, off.frames) << "level exchange changed a flat pond's rendered frame";
    EXPECT_DOUBLE_EQ(on.mass, off.mass) << "level exchange changed a flat pond's mass";
}
