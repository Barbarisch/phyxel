// WaterTallCellTest - docs/WaterCore.md 27.22: TALL CELLS. Below a floor, each 1/8 m column of water is ONE cell (its f a volume in
// cells, hydrostatic, one side velocity for its height); the band above is the ordinary solver. The gates run the SAME water twice -
// all fine (the oracle: the same code, so a difference is the tall cells') and tall - and compare what the water does. Needs a Vulkan
// device: the fixture GTEST_SKIPs without one (never a pass).
//
// The rigs: walled boxes (no shore - long waves reflect: the hard case), the bed = the box floor, 1/8 m, 2-tall bricks, sparse with
// ground bricks, the partial wake OFF (every stored brick steps), 20 sweeps, the solver's default parameters.
#include <gtest/gtest.h>
#include "IntegrationTestFixture.h"
#include "core/water/WaterCore.h"
#include "core/water/WaterCoreGpu.h"
#include "core/water/WaterCoreManager.h"
#include "core/water/WaterLattice.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace Phyxel::Core::Water;
using Phyxel::Testing::VulkanTestFixture;

namespace {
constexpr float kDt = 1.0f / 60.0f;
constexpr float kH = kWaterCellSizeM;
constexpr int kSweeps = 20;

// a walled box at `origin` (cells), nx x ny x nz, filled to `depth` cells (fractional top cell allowed); `tilt` (cells) raises the
// surface linearly along x from -tilt at x = 0 to +tilt at the far end (the slosh's first mode, roughly)
WaterGrid pond(const glm::ivec3& origin, const glm::ivec3& dims, float depth, float tilt = 0.0f) {
    WaterGrid g(GridSpec{origin, dims, kH});
    for (int z = 0; z < dims.z; ++z) for (int y = 0; y < dims.y; ++y) for (int x = 0; x < dims.x; ++x) {
        g.occ(x, y, z) = Occ::Air;
        const float d = depth + tilt * (2.0f * (static_cast<float>(x) + 0.5f) / static_cast<float>(dims.x) - 1.0f);
        g.f(x, y, z) = std::clamp(d - static_cast<float>(y), 0.0f, 1.0f);
    }
    return g;
}

double columnDepth(const WaterGrid& g, int x, int z) { double s = 0.0; for (int y = 0; y < g.ny(); ++y) s += g.f(x, y, z); return s * kH; }
double gridMass(const WaterGrid& g) { double s = 0.0; for (float f : g.fData()) s += f; return s * kH * kH * kH; }

// the floor for a band of B metres over a rest level of `restCells` cells (WaterCoreManager::updateTall's rule, 2-tall bricks, origin y 0)
int tallLayer(float restCells, float bandM) {
    const int cyFloor = static_cast<int>(std::floor((restCells * kH - bandM) / kH));
    return ((cyFloor - 1) / 2) * 2;
}
std::vector<int> openHeights(const WaterGrid& g, int T) {   // every column open from the box floor: H = T + 1
    std::vector<int> hs(static_cast<size_t>(g.nx()) * g.nz(), T + 1);
    return hs;
}
} // namespace

class WaterTallCellTest : public VulkanTestFixture {
protected:
    WaterCoreGpu gpu;
    SolverParams prm;
    void SetUp() override {
        prm.restTicks = 1 << 30;   // the gates measure stepping water: it never sleeps here
        VulkanTestFixture::SetUp();
        if (!isVulkanAvailable()) return;
        std::string err;
        if (!gpu.init(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) GTEST_SKIP() << "WaterCoreGpu init: " << err;
    }
    void TearDown() override { gpu.shutdown(); VulkanTestFixture::TearDown(); }

    WaterCoreGpu::Volume* make(const WaterGrid& g) {
        std::string err;
        BrickOptions o; o.sparse = true; o.height = 2; o.ground = 1;
        WaterCoreGpu::Volume* v = gpu.createVolume(g.spec(), &err, o);
        EXPECT_NE(v, nullptr) << err;
        if (v) gpu.upload(*v, g);
        return v;
    }
    void tall(WaterCoreGpu::Volume& v, const WaterGrid& g, int T) {
        std::string err;
        ASSERT_TRUE(gpu.setTall(v, T, openHeights(g, T), &err)) << err;
    }
};

// RegridIsExact (half 1) + StillWaterStaysStill: a 2 m pond at rest, collapsed (B = 0.5 m) and stepped 120 ticks, then expanded:
// velocity ~0, the surface flat, the books exact, and the expanded grid equal to the start cell for cell (a full column of 13 cells
// spreads back as exactly 1.0 each).
TEST_F(WaterTallCellTest, StillWaterStaysStillAndTheRegridIsExact) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 dims(72, 24, 72);   // 8 x 2.67 x 8 m
    WaterGrid g = pond(glm::ivec3(0), dims, 18.0f);   // 2 m
    WaterCoreGpu::Volume* v = make(g);
    ASSERT_NE(v, nullptr);
    const int T = tallLayer(18.0f, 0.5f);
    tall(*v, g, T);
    const double m0 = gridMass(g);
    GpuStepStats st;
    double dropped = 0.0;
    for (int k = 0; k < 120; ++k) { st = gpu.step(*v, prm, kDt, 1, kSweeps); dropped += st.residueDropped; }
    gpu.settle(*v);
    EXPECT_TRUE(v->tallActive);
    EXPECT_EQ(v->tallColumns, dims.x * dims.z);
    WaterGrid out(g.spec());
    gpu.download(*v, out);
    double dMin = 1e9, dMax = -1e9;
    for (int z = 0; z < dims.z; ++z) for (int x = 0; x < dims.x; ++x) { const double d = columnDepth(out, x, z); dMin = std::min(dMin, d); dMax = std::max(dMax, d); }
    std::printf("  still 2 m pond, tall (T %d, %d columns): max speed %.2e m/s, surface spread %.3f mm, mass %.9f -> %.9f m^3 (reduction %.9f + residue dropped %.9f)\n",
                T, v->tallColumns, st.maxSpeed, (dMax - dMin) * 1000.0, m0, gridMass(out), st.totalMass, dropped);
    EXPECT_LT(st.maxSpeed, 1e-3);
    EXPECT_LT((dMax - dMin) * 1000.0, 0.1);
    EXPECT_NEAR(st.totalMass + dropped, m0, 1e-6 * m0);
    // expand: the grid back to ordinary cells - equal to what it held just before (the host's spread of the same tall cells)
    WaterGrid before(g.spec());
    gpu.download(*v, before);
    gpu.clearTall(*v);
    gpu.step(*v, prm, kDt, 1, kSweeps);
    gpu.settle(*v);
    EXPECT_FALSE(v->tallActive);
    gpu.download(*v, out);
    long differ = 0; double worst = 0.0;
    for (size_t i = 0; i < out.fData().size(); ++i) { const double d = std::abs(out.fData()[i] - before.fData()[i]); worst = std::max(worst, d); if (d > 1e-4) ++differ; }
    std::printf("  expanded (and one call stepped): %ld cells differ from just before by > 1e-4 (worst %.2e), mass %.9f (before %.9f)\n", differ, worst, gridMass(out), gridMass(before));
    EXPECT_EQ(differ, 0);
    EXPECT_NEAR(gridMass(out), gridMass(before), 1e-6 * m0);
    gpu.destroyVolume(v);
}

// DIAG: the stone, fine vs tall, call by call - max speed, kinetic energy, the pressure residual and the centre column's surface
TEST_F(WaterTallCellTest, DISABLED_DiagStoneCallByCall) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 dims(72, 24, 72);
    for (int tallOn = 0; tallOn < 2; ++tallOn) {
        WaterGrid g = pond(glm::ivec3(0), dims, 18.0f);
        WaterCoreGpu::Volume* v = make(g);
        if (!v) return;
        if (tallOn) tall(*v, g, tallLayer(18.0f, 0.5f));
        gpu.step(*v, prm, kDt, 1, kSweeps); gpu.settle(*v);
        gpu.queueMomentum(*v, glm::vec3(4.0f, 1.9f, 4.0f), 1.0f / 3.0f, glm::vec3(0.0f, -0.148f, 0.0f));
        WaterGrid out(g.spec());
        for (int k = 0; k < 240; ++k) {
            const GpuStepStats st = gpu.step(*v, prm, kDt, 1, kSweeps); gpu.settle(*v);
            if (k % 20 == 0) {
                gpu.download(*v, out);
                std::printf("  %s k %2d: maxSpeed %.4f KE %.3e residual %.3e substeps %d | depth centre %.2f mm, 1 m %.2f mm, 3 m %.2f mm | u at (45, y, 36) y 0/6/12/14/17: %.4f %.4f %.4f %.4f %.4f\n",
                            tallOn ? "TALL" : "fine", k, st.maxSpeed, st.kineticEnergy, st.rbgsResidualMax, st.substepsLast,
                            (columnDepth(out, 36, 36) - 2.0) * 1000, (columnDepth(out, 45, 36) - 2.0) * 1000, (columnDepth(out, 63, 36) - 2.0) * 1000,
                            out.u(45, 0, 36), out.u(45, 6, 36), out.u(45, 12, 36), out.u(45, 14, 36), out.u(45, 17, 36));
            }
        }
        gpu.destroyVolume(v);
    }
}

// LongWaveMatchesAllFine: a long pulse along a 24 x 1 m channel, 1 m and 2 m deep - the first 3 m raised 3 cm; its speed between 12 m
// and 20 m (the time its front first lifts the surface 1 mm at each station) all fine vs tall (B = 0.5 m), within 5 %; its height at
// 20 m within 10 %. Theory: sqrt(g d) (4.4 m/s at 2 m). RED CONTROL: all fine with only the band's depth of water (a false bottom at
// the floor) - its speed must be outside the gate (the test sees depth). (A slosh in a box was the first rig: the solver damps it to
// a tenth in 10 s - too few crossings for a 5 % gate.)
TEST_F(WaterTallCellTest, LongWaveMatchesAllFine) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    struct Run { double speed = 0, peak20 = 0, ms = 0; };
    auto run = [&](float depthCells, bool tallOn, int bandCellsOnly) {
        const glm::ivec3 dims(216, static_cast<int>(depthCells) + 8, 9);
        const float d = bandCellsOnly > 0 ? static_cast<float>(bandCellsOnly) : depthCells;
        WaterGrid g = pond(glm::ivec3(0), dims, d);
        for (int z = 0; z < dims.z; ++z) for (int x = 0; x < 27; ++x) for (int y = 0; y < dims.y; ++y)   // the first 3 m: +0.27 cells (3 cm) - long against the depth
            g.f(x, y, z) = std::clamp(d + 0.27f - static_cast<float>(y), 0.0f, 1.0f);
        WaterCoreGpu::Volume* v = make(g);
        Run r;
        if (!v) return r;
        if (tallOn) tall(*v, g, tallLayer(depthCells, 0.5f));
        WaterGrid out(g.spec());
        double t12 = -1, t20 = -1, ms = 0; int calls = 0;
        for (int k = 1; k <= 1200 && t20 < 0; ++k) {   // 20 s: the false bottom's slower front reaches 20 m too
            const auto t0 = std::chrono::steady_clock::now();
            gpu.step(*v, prm, kDt, 1, kSweeps); gpu.settle(*v);
            ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++calls;
            if (k % 2) continue;
            gpu.download(*v, out);
            auto eta = [&](int x) { double s = 0; for (int z = 0; z < dims.z; ++z) s += columnDepth(out, x, z); return s / dims.z - d * kH; };
            const double e12 = eta(108), e20 = eta(180);
            if (t12 < 0 && e12 > 0.001) t12 = k * kDt;
            if (t20 < 0 && e20 > 0.001) t20 = k * kDt;
        }
        // the peak at 20 m: keep stepping a second after the front
        for (int k = 0; k < 60; ++k) {
            gpu.step(*v, prm, kDt, 1, kSweeps); gpu.settle(*v);
            if (k % 3) continue;
            gpu.download(*v, out);
            double s = 0; for (int z = 0; z < dims.z; ++z) s += columnDepth(out, 180, z);
            r.peak20 = std::max(r.peak20, s / dims.z - d * kH);
        }
        if (t12 > 0 && t20 > t12) r.speed = 8.0 / (t20 - t12);
        r.ms = ms / calls;
        gpu.destroyVolume(v);
        return r;
    };
    for (float depth : {9.0f, 18.0f}) {
        const Run fine = run(depth, false, 0), tl = run(depth, true, 0);
        const int bandCells = static_cast<int>(depth) - (tallLayer(depth, 0.5f) + 1);
        const Run shallow = run(depth, false, bandCells);
        std::printf("  long pulse %.0f m deep (theory %.2f m/s): speed fine %.2f m/s, tall %.2f (%+.1f %%), false bottom (%d cells) %.2f (%+.1f %%); height at 20 m fine %.2f mm, tall %.2f mm (%+.1f %%); ms/call fine %.3f, tall %.3f\n",
                    depth * kH, std::sqrt(9.81 * depth * kH), fine.speed, tl.speed, 100.0 * (tl.speed / fine.speed - 1.0), bandCells, shallow.speed, 100.0 * (shallow.speed / fine.speed - 1.0),
                    fine.peak20 * 1000.0, tl.peak20 * 1000.0, 100.0 * (tl.peak20 / std::max(1e-9, fine.peak20) - 1.0), fine.ms, tl.ms);
        ASSERT_GT(fine.speed, 0.0);
        EXPECT_NEAR(tl.speed / fine.speed, 1.0, 0.05);
        EXPECT_NEAR(tl.peak20 / fine.peak20, 1.0, 0.10);
        EXPECT_GT(std::abs(shallow.speed / fine.speed - 1.0), 0.05) << "the red control: a false bottom must change the speed";
    }
}

// DIAG (58.14): the stone gate's rig, fine and tall, at band sweeps 20 / 40 / 80 / 160 / 320 and with MGPCG - is the 20-sweep
// "all fine" oracle itself converged? Prints the max |eta| at 1 m and 3 m, the call it peaks at, and eta(t) at 3 m every 8 calls.
TEST_F(WaterTallCellTest, DISABLED_DiagStoneConvergence) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 dims(72, 24, 72);
    float band = 0.5f;
    auto run = [&](bool tallOn, int sweeps, int solver, std::vector<double>* trace) {
        const int keepSolver = WaterCoreGpu::s_pressureSolver;
        WaterCoreGpu::s_pressureSolver = solver;
        WaterGrid g = pond(glm::ivec3(0), dims, 18.0f);
        WaterCoreGpu::Volume* v = make(g);
        double e1 = 0, e3 = 0; int k3 = -1;
        if (v) {
            if (tallOn) tall(*v, g, tallLayer(18.0f, band));
            gpu.step(*v, prm, kDt, 1, sweeps); gpu.settle(*v);
            gpu.queueMomentum(*v, glm::vec3(4.0f, 2.0f - 0.1f, 4.0f), 1.0f / 3.0f, glm::vec3(0.0f, -4.0f * 0.037f, 0.0f));
            WaterGrid out(g.spec());
            for (int k = 0; k < 240; ++k) {
                gpu.step(*v, prm, kDt, 1, sweeps); gpu.settle(*v);
                if (k % 4 == 0) {
                    gpu.download(*v, out);
                    const double a1 = std::abs(columnDepth(out, 45, 36) - 2.0), a3s = columnDepth(out, 63, 36) - 2.0;
                    e1 = std::max(e1, a1);
                    if (std::abs(a3s) > e3) { e3 = std::abs(a3s); k3 = k; }
                    if (trace && k % 8 == 0) trace->push_back(a3s * 1000.0);
                }
            }
            gpu.destroyVolume(v);
        }
        WaterCoreGpu::s_pressureSolver = keepSolver;
        std::printf("    %s sweeps %3d solver %d: |eta| 1 m %.3f mm, 3 m %.3f mm (peak at call %d)\n", tallOn ? "TALL" : "fine", sweeps, solver, e1 * 1000, e3 * 1000, k3);
        return std::make_pair(e1, e3);
    };
    if (std::getenv("TALL_DIAG_BANDS")) {   // the band series, ponds 2 / 3 / 4 m deep, against fine at 80 sweeps (converged) and at 20 (shipped)
        for (float depth : {18.0f, 27.0f, 36.0f}) {
            const glm::ivec3 dd(72, static_cast<int>(depth) + 6, 72);
            auto runD = [&](bool tallOn, int sweeps, float bb) {
                WaterGrid g = pond(glm::ivec3(0), dd, depth);
                WaterCoreGpu::Volume* v = make(g);
                double e1 = 0, e3 = 0; double ms = 0;
                if (!v) return std::make_tuple(e1, e3, ms);
                if (tallOn) tall(*v, g, tallLayer(depth, bb));
                gpu.step(*v, prm, kDt, 1, sweeps); gpu.settle(*v);
                gpu.queueMomentum(*v, glm::vec3(4.0f, depth * kH - 0.1f, 4.0f), 1.0f / 3.0f, glm::vec3(0.0f, -4.0f * 0.037f, 0.0f));
                WaterGrid out(g.spec());
                for (int k = 0; k < 240; ++k) {
                    const auto t0 = std::chrono::steady_clock::now();
                    gpu.step(*v, prm, kDt, 1, sweeps); gpu.settle(*v);
                    ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    if (k % 4 == 0) {
                        gpu.download(*v, out);
                        e1 = std::max(e1, std::abs(columnDepth(out, 45, 36) - depth * kH));
                        e3 = std::max(e3, std::abs(columnDepth(out, 63, 36) - depth * kH));
                    }
                }
                gpu.destroyVolume(v);
                return std::make_tuple(e1, e3, ms / 240.0);
            };
            const auto f80 = runD(false, 80, 0.0f), f20 = runD(false, 20, 0.0f);
            std::printf("  pond %.2f m: fine80 |eta| 1 m %.3f mm 3 m %.3f mm; fine20 1 m %.3f 3 m %.3f (fine20 vs fine80 %+.1f / %+.1f %%), fine20 %.3f ms/call\n", depth * kH,
                        std::get<0>(f80) * 1000, std::get<1>(f80) * 1000, std::get<0>(f20) * 1000, std::get<1>(f20) * 1000,
                        100.0 * (std::get<0>(f20) / std::get<0>(f80) - 1.0), 100.0 * (std::get<1>(f20) / std::get<1>(f80) - 1.0), std::get<2>(f20));
            for (float bb : {0.5f, 0.67f, 0.89f, 1.0f, 1.1f}) {
                const int T = tallLayer(depth, bb);
                if (T < 2) continue;
                const auto t80 = runD(true, 80, bb), t20 = runD(true, 20, bb);
                std::printf("    band %.2f m (floor %.2f m above the bed): tall80 vs fine80 1 m %+.1f %% 3 m %+.1f %% | tall20 vs fine20 1 m %+.1f %% 3 m %+.1f %% | tall20 vs fine80 1 m %+.1f %% 3 m %+.1f %% | tall20 %.3f ms/call\n",
                            bb, (T + 1) * kH,
                            100.0 * (std::get<0>(t80) / std::get<0>(f80) - 1.0), 100.0 * (std::get<1>(t80) / std::get<1>(f80) - 1.0),
                            100.0 * (std::get<0>(t20) / std::get<0>(f20) - 1.0), 100.0 * (std::get<1>(t20) / std::get<1>(f20) - 1.0),
                            100.0 * (std::get<0>(t20) / std::get<0>(f80) - 1.0), 100.0 * (std::get<1>(t20) / std::get<1>(f80) - 1.0), std::get<2>(t20));
            }
        }
        return;
    }
    for (int sw : {20, 40, 80, 160, 320}) {
        const auto f = run(false, sw, 0, nullptr), t = run(true, sw, 0, nullptr);
        std::printf("  sweeps %3d: tall vs fine 1 m %+.1f %%, 3 m %+.1f %%\n", sw, 100.0 * (t.first / f.first - 1.0), 100.0 * (t.second / f.second - 1.0));
    }
    {
        const auto f = run(false, 20, 1, nullptr), t = run(true, 20, 1, nullptr);
        std::printf("  MGPCG: tall vs fine 1 m %+.1f %%, 3 m %+.1f %%\n", 100.0 * (t.first / f.first - 1.0), 100.0 * (t.second / f.second - 1.0));
    }
    std::vector<double> tf20, tt20, tf320, tt320;
    run(false, 20, 0, &tf20); run(true, 20, 0, &tt20); run(false, 320, 0, &tf320); run(true, 320, 0, &tt320);
    std::printf("  eta(t) at 3 m, mm, every 8 calls (fine20 / tall20 / fine320 / tall320):\n");
    for (size_t i = 0; i < tf20.size(); ++i) std::printf("    call %3zu: %+.3f %+.3f %+.3f %+.3f\n", i * 8, tf20[i], tt20[i], i < tf320.size() ? tf320[i] : 0.0, i < tt320.size() ? tt320[i] : 0.0);
}

// ShortWaveMatchesAllFine + TheBooksAreExact (58.14): a stone-sized downward push at the centre of an 8 x 8 m pond 2, 3 and 4 m deep;
// the surface 1 m and 3 m from the centre over 4 s - the largest |eta| with tall cells at the SHIPPED band within 10 % of all fine.
// Both run CONVERGED (80 sweeps): at the shipped 20 the all-fine run is itself 21 % (2 m) to 218 % (4 m) off its own converged answer at
// 3 m (58.14) - an unsettled oracle, which is how the old 2 m-only gate read 11.4 % while the tall-cell error was 28 %. RED control:
// the old 0.5 m band in the 2 m pond misses by more than 10 % (its floor 1.44 m up flattens the stone's 2-4 m waves). The books: the
// reduction's mass every call within 1e-6 of the start, at the shipped 20 sweeps.
TEST_F(WaterTallCellTest, ShortWaveMatchesAllFineAndTheBooksAreExact) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    constexpr int kConverged = 80;
    struct Run { double eta1 = 0, eta3 = 0, drift = 0; };
    auto run = [&](float depth, bool tallOn, float band, int sweeps) {
        const glm::ivec3 dims(64, static_cast<int>(depth) + 8, 64);
        WaterGrid g = pond(glm::ivec3(0), dims, depth);
        WaterCoreGpu::Volume* v = make(g);
        Run r; if (!v) return r;
        if (tallOn) tall(*v, g, tallLayer(depth, band));
        gpu.step(*v, prm, kDt, 1, sweeps); gpu.settle(*v);   // the collapse call
        const double m0 = gridMass(g);
        gpu.queueMomentum(*v, glm::vec3(4.0f, depth * kH - 0.1f, 4.0f), 1.0f / 3.0f, glm::vec3(0.0f, -4.0f * 0.037f, 0.0f));   // ~ the ladder's stone
        WaterGrid out(g.spec());
        for (int k = 0; k < 240; ++k) {
            const GpuStepStats st = gpu.step(*v, prm, kDt, 1, sweeps); gpu.settle(*v);
            r.drift = std::max(r.drift, std::abs(st.totalMass - m0) / m0);
            if (k % 4 == 0) {
                gpu.download(*v, out);
                r.eta1 = std::max(r.eta1, std::abs(columnDepth(out, 40, 32) - depth * kH));
                r.eta3 = std::max(r.eta3, std::abs(columnDepth(out, 56, 32) - depth * kH));
            }
        }
        gpu.destroyVolume(v);
        return r;
    };
    const float band = WaterCoreManager::s_tallBandDefault;
    for (float depth : {16.0f, 24.0f, 32.0f}) {
        const Run fine = run(depth, false, 0.0f, kConverged), tl = run(depth, true, band, kConverged), shipped = run(depth, true, band, kSweeps);
        std::printf("  stone in a %.0f m pond, band %.2f m (floor %.2f m above the bed): max |eta| at 1 m fine %.3f mm tall %.3f mm (%+.1f %%), at 3 m fine %.3f mm tall %.3f mm (%+.1f %%); "
                    "tall at the shipped %d sweeps: mass drift %.2e\n", depth * kH, band, (tallLayer(depth, band) + 1) * kH,
                    fine.eta1 * 1000, tl.eta1 * 1000, 100.0 * (tl.eta1 / fine.eta1 - 1.0), fine.eta3 * 1000, tl.eta3 * 1000, 100.0 * (tl.eta3 / fine.eta3 - 1.0), kSweeps, shipped.drift);
        ASSERT_GT(fine.eta1, 1e-4);
        EXPECT_NEAR(tl.eta1 / fine.eta1, 1.0, 0.10) << depth * kH << " m pond, 1 m";
        EXPECT_NEAR(tl.eta3 / fine.eta3, 1.0, 0.10) << depth * kH << " m pond, 3 m";
        EXPECT_LT(tl.drift, 1e-6);
        EXPECT_LT(shipped.drift, 1e-6);
    }
    const Run fine2 = run(16.0f, false, 0.0f, kConverged), old = run(16.0f, true, 0.5f, kConverged);
    std::printf("  RED control, the old 0.5 m band in the 2 m pond: 1 m %+.1f %%, 3 m %+.1f %%\n", 100.0 * (old.eta1 / fine2.eta1 - 1.0), 100.0 * (old.eta3 / fine2.eta3 - 1.0));
    EXPECT_GT(std::abs(old.eta3 / fine2.eta3 - 1.0), 0.10) << "the red control: the old band must miss - else the gate measures nothing";
}

// TallCellsAcrossChunkSeam (the chunk-independence shape): the same tall pond at x 0 and translated by exactly one chunk (288 cells =
// 36 bricks: the same brick alignment) - every cell bit-identical after 60 ticks with a push.
TEST_F(WaterTallCellTest, TallCellsAcrossChunkSeam) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 dims(72, 24, 36);
    auto run = [&](const glm::ivec3& origin) {
        WaterGrid g = pond(origin, dims, 18.0f);
        WaterCoreGpu::Volume* v = make(g);
        WaterGrid out(g.spec());
        if (!v) return out;
        tall(*v, g, tallLayer(18.0f, 0.5f));
        gpu.step(*v, prm, kDt, 1, kSweeps);
        gpu.queueMomentum(*v, glm::vec3(origin) * kH + glm::vec3(4.0f, 1.9f, 2.0f), 1.0f / 3.0f, glm::vec3(0.1f, -0.15f, 0.0f));   // world metres
        for (int k = 0; k < 60; ++k) gpu.step(*v, prm, kDt, 1, kSweeps);
        gpu.settle(*v);
        gpu.download(*v, out);
        gpu.destroyVolume(v);
        return out;
    };
    WaterGrid a = run(glm::ivec3(0, 0, 0)), b = run(glm::ivec3(288 - 32, 0, 0));   // x 256-327: across the seam at 288, the same brick alignment
    long differ = 0;
    for (size_t i = 0; i < a.fData().size(); ++i) if (!(a.fData()[i] == b.fData()[i])) ++differ;
    for (size_t i = 0; i < a.uData().size(); ++i) if (!(a.uData()[i] == b.uData()[i])) ++differ;
    std::printf("  seam: %ld sites differ between the pond at x 0 and the pond across the chunk seam\n", differ);
    EXPECT_EQ(differ, 0);
}

// DIAG: the stone in a 24 x 24 m, 2 m pond - does the tall layer stay stable as the pond widens (its 2-D solve converges slower), and
// what does a call cost, fine vs tall (B 0.5 m), at the shipped tall sweep count and at 40
TEST_F(WaterTallCellTest, DISABLED_DiagWidePond) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 dims(216, 24, 216);
    for (int mode = 0; mode < 3; ++mode) {
        WaterGrid g = pond(glm::ivec3(0), dims, 18.0f);
        WaterCoreGpu::Volume* v = make(g);
        if (!v) return;
        const int shipped = WaterCoreGpu::s_tallSweeps;
        if (mode == 2) WaterCoreGpu::s_tallSweeps = 40;
        if (mode > 0) tall(*v, g, tallLayer(18.0f, 0.5f));
        gpu.step(*v, prm, kDt, 1, kSweeps); gpu.settle(*v);
        gpu.queueMomentum(*v, glm::vec3(12.0f, 1.9f, 12.0f), 1.0f / 3.0f, glm::vec3(0.0f, -0.148f, 0.0f));
        WaterGrid out(g.spec());
        double ms = 0, eta1 = 0, eta3 = 0, keMax = 0; int calls = 0;
        for (int k = 0; k < 300; ++k) {
            const auto t0 = std::chrono::steady_clock::now();
            const GpuStepStats st = gpu.step(*v, prm, kDt, 1, kSweeps); gpu.settle(*v);
            if (k >= 10) { ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++calls; }
            keMax = std::max(keMax, st.kineticEnergy);
            if (k % 10 == 0) {
                gpu.download(*v, out);
                eta1 = std::max(eta1, std::abs(columnDepth(out, 117, 108) - 2.0)); eta3 = std::max(eta3, std::abs(columnDepth(out, 135, 108) - 2.0));
                if (k % 60 == 0) std::printf("    %s k %3d: KE %.3e maxSpeed %.3f residual %.2e substeps %d\n", mode == 0 ? "fine" : (mode == 1 ? "tall20" : "tall40"), k, st.kineticEnergy, st.maxSpeed, st.rbgsResidualMax, st.substepsLast);
            }
        }
        std::printf("  24 x 24 m 2 m pond, %s: max |eta| 1 m %.2f mm, 3 m %.2f mm, KE max %.3e, ms/call %.3f\n", mode == 0 ? "fine" : (mode == 1 ? "tall, 20 tall sweeps" : "tall, 40 tall sweeps"), eta1 * 1000, eta3 * 1000, keMax, ms / calls);
        WaterCoreGpu::s_tallSweeps = shipped;
        gpu.destroyVolume(v);
    }
}

// DIAG (28): what a dispatch and a barrier cost on this GPU by themselves - 1000 dispatches of an empty kernel, with and without a
// barrier after each, at 1 / 64 / 1024 workgroups
TEST_F(WaterTallCellTest, DISABLED_DiagLaunchCost) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    WaterGrid g = pond(glm::ivec3(0), glm::ivec3(72, 24, 72), 3.0f);
    WaterCoreGpu::Volume* v = make(g);
    if (!v) return;
    for (int groups : {1, 64, 1024})
        for (int bar = 1; bar >= 0; --bar) {
            double best = 1e9;
            for (int r = 0; r < 3; ++r) best = std::min(best, gpu.diagLaunchCost(*v, 1000, groups, bar != 0));
            std::printf("  1000 dispatches x %4d workgroups, %s: %.3f ms (%.2f us each)\n", groups, bar ? "a barrier after each" : "no barriers", best, best);
        }
    gpu.destroyVolume(v);
}

// DIAG (27.22d): the live engine lost the water under the tall layer (one brick layer, every column) - the tests did not. The live
// differences one at a time: the partial wake ON, the async calls, an upload between calls (a write)
TEST_F(WaterTallCellTest, DISABLED_DiagLiveDifferences) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 dims(72, 24, 72);
    for (int variant = 0; variant < 4; ++variant) {
        WaterGrid g = pond(glm::ivec3(0, 144, 0), dims, 18.0f);
        WaterCoreGpu::Volume* v = make(g);
        if (!v) return;
        if (variant == 1 || variant == 3) gpu.setPartialWake(*v, true);
        if (variant == 2 || variant == 3) gpu.setAsync(*v, true);
        const double m0 = gridMass(g);
        tall(*v, g, tallLayer(18.0f, 0.5f));
        double worst = 0.0; GpuStepStats st;
        for (int k = 0; k < 120; ++k) {
            if (k == 10) gpu.queueMomentum(*v, glm::vec3(4.0f, 16.0f + 1.9f, 4.0f), 1.0f / 3.0f, glm::vec3(0.0f, -0.148f, 0.0f));
            st = gpu.step(*v, prm, kDt, 1, kSweeps);
            gpu.settle(*v);
            st = v->pend.st;
            if (k > 1 && st.totalMass > 0) worst = std::max(worst, std::abs(st.totalMass - m0));
        }
        WaterGrid out(g.spec()); gpu.download(*v, out);
        std::printf("  variant %d (partial wake %d, async %d): tall active %d, mass %.4f -> grid %.4f, worst reduction error %.4f m^3\n",
                    variant, int(variant == 1 || variant == 3), int(variant >= 2), int(v->tallActive), m0, gridMass(out), worst);
        gpu.destroyVolume(v);
    }
}

// TheBooksSurviveAWrite (27.22d - the live engine lost one brick layer under the floor at each write): a tall pond, the host downloads it
// (the tall cells spread back), writes nothing, uploads it, steps - the water exactly as before. RED CONTROL: the old order (upload clears
// the tall state at its end) must lose the water under the floor.
TEST_F(WaterTallCellTest, TheBooksSurviveAWrite) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 dims(72, 24, 72);
    for (int red = 1; red >= 0; --red) {
        WaterCoreGpu::s_uploadKeepsTallForTest = red != 0;
        WaterGrid g = pond(glm::ivec3(0, 144, 0), dims, 18.0f);
        WaterCoreGpu::Volume* v = make(g);
        ASSERT_NE(v, nullptr);
        const double m0 = gridMass(g);
        tall(*v, g, tallLayer(18.0f, 0.5f));
        for (int k = 0; k < 10; ++k) gpu.step(*v, prm, kDt, 1, kSweeps);
        gpu.settle(*v);
        ASSERT_TRUE(v->tallActive);
        WaterGrid host(g.spec());
        gpu.download(*v, host);   // the manager's syncFromGpu before a write
        gpu.upload(*v, host);     // ... and the upload after it
        for (int k = 0; k < 5; ++k) gpu.step(*v, prm, kDt, 1, kSweeps);
        gpu.settle(*v);
        WaterGrid out(g.spec()); gpu.download(*v, out);
        std::printf("  %s a write to a tall pond: mass %.6f -> host %.6f -> after the upload %.6f m^3\n", red ? "RED (the old order):" : "fixed:", m0, gridMass(host), gridMass(out));
        if (red) EXPECT_LT(gridMass(out), m0 - 1.0) << "the red control must lose the water under the floor";
        else EXPECT_NEAR(gridMass(out), m0, 1e-4 * m0);
        gpu.destroyVolume(v);
    }
    WaterCoreGpu::s_uploadKeepsTallForTest = false;
}

// DIAG (27.22f): the partial wake through the manager with tall cells on vs off - frozen columns over time, the tall state
TEST_F(WaterTallCellTest, DISABLED_DiagPartialWakeWithTall) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    for (float band : {0.0f, 0.5f}) {
        auto state = [](const glm::ivec3& m) -> int { return m.y < 0 ? 1 : 0; };
        WaterCoreManager mgr(state);
        std::string err;
        ASSERT_TRUE(mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) << err;
        const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(19, 1, 9), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
        ASSERT_TRUE(id);
        mgr.setTallBand(id, band);
        mgr.setPartialWake(id, true);
        mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(19, 0, 9), 1.0f, nullptr);
        AvRecord rec;
        for (int k = 0; k < 420; ++k) {
            if (k == 120) mgr.addImpulse(glm::vec3(2.0f, 0.9f, 5.0f), 1.0f / 3.0f, 4.0f, glm::vec3(0.0f, -1.0f, 0.0f));
            mgr.step(id, 1, 1.0f / 60.0f, &rec);
            const AvRecord* r = mgr.find(id);
            if (r && (k % 20 == 0 || (k > 118 && k < 130)))
                std::printf("  band %.1f k %3d: tall %d (%s) awake %d frozen %d KE %.3e mass %.4f\n", band, k, int(r->tallActive), r->tallReason.c_str(), r->awakeColumns, r->frozenColumns, rec.kineticEnergy, rec.mass);
        }
    }
}

// TheImpulseRulesOnTheDevice (27.23 W1d.2): a stone impulse and a blast applied to the same water by the CPU rules (WaterSolver::
// addImpulse / addRadialImpulse on a downloaded copy) and by the device records (queueImpulse / queueRadialImpulse, applied without a
// step) - every face of every stored brick equal within float rounding of the face positions (the device works in metres from the
// grid's origin, the CPU in world metres).
TEST_F(WaterTallCellTest, TheImpulseRulesOnTheDevice) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 origin(288 - 40, 144, 0), dims(180, 18, 90);   // 20 x 2 x 10 m, 1 m deep, across a chunk seam
    WaterGrid g = pond(origin, dims, 9.0f);
    WaterCoreGpu::Volume* v = make(g);
    ASSERT_NE(v, nullptr);
    const glm::vec3 o = glm::vec3(origin) * kH;
    const glm::vec3 stone = o + glm::vec3(5.0f, 0.9f, 5.0f), blast = o + glm::vec3(14.0f, 0.8f, 5.0f);
    // the CPU rules on a copy of what the device holds
    WaterGrid cpu(g.spec());
    gpu.download(*v, cpu);
    SolidQuery air = [](const glm::ivec3&) { return Occ::Air; };
    {
        WaterSolver s(cpu, air);
        s.addImpulse(stone, 0.5f, 4.0f, glm::vec3(0.0f, -1.0f, 0.0f));
        s.addRadialImpulse(blast, 1.5f, 3.0f, 0.3f);
    }
    // the device records
    gpu.queueImpulse(*v, stone, 0.5f, glm::vec3(0.0f, -4.0f, 0.0f));
    gpu.queueRadialImpulse(*v, blast, 1.5f, 3.0f, 0.3f, 20.0f);
    gpu.applyQueuedMomentumForTest(*v);
    WaterGrid dev(g.spec());
    gpu.download(*v, dev);
    double worst = 0.0; long differ = 0, kicked = 0;
    auto cmp = [&](const std::vector<float>& a, const std::vector<float>& b, const std::vector<float>& before) {
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i] != before[i] || b[i] != before[i]) ++kicked;
            const double d = std::abs(static_cast<double>(a[i]) - b[i]);
            worst = std::max(worst, d);
            if (d > 1e-4) ++differ;   // float rounding of the positions: ~1e-5 relative x 3 m/s (a wrong face would be off by up to 3 m/s)
        }
    };
    WaterGrid before(g.spec()); gpu.download(*v, before);   // (after the records - only for the count below: re-read the start)
    WaterGrid start(g.spec());
    {   // the untouched start for the kicked-face count
        WaterCoreGpu::Volume* v2 = make(g); gpu.download(*v2, start); gpu.destroyVolume(v2);
    }
    cmp(cpu.uData(), dev.uData(), start.uData()); cmp(cpu.vData(), dev.vData(), start.vData()); cmp(cpu.wData(), dev.wData(), start.wData());
    std::printf("  the impulse rules: %ld faces kicked, %ld differ by > 1e-4 m/s, worst %.2e m/s\n", kicked, differ, worst);
    EXPECT_GT(kicked, 100);
    EXPECT_EQ(differ, 0) << "the device applies the CPU's rules";
    gpu.destroyVolume(v);
}

// WritesGoInPlace (27.23 W1d.2): through the manager, a stone impulse and a blast on a 20 x 10 m pond go to the device (no download,
// no upload) - counted as such, cheaper than the round trip, the books exact
TEST_F(WaterTallCellTest, WritesGoInPlace) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    struct Out { double mass0 = 0, mass1 = 0, ms = 0; long inPlace = 0, roundTrip = 0; };
    auto run = [&](bool roundTrip) {
        Out o;
        WaterCoreManager::s_writesRoundTripForTest = roundTrip;
        auto state = [](const glm::ivec3& m) -> int { return m.y < 0 ? 1 : 0; };
        WaterCoreManager mgr(state);
        std::string err;
        EXPECT_TRUE(mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) << err;
        mgr.setDroplets(false);
        const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(19, 1, 9), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
        EXPECT_TRUE(id);
        mgr.setAutoSleep(id, false);
        mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(19, 0, 9), 1.0f, nullptr);
        AvRecord rec;
        for (int k = 0; k < 60; ++k) mgr.step(id, 1, 1.0f / 60.0f, &rec);
        o.mass0 = mgr.totalMass();
        for (int k = 0; k < 90; ++k) {
            const auto t0 = std::chrono::steady_clock::now();
            if (k == 0) mgr.addImpulse(glm::vec3(5.0f, 0.9f, 5.0f), 0.5f, 4.0f, glm::vec3(0.0f, -1.0f, 0.0f));
            if (k == 30) mgr.addRadialImpulse(glm::vec3(14.0f, 0.8f, 5.0f), 1.5f, 3.0f, 0.3f);
            mgr.step(id, 1, 1.0f / 60.0f, &rec);
            if (k == 0 || k == 30) o.ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        o.mass1 = mgr.totalMass();
        const AvRecord* r = mgr.find(id);
        if (r) { o.inPlace = r->writesInPlace; o.roundTrip = r->writesRoundTrip; }
        WaterCoreManager::s_writesRoundTripForTest = false;
        return o;
    };
    const Out a = run(false), b = run(true);
    std::printf("  in place: %ld in place / %ld round trips, the two writes + their calls %.1f ms, mass %.6f -> %.6f | round trip: %ld / %ld, %.1f ms\n",
                a.inPlace, a.roundTrip, a.ms, a.mass0, a.mass1, b.inPlace, b.roundTrip, b.ms);
    EXPECT_EQ(a.inPlace, 2); EXPECT_EQ(a.roundTrip, 0); EXPECT_EQ(b.roundTrip, 2);
    EXPECT_LT(a.ms, b.ms);
    EXPECT_NEAR(a.mass1, a.mass0, 1e-3);
}

// ALakeOverTheOldCapRuns (27.23 W1d, red first: refused with the cap's message before): a 60 x 60 m lake 2 m deep in a 3 m box (7.9 M
// cells at 1/9 m) through the manager - created, filled, at rest (tall cells made), a stone, 4 s - the books exact, the device memory by
// the water (bricks stored, pool grows), the call's GPU time reported. RED CONTROL: the same box on the CPU reference is still refused.
TEST_F(WaterTallCellTest, ALakeOverTheOldCapRuns) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    auto state = [](const glm::ivec3& m) -> int { return m.y < 0 ? 1 : 0; };
    WaterCoreManager mgr(state);
    std::string err;
    ASSERT_TRUE(mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) << err;
    mgr.setDroplets(false);
    EXPECT_EQ(mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(59, 2, 59), kWaterCellSizeM, "eulerian", &err, "cpu", 0), 0) << "the CPU reference keeps its cap";
    std::printf("  the CPU reference: %s\n", err.c_str());
    const auto t0 = std::chrono::steady_clock::now();
    const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(59, 2, 59), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
    const double createMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ASSERT_TRUE(id) << err;
    mgr.setAutoSleep(id, false);
    if (std::getenv("LAKE_TALL_OFF")) mgr.setTallBand(id, 0.0f);   // the comparison run
    const auto t1 = std::chrono::steady_clock::now();
    mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(59, 1, 59), 1.0f, nullptr);
    const double placeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    const double placed = mgr.totalMass();
    AvRecord rec;
    for (int k = 0; k < 90; ++k) mgr.step(id, 1, 1.0f / 60.0f, &rec);
    const AvRecord* r = mgr.find(id);
    std::printf("  lake 60 x 60 m 2 m deep (%zu cells): create %.0f ms, fill %.0f ms; at rest: tall %d (%d columns, %s), bricks %d, pool grows %ld\n",
                static_cast<size_t>(540) * 27 * 540, createMs, placeMs, r ? int(r->tallActive) : -1, r ? r->tallColumns : -1, r ? r->tallReason.c_str() : "", r ? r->gpuBricks : -1, r ? r->gpuPoolGrows : -1L);
    mgr.addImpulse(glm::vec3(30.0f, 1.9f, 30.0f), 0.5f, 4.0f, glm::vec3(0.0f, -1.0f, 0.0f));
    std::vector<double> ms;
    for (int k = 0; k < 240; ++k) {
        mgr.step(id, 1, 1.0f / 60.0f, &rec); r = mgr.find(id); if (r && k > 5) ms.push_back(r->gpuDeviceMs);
        if (r && k % 40 == 0) std::printf("    k %3d: regrids %ld offs %ld (%s) dispatches %d | solver %.2f ms, awake %d, frozen %d, moving %d, bricks %d, KE %.2e\n", k, r->tallRegrids, r->tallOffs, r->tallLastOff.c_str(), r->gpuDispatches, r->gpuDeviceMs, r->awakeColumns, r->frozenColumns, r->movingColumns, r->gpuBricks, rec.kineticEnergy);
    }
    std::sort(ms.begin(), ms.end());
    r = mgr.find(id);
    const double end = mgr.totalMass();
    std::printf("  after the stone: solver median %.2f ms (max %.2f), bricks %d, awake %d / frozen %d columns, tall %d, writes in place %ld; water %.4f -> %.4f m^3\n",
                ms.empty() ? 0.0 : ms[ms.size() / 2], ms.empty() ? 0.0 : ms.back(), r ? r->gpuBricks : -1, r ? r->awakeColumns : -1, r ? r->frozenColumns : -1, r ? int(r->tallActive) : -1,
                r ? r->writesInPlace : -1L, placed, end);
    EXPECT_GT(placed, 7199.0);
    EXPECT_NEAR(end + (r ? r->residueDropped : 0.0), placed, 1e-2) << "the books";
    EXPECT_TRUE(r && r->tallActive) << "a 2 m lake makes tall cells";
}

// TheRestSumsFollowTheAwakeWater (27.23 W1e, red first): the rest reductions over the AWAKE bricks only, the frozen columns' units
// kept on the device (WaterCoreGpu::s_unitCache), give the same call - every call's KE, max |df|, mass, max speed, substeps, awake
// and frozen counts EQUAL (float for float) and the end state bit for bit - as reducing every stored brick, through a stone, tall
// cells made while columns are frozen (the regrid writes them), a blast and water uploaded into the frozen far end (frozen columns
// stay frozen across an upload). RED CONTROL: the cache that ignores the refresh (s_unitCacheStaleForTest) misses that water.
TEST_F(WaterTallCellTest, TheRestSumsFollowTheAwakeWater) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    const glm::ivec3 origin(288 - 40, 144, 0), dims(360, 18, 90);   // 40 x 2 x 10 m, 1 m deep, across a chunk seam
    struct Call { float ke = 0, dF = 0, speed = 0; double mass = 0; int sub = 0, awake = 0, frozen = 0, reduceSlots = 0; bool cached = false; };
    auto run = [&](bool cache, bool stale, std::vector<Call>& calls, WaterGrid& end, int& frozenInPatch) {
        WaterCoreGpu::s_unitCache = cache; WaterCoreGpu::s_unitCacheStaleForTest = stale; WaterCoreGpu::s_columnRestTicks = 30;
        WaterGrid g = pond(origin, dims, 9.0f);
        WaterCoreGpu::Volume* v = make(g);
        if (!v) return;
        gpu.setPartialWake(*v, true);
        const glm::vec3 o = glm::vec3(origin) * kH;
        std::string err;
        for (int k = 0; k < 330; ++k) {
            if (k == 0) gpu.queueImpulse(*v, o + glm::vec3(3.0f, 0.9f, 5.0f), 0.5f, glm::vec3(0.0f, -4.0f, 0.0f));
            if (k == 60) { const int T = tallLayer(9.0f, 0.5f); EXPECT_TRUE(gpu.setTall(*v, T, openHeights(g, T), &err)) << err; }
            if (k == 150) gpu.queueRadialImpulse(*v, o + glm::vec3(6.0f, 0.8f, 5.0f), 1.5f, 3.0f, 0.3f, 20.0f);
            if (k == 200) {   // water placed into the far end by an upload (the round-trip write path)
                frozenInPatch = 0;
                for (int bz = 0; bz < v->bn.z; ++bz) for (int bx = 0; bx < v->bn.x; ++bx) {
                    const int x0 = bx * 8 - v->o.x;
                    if (x0 >= 324 && x0 < 352 && v->colFrozen.size() == static_cast<size_t>(v->bn.x) * v->bn.z && v->colFrozen[static_cast<size_t>(bx) + static_cast<size_t>(v->bn.x) * bz]) ++frozenInPatch;
                }
                WaterGrid cur(g.spec()); gpu.download(*v, cur);
                for (int z = 30; z < 60; ++z) for (int x = 328; x < 352; ++x) cur.f(x, 9, z) = 0.5f;
                gpu.upload(*v, cur);
            }
            const GpuStepStats st = gpu.step(*v, prm, kDt, 1, kSweeps);
            calls.push_back({static_cast<float>(st.kineticEnergy), static_cast<float>(st.maxDeltaF), static_cast<float>(st.maxSpeed), st.totalMass,
                             st.substepsLast, st.awakeColumns, st.frozenColumns, st.reduceSlots, st.reduceCached});
        }
        end = WaterGrid(g.spec()); gpu.download(*v, end);
        gpu.destroyVolume(v);
        WaterCoreGpu::s_unitCache = true; WaterCoreGpu::s_unitCacheStaleForTest = false; WaterCoreGpu::s_columnRestTicks = 0;
    };
    std::vector<Call> a, b, c;
    WaterGrid ea(GridSpec{origin, dims, kH}), eb(GridSpec{origin, dims, kH}), ec(GridSpec{origin, dims, kH});
    int fa = 0, fb = 0, fc = 0;
    run(false, false, a, ea, fa);
    run(true, false, b, eb, fb);
    run(true, true, c, ec, fc);
    ASSERT_EQ(a.size(), b.size()); ASSERT_EQ(a.size(), c.size());
    int differ = 0, firstDiffer = -1, cachedCalls = 0; double slotsA = 0, slotsB = 0;
    for (size_t k = 0; k < a.size(); ++k) {
        const bool same = a[k].ke == b[k].ke && a[k].dF == b[k].dF && a[k].speed == b[k].speed && a[k].mass == b[k].mass && a[k].sub == b[k].sub
                          && a[k].awake == b[k].awake && a[k].frozen == b[k].frozen;
        if (!same) { ++differ; if (firstDiffer < 0) firstDiffer = static_cast<int>(k); }
        cachedCalls += b[k].cached; slotsA += a[k].reduceSlots; slotsB += b[k].reduceSlots;
    }
    long cellsDiffer = 0;
    for (size_t i = 0; i < ea.fData().size(); ++i) cellsDiffer += ea.fData()[i] != eb.fData()[i];
    for (size_t i = 0; i < ea.uData().size(); ++i) cellsDiffer += ea.uData()[i] != eb.uData()[i];
    for (size_t i = 0; i < ea.vData().size(); ++i) cellsDiffer += ea.vData()[i] != eb.vData()[i];
    for (size_t i = 0; i < ea.wData().size(); ++i) cellsDiffer += ea.wData()[i] != eb.wData()[i];
    double staleMiss = 0.0;
    for (size_t k = 200; k < a.size(); ++k) staleMiss = std::max(staleMiss, std::abs(c[k].mass - a[k].mass));
    if (firstDiffer >= 0) std::printf("  first differing call %d: A ke %.9g dF %.9g speed %.9g mass %.9f sub %d awake %d | B ke %.9g dF %.9g speed %.9g mass %.9f sub %d awake %d\n",
                                      firstDiffer, a[firstDiffer].ke, a[firstDiffer].dF, a[firstDiffer].speed, a[firstDiffer].mass, a[firstDiffer].sub, a[firstDiffer].awake,
                                      b[firstDiffer].ke, b[firstDiffer].dF, b[firstDiffer].speed, b[firstDiffer].mass, b[firstDiffer].sub, b[firstDiffer].awake);
    std::printf("  %zu calls: %d differ, %ld end values differ; cached %d calls, slots reduced a call %.0f (all) vs %.0f (cached); frozen columns in the far patch at the upload %d; "
                "the stale cache misses up to %.4f m^3 (the upload added %.4f)\n",
                a.size(), differ, cellsDiffer, cachedCalls, slotsA / a.size(), slotsB / b.size(), fb, staleMiss, 24.0 * 30.0 * 0.5 * kH * kH * kH);
    EXPECT_EQ(differ, 0) << "the cached reductions decide exactly as the full ones";
    EXPECT_EQ(cellsDiffer, 0);
    EXPECT_GT(cachedCalls, 100) << "the cache is used";
    EXPECT_LT(slotsB, 0.8 * slotsA) << "and reduces fewer bricks";
    EXPECT_GT(fb, 0) << "the far patch is frozen when the water lands (else the red control proves nothing)";
    EXPECT_GT(staleMiss, 0.1) << "RED CONTROL: a cache that ignores the refresh misses the uploaded water";
}

// DiagLakeRipple (27.23 W1e step 0): the stone in the 60 x 60 m lake - the ripple's height (max |surface - rest| over the drawn surface)
// in 2 m rings round the stone, every 0.5 s, beside the awake count: is the spreading wake a wave above the freeze test, and how big?
TEST_F(WaterTallCellTest, DISABLED_DiagLakeRipple) {
    if (!isVulkanAvailable()) GTEST_SKIP();
    if (const char* q = std::getenv("LAKE_QS")) WaterCoreGpu::s_columnQuietScale = static_cast<float>(std::atof(q));
    std::printf("  quiet scale %.1f\n", WaterCoreGpu::s_columnQuietScale);
    auto state = [](const glm::ivec3& m) -> int { return m.y < 0 ? 1 : 0; };
    WaterCoreManager mgr(state);
    std::string err;
    ASSERT_TRUE(mgr.initGpu(device, physicalDevice, queue, queueFamilyIndex, "shaders", &err)) << err;
    mgr.setDroplets(false);
    const int id = mgr.create(glm::ivec3(0, 0, 0), glm::ivec3(59, 2, 59), kWaterCellSizeM, "eulerian", &err, "gpu", 0);
    ASSERT_TRUE(id) << err;
    mgr.setAutoSleep(id, false);
    mgr.placeBox(glm::ivec3(0, 0, 0), glm::ivec3(59, 1, 59), 1.0f, nullptr);
    AvRecord rec;
    for (int k = 0; k < 90; ++k) mgr.step(id, 1, 1.0f / 60.0f, &rec);
    mgr.surfaceFields();
    float rest = 0.0f, top = 0.0f;
    mgr.surfaceAtWorld(10.0f, 10.0f, rest, top);
    std::printf("  rest %.5f m\n", rest);
    mgr.addImpulse(glm::vec3(30.0f, 1.9f, 30.0f), 0.5f, 4.0f, glm::vec3(0.0f, -1.0f, 0.0f));
    double msSum = 0; int msN = 0;
    for (int k = 1; k <= 900; ++k) {
        mgr.step(id, 1, 1.0f / 60.0f, &rec);
        if (const AvRecord* q = mgr.find(id)) { msSum += q->gpuDeviceMs; ++msN; }
        if (k % 60) continue;
        mgr.surfaceFields();
        double ring[15] = {0};
        for (float x = 0.5f; x < 60.0f; x += 0.25f) for (float z = 30.0f; z < 30.13f; z += 0.25f) {   // the +x half line through the stone
            float lv = 0.0f, tp = 0.0f;
            if (!mgr.surfaceAtWorld(x, z, lv, tp)) continue;
            const float r = std::abs(x - 30.0f);
            const int b = std::min(14, static_cast<int>(r / 2.0f));
            ring[b] = std::max(ring[b], static_cast<double>(std::abs(lv - rest)));
        }
        const AvRecord* r = mgr.find(id);
        std::printf("  t %4.1f s mean %.2f ms awake %4d moving %4d | mm by 2 m ring:", k / 60.0, msN ? msSum / msN : 0.0, r ? r->awakeColumns : -1, r ? r->movingColumns : -1);
        msSum = 0; msN = 0;
        for (double v : ring) std::printf(" %6.3f", v * 1000.0);
        std::printf("\n");
        if (r) std::printf("      dispatches %d, bricks %d, tall %d (%s), regrids %ld\n", r->gpuDispatches, r->gpuBricks, int(r->tallActive), r->tallReason.c_str(), r->tallRegrids);
        if (k % 180 == 120) WaterCoreManager::setKernelTiming(true, true);
        if (k % 180 == 0) {
            long calls = 0;
            auto st = WaterCoreManager::kernelTiming(calls);
            std::sort(st.begin(), st.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            std::printf("      stages (%ld calls, ms a call):", calls);
            for (size_t i = 0; i < st.size() && i < 8; ++i) std::printf(" %s %.2f", st[i].first.c_str(), calls ? st[i].second / calls : 0.0);
            std::printf("\n");
            WaterCoreManager::setKernelTiming(false, true);
        }
    }
    WaterCoreGpu::s_columnQuietScale = WaterCoreGpu::kColumnQuietScaleDefault;
}
