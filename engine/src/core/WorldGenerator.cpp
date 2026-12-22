#include "core/WorldGenerator.h"
#include "core/voxfound/FloraRecords.h"
#include "core/voxfound/FloraPlan.h"
#include <chrono>
#include <atomic>
#include <thread>
#include "core/WorldForgePlan.h"
#include "core/BasinRimCorrector.h"
#include "core/WorldForgeBuildService.h"   // M6-8a: settlementParamsFor
#include "core/SettlementBuildService.h"   // M6-8a: the map-only plan
#include "core/SettlementMap.h"
#include "core/WorldRecipe.h"
#include "core/MapCoarseSource.h"
#include "core/MacroErosion.h"
#include "core/WaterSpansForChunk.h"
#include "core/HydrologyMap.h"
#include "core/FinePonds.h"
#include "core/FlowField.h"
#include "core/WorldConstants.h"
#include "core/ContinuousGround.h"
#include "utils/Logger.h"
#include <algorithm>
#include <unordered_map>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <cmath>
#include <climits>
#include <iostream>
#include <string>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>

namespace Phyxel {

// M4a: the hydrology box edge inset shared by the civ pin margin, the box-plan demand clipping
// and the D28 stamp's box test — one constant so the fine road and the macro stamp meet.
constexpr float kBoxEdgeInsetU = 512.0f;

using json = nlohmann::json;

// ─────────────────────────────────────────────────────────────────────────────
// Free-function terrain noise (docs/TerrainGenerationV2.md P0).
//
// The coarse-model source and the Layer-1 ridged detail both need noise that is a PURE
// function of (position, seed) — no WorldGenerator instance — so a copied generator (the
// streaming worker) samples identically. These carry the noise seed EXPLICITLY. The member
// WorldGenerator::noise3D/perlinNoise3D/etc. now delegate here, so behavior is unchanged and
// the seam-critical "do not mask the lattice index" property is preserved verbatim.
// ─────────────────────────────────────────────────────────────────────────────
namespace {

int tnHash(int x, int y, int z, uint32_t seed) {
    x = ((x >> 16) ^ x) * 0x45d9f3b;
    x = ((x >> 16) ^ x) * 0x45d9f3b;
    x = (x >> 16) ^ x;
    y = ((y >> 16) ^ y) * 0x45d9f3b;
    y = ((y >> 16) ^ y) * 0x45d9f3b;
    y = (y >> 16) ^ y;
    z = ((z >> 16) ^ z) * 0x45d9f3b;
    z = ((z >> 16) ^ z) * 0x45d9f3b;
    z = (z >> 16) ^ z;
    return (x ^ y ^ z) + static_cast<int>(seed);
}

float tnFade(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }
float tnLerp(float a, float b, float t) { return a + t * (b - a); }

float tnGrad(int hash, float x, float y, float z) {
    int h = hash & 15;
    float u = h < 8 ? x : y;
    float v = h < 4 ? y : h == 12 || h == 14 ? x : z;
    return ((h & 1) == 0 ? u : -u) + ((h & 2) == 0 ? v : -v);
}

// Gradient-noise lattice. NOTE: the lattice index is deliberately NOT masked with & 255 —
// masking creates a hard several-voxel cliff at every multiple of 256 (world coord 0, chunk
// edges). See the original comment in noise3D; preserved here verbatim.
// M1 ColumnCostBench instrument (docs/WorldForgeV2Plan.md §9): one "noise eval" = one call of the
// base 3-D gradient noise (an fbm with N octaves counts N). Thread-local so worker generators do
// not contend; read through WorldGenerator::noiseEvalsThisThread().
thread_local uint64_t t_noiseEvals = 0;
// M1e audit: the column-sampling share of chunk generation is MEASURED, not inferred from an
// assumed ns/eval. Microseconds spent in the fresh column loop of columnsForChunk on this thread.
thread_local uint64_t t_columnSampleUs = 0;
thread_local uint64_t t_columnBlocks = 0;   // fresh 32x32 blocks sampled on this thread (column cache misses)
// Per-phase split of sampleColumn (M1e audit: the column owns ~94 % of generateChunk, so WHICH part
// matters). Indices: see WorldGenerator::kColumnPhaseNames.
thread_local uint64_t t_colPhaseNs[WorldGenerator::kColumnPhaseCount] = {};   // nanoseconds: a column is ~1-400 us
std::atomic<uint64_t> g_colPhaseNs[WorldGenerator::kColumnPhaseCount] = {};   // process-wide copy for the perf recorder

float tnNoise3D(float x, float y, float z, uint32_t seed) {
    ++t_noiseEvals;
    int xi = static_cast<int>(std::floor(x));
    int yi = static_cast<int>(std::floor(y));
    int zi = static_cast<int>(std::floor(z));
    float xf = x - std::floor(x);
    float yf = y - std::floor(y);
    float zf = z - std::floor(z);
    float u = tnFade(xf), v = tnFade(yf), w = tnFade(zf);
    int aaa = tnHash(xi, yi, zi, seed);
    int aba = tnHash(xi, yi + 1, zi, seed);
    int aab = tnHash(xi, yi, zi + 1, seed);
    int abb = tnHash(xi, yi + 1, zi + 1, seed);
    int baa = tnHash(xi + 1, yi, zi, seed);
    int bba = tnHash(xi + 1, yi + 1, zi, seed);
    int bab = tnHash(xi + 1, yi, zi + 1, seed);
    int bbb = tnHash(xi + 1, yi + 1, zi + 1, seed);
    float x1 = tnLerp(tnGrad(aaa, xf, yf, zf), tnGrad(baa, xf - 1, yf, zf), u);
    float x2 = tnLerp(tnGrad(aba, xf, yf - 1, zf), tnGrad(bba, xf - 1, yf - 1, zf), u);
    float y1 = tnLerp(x1, x2, v);
    x1 = tnLerp(tnGrad(aab, xf, yf, zf - 1), tnGrad(bab, xf - 1, yf, zf - 1), u);
    x2 = tnLerp(tnGrad(abb, xf, yf - 1, zf - 1), tnGrad(bbb, xf - 1, yf - 1, zf - 1), u);
    float y2 = tnLerp(x1, x2, v);
    return tnLerp(y1, y2, w);
}

float tnFbm(float x, float y, float z, int octaves, float persistence, float lacunarity, uint32_t seed) {
    float total = 0.0f, frequency = 1.0f, amplitude = 1.0f, maxValue = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        total += tnNoise3D(x * frequency, y * frequency, z * frequency, seed) * amplitude;
        maxValue += amplitude;
        amplitude *= persistence;
        frequency *= lacunarity;
    }
    return total / maxValue;
}

// ── P0 grounded constants (docs/TerrainGenerationV2.md §P0 "Grounded values"). ──
// kSeaLevelY moved to core/WorldConstants.h — water sim + sea-plane renderer must share it.
using Core::kSeaLevelY;

// Ridged multifractal (Musgrave, musgrave.c): H=1.0, offset=1.0, gain=2.0; lacunarity=2.0 and
// octaves=6 from the libnoise/SharpNoise lineage (octaves is a tunable knob, not a fact).
constexpr float kRmH = 1.0f, kRmOffset = 1.0f, kRmGain = 2.0f, kRmLacunarity = 2.0f;
constexpr int   kRmOctaves = 6;
// Mountain relief is TWO ridged bands so peaks SLOPE up instead of forming sheer columns:
//  • a BROAD massif (long wavelength, most of the height) → a tall peak spreads its rise over
//    ~half a wavelength, giving flanks around the angle of repose, not vertical cliffs;
//  • a FINE detail band (short wavelength, small amplitude) → rocky ruggedness on the slopes.
// The old single 0.006-freq × 288-amp put a 288-voxel rise over ~83 units (~74° = sheer cliff).
constexpr float kRmFreqBroad = 0.0013f;   // massif form, ~770-unit wavelength (the SLOPE)
constexpr float kRmFreq      = 0.0060f;    // fine detail, ~167-unit wavelength (the roughness)

// Vertical scale (user decision 2026-07-09): COMPRESSED. Grandest peaks ~384 voxels above sea
// level; the continental base supplies up to +96, the broad+fine relief the rest.
constexpr float kContinentalMax = 96.0f;   // max low-frequency landmass rise above sea level (voxels)
constexpr float kContinentalMin = -40.0f;  // ocean/shelf floor below sea level (near-shore band; deep-ocean cap is P1/P2)
constexpr float kMtnBroadAmp  = 250.0f;    // Mountains: broad massif amplitude (the sloped bulk)
constexpr float kMtnFineAmp   = 55.0f;     // Mountains: fine rocky detail on the slopes
constexpr float kHillBroadAmp = 55.0f;     // Perlin/Caves: gentle rolling swells
constexpr float kHillFineAmp  = 22.0f;     // Perlin/Caves: light surface roughness

// ── P2 hydrology bake region (docs/TerrainGenerationV2.md §P2 "bounded backing"). ──
// The lake/river network is baked ONCE per world build over a fixed box centred on the world
// origin: 256 cells × 128 m = 32 768 world units (~32 km) per side. Columns outside get no
// water/rivers (a DESIGN limit — infinite-world region partitioning is P5). 256² = 65 536 cells →
// the two Priority-Flood + accumulation passes are O(n log n), run once (ctor + applyRecipe).
constexpr int   kHydroCells  = 256;
constexpr float kHydroCell   = 128.0f;     // 4 chunks per hydrology cell (coarse grid → cheap bake)
constexpr float kHydroOrigin = -0.5f * kHydroCells * kHydroCell;  // -16384 → box [-16384, 16384]² (~32 km)

// Valley shaping: a river's floor is planed smooth over a corridor several channel-widths wide, so
// the carved channel seats in a valley instead of a thin slot buried by mountain relief roughness.
// This multiplies the channel HALF-width, so the full smoothed corridor = kValleyWidthMul × the full
// bankfull channel width. GROUNDED (grounding-auditor 2026-07-10): unconfined alluvial valleys run
// well above the Rosgen (1994, *Catena* 22:169-199) entrenchment-ratio threshold of 2.2× bankfull
// width, and Williams (1986, *J. Hydrology* 88:147-164; meander-belt B = 3.7·W^1.12 over ~150 world
// stations) predicts ≈5.2× for an order-3 channel rising to ≈6.2× for order-6. 5.0× sits at the
// conservative-central end of that empirical range (a flat multiplier; the per-order ratio drift is
// minor and channelHalfWidth already scales the absolute width). (docs/TerrainGenerationV2.md §P2)
constexpr float kValleyWidthMul = FlowField::kValleyWidthMul;   // M2d-4: shared with the bake (the envelope's floor)

// River meander: the drainage runs on a 32 m D8 cell grid, so raw channels are straight, axis-aligned
// segments. To make rivers SINUOUS we domain-warp the query coordinate before every channel lookup —
// warp⁻¹ of a straight tube is a sinuous tube, so the SAME warp on the valley-shaping and carve queries
// bends both together without touching the drainage topology (downstream/order/flow stay intact).
// GROUNDED (grounding-auditor 2026-07-10):
//  • kMeanderFreq → wavelength λ = 1/0.018 ≈ 55 m ≈ 11× the ~5 m order-3 channel width — Leopold &
//    Wolman 1960 (USGS PP 282-B) λ ≈ 10.9·W; the 7–14×W band puts 55 m centrally.
//  • kMeanderAmp scales tnFbm, whose typical magnitude is well below its ±1 extreme (empirically
//    ~0.2–0.3), so the typical lateral displacement ≈ 55·0.25 ≈ 14 m. That matches the meander
//    amplitude ≈ half the belt width from Williams 1986 (*J. Hydrology* 88; belt B = 3.7·W^1.12 →
//    ≈26 m for a 5 m channel → amplitude ≈13 m). The actual sinuosity is validated by the
//    RiversMeander L3 test (not asserted from the noise magnitude alone).
constexpr float kMeanderFreq = 0.018f;
constexpr float kMeanderAmp  = 55.0f;
// M2d-3 (v2 only): the wavelength follows the channel's width — λ = 7.3·w^1.1 u (Leopold & Wolman
// 1957 PP282-B p. 58-59, λ = 6.5·w^1.1 ft, read from the scan; §10 F4f). Three fixed-frequency
// warp bands (λ 7.5 / 20 / 55.6 u: the law at w = 1.0 u — the narrowest law channel, 0.1 km² —,
// 2.5 u and 6.3 u) are blended by the local width's position between them in log space; a fixed
// frequency per band keeps the noise stationary (a continuously varying frequency chirps). The
// widest band is the shipped v1 warp, so wide rivers keep their look; wider than 6.3 u is capped
// at it (DESIGN: a fourth band when a world carries 100 km² trunks). Amplitude per band = λ, the
// shipped ratio (REASONED: typical displacement ≈ 0.25 λ, see the kMeanderAmp note above).
constexpr int   kMeanderBands = 3;
constexpr float kMeanderBandLambda[kMeanderBands] = {7.5f, 20.0f, 1.0f / kMeanderFreq};
constexpr float kMeanderBandOffset[kMeanderBands] = {71.0f, 211.0f, 371.0f};
constexpr float kMeanderLawCoeff = 7.3f, kMeanderLawExp = 1.1f;
// Channel bed material (M2d-3, the dry fixture must READ as a bed): gravel where the bed falls
// steeply enough, sand where it is flat. Leopold & Wolman 1957 p. 60: Cottonwood Creek's meander
// reach, slope 0.0011, has a median grain of 0.049 ft (15 mm, gravel); coastal-plain rivers at
// slopes an order lower run on sand (Tombigbee, PP252 p. 14). Threshold 0.001 is REASONED from
// those two anchors, not a measured grain-size law.
constexpr float kBedGravelSlope = 0.001f;
// ── M2e-2: the coast shape (docs/WorldForgeV2Plan.md M2e, §10 F4f; D17: shapes, no water) ──
// Land side: a beach FACE rising from the shoreline at kBeachFaceSlope to a BERM kBermHeight
// above sea level, then a backshore ramp at kBackshoreRise up to the natural terrain (so the cut
// ends in a slope, not a scarp). Sea side: the equilibrium profile h = A·d^(2/3) (CEM Part III
// Ch. 3 §III-3-3, Bruun 1954 / Dean 1977, the recommended form) out to the closure depth. The
// terrain is CUT to these where it stands above them and left where it lies below (a flat marsh
// stays flat; a deep channel stays deep); columns the scree rule marks as rock keep their cliff.
// Values: beach face m0 = 0.05, berm B = 2 u, closure h* = 6 u and D = 0.25 mm are the CEM's own
// Example Problems III-3-5/-6 (GROUNDED as examples; the grain size is DESIGN), A = 0.115 m^(1/3)
// for 0.25 mm from Table III-3-3 (read 2026-10-21); the HK CEDD table puts 0.3 mm sand at 1:25-
// 1:50, so m0 = 0.05 is its coarse edge. The backshore rise 1:10 is DESIGN (no source: F4f).
constexpr bool  kCoastShapingEnabled = true;
constexpr float kBeachFaceSlope  = 0.05f;
constexpr float kBermHeight      = 2.0f;
constexpr float kBackshoreRise   = 0.10f;
constexpr float kDeanA           = 0.115f;
constexpr float kClosureDepth    = 6.0f;
constexpr float kBeachFaceWidth  = kBermHeight / kBeachFaceSlope;                 // 40 u
const     float kNearshoreWidth  = std::pow(kClosureDepth / kDeanA, 1.5f);        // 377 u

// ── P1 material rules (docs/TerrainGenerationV2.md §P1; grounding-auditor 2026-07-09). ──
// Temperature field anchor: normalized [0,1] == mean-annual −5..+30 °C (Whittaker 1975 biome-
// diagram temperature axis; 35 °C span). DESIGN DECISION (stated) — the citable anchor that lets
// the snow line and alpine gate fall out of real physics instead of a hand-picked Y threshold.
constexpr float kTempSpanC   = 35.0f;
constexpr float kSnowTemp01  = 5.0f / kTempSpanC;   // 0 °C freezing == (0−(−5))/35 ≈ 0.143 normalized
// Alpine treeline: BELOW this effective temperature the ground is bare permanent snowpack (no trees);
// BETWEEN kTreelineTemp01 and kSnowTemp01 snow lies on forested ground (taiga — boreal conifers grow
// well below 0 °C, so snow cover and trees coexist here). −8 °C mean-annual proxy for the cold-limit
// of trees (Körner alpine-treeline synthesis; growing-season heat sum). Bounded-by-analogy in this
// compressed seasonless model; sets the SnowGrass(taiga) → Snow(bare cap) split, not just appearance.
constexpr float kTreelineTemp01 = -3.0f / kTempSpanC;  // −8 °C == (−8−(−5))/35 ≈ −0.086 normalized
// Environmental lapse rate 6.5 °C/km (ICAO/US Standard Atmosphere) × the P0 vertical compression
// (~15 m per terrain-voxel, near the Mont-Blanc end of the grounded 12.5–23 m range) = 0.0975
// °C/voxel; normalized by the 35 °C span → snow emerges from temperature+altitude, physically:
// poles snowy near sea level, temperate mid-mountains capped, tropics only at the tallest peaks.
constexpr float kLapse01PerVoxel = (6.5f / 1000.0f) * 15.0f / kTempSpanC;   // ≈ 0.00279 /voxel
// Angle of repose (loose soil/scree 30–40°, Wikipedia): 35° → tan ≈ 0.70 rise/run, applied in
// rendered voxel space (local high-frequency detail is 1:1, uncompressed — P0 steepFrac confirms).
// Above this the surface is exposed rock/scree, not soil. DESIGN pick (midpoint of a real range).
constexpr float kRockSlope   = 0.70f;
// NOTE: seabed sediment zonation (shallow sand → deeper gravel/mud) and coastal beaches are NOT
// here — both need real ocean depth / a coastline, which only exist once P2 lands the hydrology
// bake. At P1's compressed continental base the ocean floor bottoms out ~kContinentalMin below sea
// (≈40 voxels), so a 130 m shelf-break split would be dead code, and an altitude-only "beach" rule
// sands inland lowland (no shore to abut). Seabed is therefore uniform Sand for now; beaches + shelf
// sediment are deferred to P2 (docs/TerrainGenerationV2.md §P2).

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
float smoothstep01(float edge0, float edge1, float x) {
    float t = clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}
// Multi-octave fbm clusters toward 0.5 (mushy middle). Push values out toward their extremes so
// climate/continentalness genuinely reach hot/cold, wet/dry, ocean/interior — otherwise the central
// full-range biome (Plains) wins almost everywhere. Applied to temperature, moisture, continentalness.
constexpr float kClimateContrast = 1.9f;
float expandContrast(float v) { return clamp01((v - 0.5f) * kClimateContrast + 0.5f); }

// Default continentalness → base-elevation shaping spline: a smoothstep ramp from the ocean/shelf
// floor (kSeaLevelY+kContinentalMin) to the high interior plateau (kSeaLevelY+kContinentalMax).
// Because Spline interpolates with smoothstep, this 2-point ramp is byte-identical to the old
// hardcoded continentalBase (flat lowlands/shelf, exaggerated interior); the Layer-1 ridged detail
// supplies the dramatic peaks on top. A world recipe may swap in a richer curve.
Spline defaultContinentalHeightSpline() {
    return Spline::ramp(0.0f, kSeaLevelY + kContinentalMin, 1.0f, kSeaLevelY + kContinentalMax);
}

// Ridged multifractal (Musgrave). Returns ~[0, ~1.4]; peaks sharp (rough), valleys smooth,
// because each octave is weighted by the previous (detail only accumulates on high ground).
float tnRidgedMultifractal(float x, float z, uint32_t seed) {
    float freq = 1.0f, result = 0.0f, weight = 1.0f;
    float signal = kRmOffset - std::fabs(tnNoise3D(x, 0.0f, z, seed));
    signal *= signal;
    result = signal;
    for (int i = 1; i < kRmOctaves; ++i) {
        x *= kRmLacunarity;
        z *= kRmLacunarity;
        weight = clamp01(signal * kRmGain);
        signal = kRmOffset - std::fabs(tnNoise3D(x, 0.0f, z, seed));
        signal *= signal;
        signal *= weight;
        result += signal * std::pow(freq, -kRmH);
        freq *= kRmLacunarity;
    }
    return result;
}
constexpr float kRidgedNorm = 1.35f;  // ~max of tnRidgedMultifractal at these params → normalize to [0,1]

}  // namespace

// Forward decl: rebuildCoarseModel (below) bakes hydrology on the full surface via reliefAt, which
// is defined later next to surfaceVariationFor. Declared here (in namespace Phyxel, matching the
// static definition's linkage) so the bake can call it before its definition.
static float reliefAt(WorldGenerator::GenerationType genType, uint32_t seed, int wx, int wz, float cont);

WorldGenerator::WorldGenerator(GenerationType type, uint32_t seed)
    : generationType(type), seed(seed) {
    initDefaultBiomes();
    // Best-effort override from resources/biomes.json (CWD-relative, like materials.json).
    // Keeps the built-in defaults if the file is missing or invalid.
    loadBiomes("resources/biomes.json");
    m_continentalHeightSpline = defaultContinentalHeightSpline();
    rebuildCoarseModel();
}

// Build the Layer-0 coarse model. The source is PURE (captures only seed by value) so the
// worker's generator copy shares a valid, thread-safe model. cellSize = 32 (one sample per
// chunk): continentalness is very low frequency, so interpolating it per-chunk is effectively
// exact. Climate (temp/moisture) stays per-column in sampleColumn for P0; it migrates into the
// coarse model in P1 (biome overhaul), where biome-border changes are expected and tested.
// ── In-process hydrology-bake cache ─────────────────────────────────────────────────────────────
// The bake (HydrologyMap + FlowField) is a PURE function of (generationType, seed, climateFrequency
// → continentalness frequency, the height spline) over the fixed region constants — expensive
// (~0.6 s Debug) but IDENTICAL across generators with the same inputs. The test suite constructs the
// same (seed, type) many times in one process, and an in-session world reload reconstructs the
// generator; memoize so they reuse one bake instead of re-running Priority-Flood each time. The
// backings are immutable + const-read, so sharing the shared_ptrs across generators is safe (exactly
// like the streaming worker's generator copy already does). Across process restarts the bake's two expensive inputs (the cell
// minima and the drain's carved surfaces) are stored per world since WaterCore.md 51.17 (setBakeStore, <world>.db.hydro).
namespace {
// M2b (docs/WorldForgeV2Plan.md M2 engineering design, D15): the macro sheet's drainage is the
// boundary condition of the meso bake. Every macro cell OUTSIDE the box whose receiver lies INSIDE
// it is a river entering the box; its macro drainage area is injected at the first interior bake
// cell nearest the crossing (the midpoint of the two macro centres = the shared edge for a
// 4-neighbour receiver). The border row is an outlet, so the injection is clamped one cell in.
// Approximation stated: a macro catchment that wanders in and out of the box is counted twice
// where it re-enters; both counts are upstream of the same trunk, so the trunk only grows.
static std::vector<FlowField::Inflow> macroInflowsForBox(const MacroSheet& macro, float origin, int cells,
                                                         float cellSize) {
    std::vector<FlowField::Inflow> out;
    const int n = macro.cells();
    if (n <= 0 || cells < 3) return out;
    const float boxMin = origin, boxMax = origin + cells * cellSize;
    const float mu = macro.cellU(), mo = macro.originU();
    auto centre = [&](int i, int j) { return glm::vec2(mo + (i + 0.5f) * mu, mo + (j + 0.5f) * mu); };
    auto inBox = [&](const glm::vec2& p) { return p.x >= boxMin && p.x < boxMax && p.y >= boxMin && p.y < boxMax; };
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const MacroCell& c = macro.cell(i, j);
            if (c.receiver < 0) continue;
            const int ri = c.receiver % n, rj = c.receiver / n;
            if (ri == i && rj == j) continue;                 // base level: drains nowhere
            const glm::vec2 pc = centre(i, j), pr = centre(ri, rj);
            if (inBox(pc) || !inBox(pr)) continue;            // only crossings INTO the box
            const glm::vec2 x = 0.5f * (pc + pr);
            int ci = static_cast<int>(std::floor((x.x - origin) / cellSize));
            int cj = static_cast<int>(std::floor((x.y - origin) / cellSize));
            ci = std::max(1, std::min(cells - 2, ci));
            cj = std::max(1, std::min(cells - 2, cj));
            const int extra = static_cast<int>(std::lround(c.drainageArea / (cellSize * cellSize)));
            if (extra <= 0) continue;
            out.push_back({cj * cells + ci, extra});
        }
    return out;
}

struct HydroBakeKey {
    int genType;
    uint32_t seed;
    float climateFreq;
    float seaLevel;   // the flood outlet is part of the bake's identity (same seed, different sea → different lakes)
    std::vector<Spline::Point> spline;
    bool sheet = false;          // M1: a v2 world floods the SHEET surface, never the v1 memo
    SheetParams sheetParams;
    // M2d-4 (D37): the bed profile samples the EMITTED natural (the biome height blend), so a
    // recipe's per-biome heightScale / heightOffset are part of the bake's identity on a sheet.
    std::vector<std::pair<float, float>> biomeHeights;
    // 51.12 / 51.13: the drain reads the CARVED surface and the flood (floods on) the GENERATED surface, both shaped by the biomes'
    // height tuning - so with either on, two configs that differ only in a biome's heightScale / heightOffset bake different
    // lakes and must not share an entry.
    bool drains = false;
    bool floods = false;
    int  minStride = 0;   // 51.13: the cell-minimum sample spacing (0 when floods is off)
    bool levelRivers = false;   // 51.14: carves river beds below the stage - the drain's exit surface and the cell minima change
    bool fallingStage = false;  // 58.5: the stage falls downstream - the beds (and the cell minima) change
    std::vector<float> biomeHeight;   // (heightScale, heightOffset) per biome, in order; empty when the drain is off
    bool operator==(const HydroBakeKey& o) const {
        if (genType != o.genType || seed != o.seed || climateFreq != o.climateFreq ||
            seaLevel != o.seaLevel || sheet != o.sheet || !(sheetParams == o.sheetParams)) return false;
        if (biomeHeights != o.biomeHeights) return false;
        if (drains != o.drains || floods != o.floods || minStride != o.minStride || levelRivers != o.levelRivers ||
            fallingStage != o.fallingStage || biomeHeight != o.biomeHeight) return false;
        if (spline.size() != o.spline.size()) return false;
        for (size_t i = 0; i < spline.size(); ++i)
            if (spline[i].x != o.spline[i].x || spline[i].y != o.spline[i].y) return false;
        return true;
    }
};
struct HydroBake {
    std::shared_ptr<HydrologyMap> hydro;
    std::shared_ptr<FlowField> flow;
    std::shared_ptr<WaterBodyIndex> bodies;   // tangible-water Phase A: body identity rides the bake
    std::shared_ptr<BasinRimCorrector> rim;   // M2c: the rim guarantee's memo (holds no generator)
    std::shared_ptr<const CoastField> coast;  // M2e-2: the signed shoreline distance (v2 bakes)
    std::shared_ptr<const std::vector<std::vector<float>>> stage;   // 58.5: the falling stage profiles
    // 51.17: how the bake was made, reported by every generator sharing it
    WorldGenerator::BakeStoreStats store;
    double seconds = 0.0;
    double phase[5] = {0, 0, 0, 0, 0};
};
std::mutex g_hydroCacheMutex;
std::vector<std::pair<HydroBakeKey, HydroBake>> g_hydroCache;  // small: a handful of distinct configs
constexpr size_t kHydroCacheCap = 64;

// ── 51.17: the bake's expensive inputs stored per world (see WorldGenerator.h, kHydroBakeVersion) ──────────────────────────────
constexpr uint32_t kHydroStoreFormat = 1;
struct Fnv64 {
    uint64_t h = 1469598103934665603ull;
    void bytes(const void* p, size_t n) {
        const unsigned char* c = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= c[i]; h *= 1099511628211ull; }
    }
    template <typename T> void put(const T& v) { bytes(&v, sizeof(T)); }
};
uint64_t hydroStoreKey(const HydroBakeKey& k) {
    Fnv64 f;
    f.bytes("PXHB", 4);
    f.put(kHydroStoreFormat); f.put(WorldGenerator::kHydroBakeVersion);
    f.put(kHydroCells); f.put(kHydroCell); f.put(kHydroOrigin);
    f.put(k.genType); f.put(k.seed); f.put(k.climateFreq); f.put(k.seaLevel);
    f.put(static_cast<uint32_t>(k.spline.size()));
    for (const auto& p : k.spline) { f.put(p.x); f.put(p.y); }
    f.put(static_cast<uint8_t>(k.drains)); f.put(static_cast<uint8_t>(k.floods)); f.put(k.minStride);
    f.put(static_cast<uint8_t>(k.levelRivers));
    if (k.fallingStage) f.put(static_cast<uint8_t>(0x5A));   // 58.5 (absent when off: stores made before it keep their key)
    f.put(static_cast<uint32_t>(k.biomeHeight.size()));
    for (float v : k.biomeHeight) f.put(v);
    return f.h;
}
// 1 = read (key matched), 0 = no file, 2 = another key, 3 = torn / malformed.
int readHydroStore(const std::string& path, uint64_t key, std::vector<float>& minima, std::map<int, float>& drain, long& bytes) {
    minima.clear(); drain.clear(); bytes = 0;
    std::ifstream f(path, std::ios::binary);
    if (!f) return 0;
    f.seekg(0, std::ios::end); bytes = static_cast<long>(f.tellg()); f.seekg(0);
    char magic[4] = {}; uint32_t format = 0; uint64_t k = 0; int32_t n = 0;
    f.read(magic, 4); f.read(reinterpret_cast<char*>(&format), 4); f.read(reinterpret_cast<char*>(&k), 8);
    if (!f || std::memcmp(magic, "PXHB", 4) != 0 || format != kHydroStoreFormat) return 3;
    if (k != key) return 2;
    f.read(reinterpret_cast<char*>(&n), 4);
    if (!f || (n != 0 && n != kHydroCells)) return 3;
    minima.resize(static_cast<size_t>(n) * n);
    if (n) f.read(reinterpret_cast<char*>(minima.data()), static_cast<std::streamsize>(minima.size() * sizeof(float)));
    uint32_t count = 0;
    f.read(reinterpret_cast<char*>(&count), 4);
    if (!f || count > static_cast<uint32_t>(kHydroCells) * kHydroCells) { minima.clear(); return 3; }
    for (uint32_t i = 0; i < count; ++i) {
        int32_t cell = 0; float v = 0.0f;
        f.read(reinterpret_cast<char*>(&cell), 4); f.read(reinterpret_cast<char*>(&v), 4);
        if (!f) { minima.clear(); drain.clear(); return 3; }
        drain[cell] = v;
    }
    return 1;
}
long writeHydroStore(const std::string& path, uint64_t key, const std::vector<float>& minima, const std::map<int, float>& drain) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return -1;
        const uint32_t format = kHydroStoreFormat;
        const int32_t n = minima.empty() ? 0 : kHydroCells;
        f.write("PXHB", 4); f.write(reinterpret_cast<const char*>(&format), 4); f.write(reinterpret_cast<const char*>(&key), 8);
        f.write(reinterpret_cast<const char*>(&n), 4);
        if (n) f.write(reinterpret_cast<const char*>(minima.data()), static_cast<std::streamsize>(minima.size() * sizeof(float)));
        const uint32_t count = static_cast<uint32_t>(drain.size());
        f.write(reinterpret_cast<const char*>(&count), 4);
        for (const auto& [cell, v] : drain) {
            const int32_t c = cell;
            f.write(reinterpret_cast<const char*>(&c), 4); f.write(reinterpret_cast<const char*>(&v), 4);
        }
        if (!f) return -1;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);   // replaces the old file
    if (ec) { std::filesystem::remove(tmp, ec); return -1; }
    return static_cast<long>(std::filesystem::file_size(path, ec));
}
}  // namespace

bool WorldGenerator::s_bakeStoreOn = true;   // 51.17

const char* WorldGenerator::bakeStoreStateName(int state) {
    switch (state) {
        case BsOff: return "off";
        case BsNone: return "none";
        case BsLoaded: return "loaded";
        case BsWritten: return "written";
        case BsRejectedKey: return "rejected_key";
        case BsRejectedVerify: return "rejected_verify";
    }
    return "?";
}

std::vector<int> WorldGenerator::bakeStoreVerifyCells(int n) {
    // A fixed spread: the golden-ratio walk over the grid, distinct cells.
    std::vector<int> out;
    const uint64_t total = static_cast<uint64_t>(n) * static_cast<uint64_t>(n);
    for (uint64_t j = 1; out.size() < static_cast<size_t>(kBakeVerifyMinima) && j < total + 1; ++j) {
        const int c = static_cast<int>((j * 2654435761ull) % total);
        if (std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    }
    return out;
}

void WorldGenerator::clearHydroBakeCache() {
    std::lock_guard<std::mutex> lock(g_hydroCacheMutex);
    g_hydroCache.clear();
}

void WorldGenerator::setHeightmapSource(std::shared_ptr<const MapCoarseData> src) {
    m_mapSource = std::move(src);
    rebuildCoarseModel();
}

void WorldGenerator::rebuildCoarseModel() {
    ++m_layer0Epoch;     // every Layer-0 rebuild is visible to private copies (layer0Epoch())
    clearColumnCache();  // memoized samples derive from the model being rebuilt
    m_finePondCache.clear();        // fine ponds derive from the columns (Phase B)
    m_finePondCacheOrder.clear();
    // Layer-0 override (P4): an imported heightmap drives base elevation directly. The map's
    // rivers/valleys are already baked into the height, so we skip the procedural hydrology
    // bake (m_hydro/m_flow stay null; sampleColumn's carve is guarded on m_flow). cellSize =
    // blocksPerPixel so the coarse grid aligns to map pixels; the SourceFunc reads nearest and
    // CoarseWorldModel bilinearly interpolates between pixel corners (one smooth interpolation).
    m_worldForge.reset();   // derives from the model being rebuilt; re-baked at the end
    if (m_mapSource) {
        m_coarse = std::make_shared<CoarseWorldModel>(makeMapCoarseSource(m_mapSource),
                                                      m_mapSource->blocksPerPixel);
        m_hydro.reset();
        m_flow.reset(); m_stageProfile.reset();   // 58.5
        m_waterBodies.reset();
        m_rimCorrector.reset();
        m_coast.reset();
        return;   // no hydrology → no worldforge plan (heightmap worlds are a logged gap)
    }

    const uint32_t s = seed;
    // Continentalness is much lower-frequency than biome climate — its wavelength sets the landmass
    // size, which caps drainage-basin size and thus the max Strahler river order. At climateFrequency
    // 0.002 the 0.075 factor gives ~1/(0.002·0.075) ≈ 6.7 km landmasses: ~5 across the ~32 km bake
    // region, enough for order-5/6 trunk rivers to converge. DESIGN/ART-DIRECTION choice (a COMPRESSED
    // "continent" scale, like kSeaLevelY — NOT a geographic figure; real continents are ~1000s of km),
    // picked for landmass VARIETY across the region + big-river drainage. (Was 0.42 → ~1.2 km, order 3.)
    const float contF = terrainParams.climateFrequency * 0.075f;  // continents ≫ biomes
    // Capture the height spline BY VALUE so the coarse source stays pure (safe under the worker's
    // generator copy). Reshaping the spline (default vs recipe) changes the coastline/plateau profile.
    const Spline hspline = m_continentalHeightSpline;
    m_coarse = std::make_shared<CoarseWorldModel>(
        [s, contF, hspline](float x, float z) {
            CoarseSample cs;
            auto to01 = [](float n) { return n < -1.0f ? 0.0f : (n > 1.0f ? 1.0f : (n + 1.0f) * 0.5f); };
            // Expand contrast so continents genuinely reach ocean (low) and mountainous-interior
            // (high) extremes instead of grey mush (see expandContrast).
            cs.continentalness = expandContrast(to01(tnFbm(x * contF, 300.0f, z * contF, 2, 0.5f, 2.0f, s)));
            cs.baseHeight = hspline.eval(cs.continentalness);   // Layer-0 base via the shaping spline
            // temperature/moisture left at defaults here (sampleColumn computes them per-column for
            // biome selection).
            return cs;
        },
        32.0f);
    rebuildSheet();   // M1: no-op for v1 recipes; the v2 macro sheet + meso pager (memoized)

    // ── P2 hydrology bake ─────────────────────────────────────────────────────────────────────
    // Flat / non-height-based types have no relief and no drainage worth baking → skip (leaves the
    // members null; sampleColumn's carve is guarded on m_flow).
    if (!isHeightBased() || generationType == GenerationType::Flat) {
        m_hydro.reset();
        m_flow.reset(); m_stageProfile.reset();   // 58.5
        m_waterBodies.reset();
        m_rimCorrector.reset();
        m_coast.reset();
        return;
    }
    // Cache lookup: the bake is fully determined by these inputs (region constants are compile-time).
    const float seaLvl = terrainParams.seaLevelY;
    // M2b: a version-2 recipe bakes at the meso cell (see below). Decided BEFORE the cache lookup since the merge with main's
    // WaterCore bake: the meso bake does not flood the cell minima, so the shore guarantee (51.13) must stay off for it.
    const bool mesoBake = m_sheetMode && m_macroSheet && m_sheetParams.mesoCellU > 0.0f;
    std::vector<std::pair<float, float>> biomeHeights;
    if (m_sheetMode) for (const Biome& b : m_biomes) biomeHeights.emplace_back(b.heightScale, b.heightOffset);
    HydroBakeKey key{static_cast<int>(generationType), seed, terrainParams.climateFrequency,
                     seaLvl, m_continentalHeightSpline.points(), m_sheetMode, m_sheetParams, biomeHeights};
    key.drains = m_carveDrainsBasins;
    key.floods = m_bakeFloodsTerrain;
    key.minStride = m_bakeFloodsTerrain ? m_bakeMinStride : 0;
    key.levelRivers = m_levelRivers;
    key.fallingStage = m_levelRivers && m_fallingRiverStage;   // 58.5 (the stage exists only with level rivers)
    m_shoreLip = false;     // 51.13: no sample taken while this bake is made may carry the shore guarantee
    m_bakeSeconds = 0.0;
    for (double& t : m_bakePhase) t = 0.0;
    m_bakeStoreStats = BakeStoreStats{};
    if (key.drains || key.floods || key.levelRivers)   // 51.14: the stage is base + the biome offset
        for (const auto& b : m_biomes) { key.biomeHeight.push_back(b.heightScale); key.biomeHeight.push_back(b.heightOffset); }
    bool cacheHit = false;
    {
        std::lock_guard<std::mutex> lock(g_hydroCacheMutex);
        for (const auto& e : g_hydroCache)
            if (e.first == key) {
                m_hydro = e.second.hydro;
                m_flow = e.second.flow;
                m_waterBodies = e.second.bodies;
                m_rimCorrector = e.second.rim;
                m_coast = e.second.coast;
                m_stageProfile = e.second.stage;   // 58.5
                m_bakeStoreStats = e.second.store;   // 51.17: report the bake this generator shares
                m_bakeStoreStats.fromMemory = true;
                m_bakeSeconds = e.second.seconds;
                for (int p = 0; p < 5; ++p) m_bakePhase[p] = e.second.phase[p];
                cacheHit = true;
                m_shoreLip = m_bakeFloodsTerrain && !mesoBake;   // 51.13: the cached bake was made with the same flag (never the meso bake)
                break;
            }
    }
    if (cacheHit) {
        // The worldforge plan is NOT part of the hydro cache entry (its identity also spans
        // biome tuning) — bake it against the shared backings.
        bakeWorldForgePlan();
        return;
    }
    // Height function for the flood/accumulation = the FULL rendered surface (Layer-0 coarse base +
    // Layer-1 relief): the relief's defined ridge/valley structure funnels drainage into convergent,
    // high-Strahler-order trunk rivers (the smooth base alone drains in low-order parallel sheets).
    // Pure: captures the immutable coarse model + seed + type by value; no `this`.
    auto heightAt = baseHeightFn();   // v1: coarse + reliefAt; v2: the meso sheet + the fine band
    // M2b (docs/WorldForgeV2Plan.md M2 engineering design, D15): a version-2 recipe bakes at the
    // MESO cell (32 u) over the SAME box, sampled at cell CENTRES (the 128 u bake samples corners,
    // frozen for v1 by D10), with the macro sheet's drainage injected where rivers enter the box.
    // Lake levels are then decided at terrain resolution, which is what retires the 128 m-vs-voxel
    // shoreline mismatch (606/606 rim leaks, 38 u worst) at the source instead of snapping it.
    const float hydroCell = mesoBake ? m_sheetParams.mesoCellU : kHydroCell;
    const int hydroCells = mesoBake
        ? std::max(3, static_cast<int>(std::lround(kHydroCells * (kHydroCell / hydroCell))))
        : kHydroCells;
    HydrologyMap::HeightFunc bakeHeight = heightAt;
    if (mesoBake) {
        const float half = 0.5f * hydroCell;
        bakeHeight = [heightAt, half](float x, float z) { return heightAt(x + half, z + half); };
    }
    // Channel-initiation threshold is a physical AREA (kDefaultRiverThresholdCells ≈ 0.1 km² at the
    // 32 m reference cell); rescale it to THIS cell size so a coarser grid keeps the same real drainage
    // density (and the same Strahler order, which depends on basin-area/threshold-area, not on cell
    // resolution). Coarser cells → far fewer cells → an affordable bake over a much larger region.
    const int riverThresh = std::max(
        1, static_cast<int>(std::lround(FlowField::kDefaultRiverThresholdCells *
                                        (32.0 * 32.0) / (static_cast<double>(hydroCell) * hydroCell))));
    std::vector<FlowField::Inflow> inflows;
    // MERGE (main into worldforge-v2, the rehearsal): TWO BAKES, chosen by the recipe. A version-2 recipe (the meso bake) keeps
    // this branch's order - map, bodies, coast, then the flow field with its bed-profile footprint, then the rim guarantee. Every
    // other recipe keeps main's WaterCore bake unchanged - the flow field first, the stage profiles, the cell minima, the flood,
    // the drain, the bodies, the store. NOT UNITED: main's four flags (carveDrainsBasins, bakeFloodsTerrain, levelRivers,
    // fallingRiverStage) have no effect on a version-2 recipe - said loudly below rather than half-applied.
    if (mesoBake) {
        if (m_carveDrainsBasins || m_bakeFloodsTerrain || m_levelRivers || m_fallingRiverStage)
            LOG_WARN("WorldGenerator", "[WORLD_GENERATOR] A version-2 (sheet) recipe sets carveDrainsBasins / bakeFloodsTerrain / "
                     "levelRivers / fallingRiverStage: the meso bake does not implement them - ignored.");
        m_stageProfile.reset();   // 58.5: no falling stage on the meso bake
        if (mesoBake) inflows = macroInflowsForBox(*m_macroSheet, kHydroOrigin, hydroCells, hydroCell);
        m_hydro = std::make_shared<HydrologyMap>(bakeHeight, kHydroOrigin, kHydroOrigin,
                                                 hydroCells, hydroCells, hydroCell, seaLvl);
        // M2d-4 (D37): the natural ground at the WORLD column where a bake-space channel point lands —
        // the meander warp inverted (x = q − d(x), a damped fixed point; the warp reads the bake's own
        // local width field, so the bake hands itself back as `self`). Synchronous inside the bake only.
        // The ground is the EMITTED natural (naturalGroundAt: the biome height blend applied), not the
        // unscaled bake height - GREEN 2 of m2d4_red_green.txt measured rims 116 u above the land with
        // the unscaled sample. The column under the warped point, as the generator floors it.
        FlowField::WorldFns footprint;
        m_warpInverseFailures = 0;
        if (mesoBake) {
            // Newton on m(x) = q with a 2x2 numerical Jacobian (the warp's gradient reaches ~3 at its
            // steep phases, where the damped fixed point x += 0.5 (q - m(x)) oscillates and threw
            // stations 15 u off the line - GREEN 6), started from the previous station's world point so
            // the inversion follows ONE branch where the warp folds; a residual above 1 u after the
            // fallback damping is counted and logged, not hidden.
            footprint.toWorld = [this](float qx, float qz, const FlowField& self, glm::vec2 hint) {
                auto warp = [&](glm::vec2 x) { return x + meanderDisplacementForHalfWidth(x.x, x.y, self.localHalfWidthAt(x.x, x.y)); };
                const glm::vec2 q(qx, qz);
                glm::vec2 x = hint;
                glm::vec2 r = warp(x) - q;
                for (int it = 0; it < 12 && glm::dot(r, r) > 0.05f * 0.05f; ++it) {
                    constexpr float eps = 0.5f;
                    const glm::vec2 jx = (warp(x + glm::vec2(eps, 0.0f)) - (r + q)) / eps;
                    const glm::vec2 jz = (warp(x + glm::vec2(0.0f, eps)) - (r + q)) / eps;
                    const float det = jx.x * jz.y - jz.x * jx.y;
                    glm::vec2 step = std::fabs(det) > 1e-3f ? glm::vec2(-(r.x * jz.y - jz.x * r.y) / det, -(jx.x * r.y - r.x * jx.y) / det)
                                                            : -0.3f * r;
                    const float len = glm::length(step);
                    if (len > 16.0f) step *= 16.0f / len;
                    x += step;
                    r = warp(x) - q;
                }
                if (glm::dot(r, r) > 1.0f) {   // the fallback: damped, slow, from the raw point
                    x = q;
                    for (int it = 0; it < 32; ++it) x += 0.3f * (q - warp(x));
                    r = warp(x) - q;
                    if (glm::dot(r, r) > 1.0f) ++m_warpInverseFailures;
                }
                return x;
            };
            footprint.naturalAt = [this](float wx, float wz) {
                return naturalGroundAt(static_cast<int>(std::floor(wx)), static_cast<int>(std::floor(wz)));
            };
            footprint.warp = [this](float wx, float wz, const FlowField& self) {   // meanderedChannelPos through the bake's own width field
                return glm::vec2(wx, wz) + meanderDisplacementForHalfWidth(wx, wz, self.localHalfWidthAt(wx, wz));
            };
        }
        // Body identity rides the bake (tangible-water Phase A). Built HERE because volumeEst needs
        // the flood's height function, which is not retained anywhere after this scope.
        m_waterBodies = std::make_shared<WaterBodyIndex>(*m_hydro, bakeHeight);
        // M2e-2: the coast field (v2 bakes only; a box without ocean bodies has no coast to shape).
        // M2d-4: built BEFORE the flow field - the bed profile's footprint reads naturalGroundAt, which
        // applies the coast shaping through m_coast (GREEN 3: with the previous field in place the
        // profile stood 64 u above a ramp-cut coastal mountain).
        m_coast = mesoBake ? std::make_shared<const CoastField>(*m_hydro, *m_waterBodies) : nullptr;
        m_flow  = std::make_shared<FlowField>(bakeHeight, kHydroOrigin, kHydroOrigin,
                                              hydroCells, hydroCells, hydroCell, seaLvl, riverThresh, inflows,
                                              /*areaLaw=*/mesoBake, footprint);   // M2b-2: v2 serves width/depth from the law
        // M2c: the rim guarantee rides the bake (lazy per basin, shared by every copy + the cache).
        // Version-2 bakes only (D10/D12): on a version-1 recipe the corrected level moved the
        // WorldForge plan of an existing world (Mountains 424242: 10 roads -> 13, plan hash
        // 18197215997962677593 -> 15040555740693915406, and a 2-cube junction step the grading
        // had retired came back — RoadFieldSeamTest.GradedRoadsAreStepWalkableOnMountains, 2026-10-22).
        // A version-1 world keeps the raw coarse spill everywhere, as before M2c.
        m_rimCorrector = mesoBake ? std::make_shared<BasinRimCorrector>(m_hydro, m_waterBodies, seaLvl) : nullptr;
    } else {
        m_coast.reset();          // M2e-2: version-2 bakes only
        m_rimCorrector.reset();   // M2c: version-2 bakes only (D10 / D12)
        // The drainage network stays on the coarse height (its ridge/valley structure makes the trunk rivers; see above) and is
        // built FIRST: the generated surface the lakes flood below (51.13) carries the valley and carve that need it.
        const auto flowT0 = std::chrono::steady_clock::now();
        m_flow  = std::make_shared<FlowField>(heightAt, kHydroOrigin, kHydroOrigin,
                                              kHydroCells, kHydroCells, kHydroCell, seaLvl, riverThresh);
        buildStageProfiles();   // 58.5: before any column is sampled for the bake (the stage shapes the carved beds it floods)
        // 51.13: THE LAKES FLOOD THE TERRAIN THE GENERATOR MAKES. The coarse height above stood a median 16.9 m (max 35.8) above the
        // generated column at the same point on RiverCarve (no biome blend, no valley, no carve), so the bake perched lakes on rims
        // the terrain does not have - free-standing walls. With the recipe's flag on, a corner's height is the generated column's
        // top face, the same ground waterSpansForBlock tests the water against. Captures `this`: used only in this scope (the map
        // and the body index keep no copy). m_worldForge is null here (reset at the top), so no road grading enters the sample.
        //
        // STEP 2 (the guarantee): a cell's height is its MINIMUM generated top face, sampled every m_bakeMinStride m inside it. Flooded
        // on minima, Priority-Flood leaves every dry 4-neighbour of a lake cell at a minimum >= the lake's level; the shore guarantee
        // (sampleColumn) lifts any column of such a cell the sampling missed. Measured (51.13): 13.9 us a column, so the 256 x 256
        // grid at 8 m is ~17 M samples - spread over worker threads, each with its own generator copy (sampleColumn is not
        // thread-safe on one instance); every cell is written to its own slot, so the interleaving cannot change the grid.
        const auto bakeT0 = std::chrono::steady_clock::now();
        m_bakePhase[0] = std::chrono::duration<double>(bakeT0 - flowT0).count();
        auto phaseT = bakeT0;
        auto phaseMark = [&phaseT, this](int i) {
            const auto now = std::chrono::steady_clock::now();
            m_bakePhase[i] = std::chrono::duration<double>(now - phaseT).count();
            phaseT = now;
        };
        std::vector<float> cellMin;
        HydrologyMap::HeightFunc hydroHeight = heightAt;
        // 51.17: the store. Read before anything is computed; both stored inputs are verified before either is used.
        const bool useStore = s_bakeStoreOn && !m_bakeStorePath.empty() && (m_bakeFloodsTerrain || m_carveDrainsBasins) &&
                              !m_sheetMode;   // merge: the store's key (hydroStoreKey) does not carry the sheet - no store on a version-2 recipe
        const uint64_t storeKey = useStore ? hydroStoreKey(key) : 0;
        std::vector<float> storedMin;
        std::map<int, float> storedDrain;
        bool storeLoaded = false;
        auto cellMinimum = [stride = m_bakeMinStride](WorldGenerator& g, int i, int j) {
            const int side = static_cast<int>(kHydroCell);
            const int x0 = static_cast<int>(std::floor(kHydroOrigin + i * kHydroCell));
            const int z0 = static_cast<int>(std::floor(kHydroOrigin + j * kHydroCell));
            float m = 1e30f;
            for (int dz = 0; dz < side; dz += stride)
                for (int dx = 0; dx < side; dx += stride)
                    m = std::min(m, static_cast<float>(g.sampleColumn(x0 + dx, z0 + dz).surfaceY + 1));
            return m;
        };
        if (useStore) {
            m_bakeStoreStats.state = BsNone;
            const auto t0 = std::chrono::steady_clock::now();
            const int r = readHydroStore(m_bakeStorePath, storeKey, storedMin, storedDrain, m_bakeStoreStats.fileBytes);
            m_bakeStoreStats.loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const size_t nn = static_cast<size_t>(kHydroCells) * kHydroCells;
            if (r == 2) m_bakeStoreStats.state = BsRejectedKey;
            else if (r == 1 && (m_bakeFloodsTerrain ? storedMin.size() == nn : storedMin.empty())) {
                // Verification (a change that forgot the version bump): recompute a fixed spread of each input, bit-exact.
                const auto v0 = std::chrono::steady_clock::now();
                bool same = true;
                if (m_bakeFloodsTerrain) {
                    const std::vector<int> cells = bakeStoreVerifyCells(kHydroCells);
                    std::vector<float> fresh(cells.size(), 0.0f);
                    std::vector<std::thread> pool;
                    for (size_t c = 0; c < cells.size(); ++c)
                        pool.emplace_back([&, c]() {
                            WorldGenerator g(*this);
                            fresh[c] = cellMinimum(g, cells[c] % kHydroCells, cells[c] / kHydroCells);
                        });
                    for (auto& th : pool) th.join();
                    for (size_t c = 0; c < cells.size(); ++c) {
                        if (fresh[c] != storedMin[static_cast<size_t>(cells[c])]) same = false;
                        ++m_bakeStoreStats.verifiedMinima;
                    }
                }
                if (same && m_carveDrainsBasins && !storedDrain.empty()) {
                    std::vector<std::pair<int, float>> all(storedDrain.begin(), storedDrain.end());
                    const size_t k = std::min(all.size(), static_cast<size_t>(kBakeVerifyDrain));
                    for (size_t c = 0; c < k && same; ++c) {
                        const auto& e = all[c * all.size() / k];
                        if (carvedRiverSurfaceInCell(e.first) != e.second) same = false;
                        ++m_bakeStoreStats.verifiedDrain;
                    }
                }
                m_bakeStoreStats.verifyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - v0).count();
                if (same) { storeLoaded = true; m_bakeStoreStats.state = BsLoaded; }
                else {
                    m_bakeStoreStats.state = BsRejectedVerify;
                    LOG_WARN("WorldGenerator", "[WORLD_GENERATOR] The stored bake (" + m_bakeStorePath + ") differs from the terrain at a "
                             "verified cell - dropped and re-baked. A change to the terrain must bump WorldGenerator::kHydroBakeVersion.");
                }
            }
            if (!storeLoaded) { storedMin.clear(); storedDrain.clear(); }
        }
        if (m_bakeFloodsTerrain && storeLoaded) {
            cellMin = storedMin;
            const int n = kHydroCells;
            hydroHeight = [&cellMin, n](float x, float z) -> float {
                const int i = std::clamp(static_cast<int>(std::floor((x - kHydroOrigin) / kHydroCell + 1e-3f)), 0, n - 1);
                const int j = std::clamp(static_cast<int>(std::floor((z - kHydroOrigin) / kHydroCell + 1e-3f)), 0, n - 1);
                return cellMin[static_cast<size_t>(j) * n + i];
            };
        } else if (m_bakeFloodsTerrain) {
            const int n = kHydroCells;
            cellMin.assign(static_cast<size_t>(n) * n, 0.0f);
            const unsigned workers = std::max(1u, std::min(32u, std::thread::hardware_concurrency()));
            std::vector<std::unique_ptr<WorldGenerator>> copies;
            for (unsigned t = 0; t < workers; ++t) copies.push_back(std::make_unique<WorldGenerator>(*this));
            std::atomic<int> nextRow{0};
            std::vector<std::thread> pool;
            for (unsigned t = 0; t < workers; ++t)
                pool.emplace_back([&, t]() {
                    WorldGenerator& g = *copies[t];
                    for (int j = nextRow++; j < n; j = nextRow++)
                        for (int i = 0; i < n; ++i) cellMin[static_cast<size_t>(j) * n + i] = cellMinimum(g, i, j);
                });
            for (auto& th : pool) th.join();
            // The map samples a cell at its corner, the body index at its centre: both land in the cell (floor), both read its minimum.
            hydroHeight = [&cellMin, n](float x, float z) -> float {
                const int i = std::clamp(static_cast<int>(std::floor((x - kHydroOrigin) / kHydroCell + 1e-3f)), 0, n - 1);
                const int j = std::clamp(static_cast<int>(std::floor((z - kHydroOrigin) / kHydroCell + 1e-3f)), 0, n - 1);
                return cellMin[static_cast<size_t>(j) * n + i];
            };
        }
        phaseMark(1);
        m_hydro = std::make_shared<HydrologyMap>(hydroHeight, kHydroOrigin, kHydroOrigin,
                                                 kHydroCells, kHydroCells, kHydroCell, seaLvl);
        phaseMark(2);
        // 51.12: the bake sees the carve - a carved channel drains the basin it crosses. Before the body index (it labels the
        // levels) and before the cache (the entry is immutable once shared). m_worldForge is null here (reset above), so the
        // columns sampled carry no road grading; river columns never read the bake (grading is riverOrder == 0 only).
        // 51.17: the drain's carved surfaces, seeded from the store (verified above); a cell the file lacks is computed and added.
        std::map<int, float> memo = storedDrain;   // a river cell beside several bodies is scanned once
        const size_t storedDrainCells = memo.size();
        if (m_carveDrainsBasins) {
            m_hydro->drainCarvedBasins(*m_flow, hydroHeight, [this, &memo](int cell) {
                auto it = memo.find(cell);
                if (it != memo.end()) return it->second;
                return memo[cell] = carvedRiverSurfaceInCell(cell);
            });
            clearColumnCache();   // the samples taken by the drain were made against the undrained bake
            LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] Carved channels drained " << m_hydro->basinsDrained()
                         << " basins (" << m_hydro->basinsUnresolved() << " unresolved: no carved column in the exit cell)");
        }
        // Body identity rides the bake (tangible-water Phase A). Built HERE because volumeEst needs
        // the flood's height function, which is not retained anywhere after this scope.
        phaseMark(3);
        m_waterBodies = std::make_shared<WaterBodyIndex>(*m_hydro, hydroHeight);
        phaseMark(4);
        // 51.17: write the store after a fresh bake (none, another key, rejected) or when the drain asked a cell the file lacked.
        if (useStore) {
            m_bakeStoreStats.drainCells = static_cast<int>(memo.size());
            if (!storeLoaded || memo.size() != storedDrainCells) {
                const long bytes = writeHydroStore(m_bakeStorePath, storeKey, m_bakeFloodsTerrain ? cellMin : std::vector<float>{}, memo);
                if (bytes < 0) LOG_WARN("WorldGenerator", "[WORLD_GENERATOR] Could not write the stored bake " + m_bakeStorePath);
                else {
                    m_bakeStoreStats.fileBytes = bytes;
                    if (m_bakeStoreStats.state == BsNone) m_bakeStoreStats.state = BsWritten;
                }
            }
            LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] Stored bake " << bakeStoreStateName(m_bakeStoreStats.state) << ": load "
                         << m_bakeStoreStats.loadMs << " ms, verify " << m_bakeStoreStats.verifyMs << " ms, " << m_bakeStoreStats.fileBytes
                         << " bytes");
        }
        m_bakeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - bakeT0).count();
        if (m_bakeFloodsTerrain) {
            m_shoreLip = true;     // the bake is in place: the terrain now holds every water it records
            clearColumnCache();    // samples taken during the bake carry neither the new bake nor the guarantee
            LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] Lakes flood the cell minima (every " << m_bakeMinStride
                         << " m): bake " << m_bakeSeconds << " s");
        }
    }
    LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] Water bodies labeled: "
             << m_waterBodies->bodies().size() << " bodies");
    if (mesoBake)
        LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] M2d-4 valley envelope: " << m_flow->valleySourceCount()
                 << " source entries, warp inversions beyond 1 u: " << m_warpInverseFailures);
    if (mesoBake) {
        const FlowField::PerchStats& ps = m_flow->perchStats();
        std::string per;
        for (size_t i = 0; i < ps.changed.size(); ++i) per += (i ? "," : "") + std::to_string(ps.changed[i]);
        LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] M2d-4 perch rounds: " << ps.rounds << " over " << ps.reaches
                 << " carved reaches, reaches moved per round [" << per << "], cumulative lowering max " << ps.maxLowering
                 << " u, sum " << ps.sumLowering << " u, " << ps.loweredOver8 << " reaches lowered by more than 8 u; band columns "
                 << ps.columns << ", bank reads " << ps.banks << ", band overflows " << ps.overflow << ", last round's worst deficit "
                 << ps.worstDeficitLeft << " u; knees (end lowered more than 1 u beyond the base) " << ps.knees << ", deepest END lowering " << ps.maxEndLowering
                 << " u; D38 cascades " << ps.cascades << ", lip pairs in the cell lists " << ps.lipPairs
                 << ", source lists beyond the cap " << ps.longLists);
        {
            std::string byRound;
            for (size_t i = 0; i < ps.maxLowByRound.size(); ++i) byRound += (i ? "," : "") + std::to_string(ps.maxLowByRound[i]).substr(0, 5);
            LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] M2d-4 perch deepest base lowering after each round [" << byRound << "]");
        }
        for (const FlowField::PerchStats::Deep& dp : ps.deepest) {
            std::string hist, nat, fin;
            for (size_t i = 0; i < dp.baseByRound.size(); ++i) hist += (i ? "," : "") + std::to_string(dp.baseByRound[i]).substr(0, 6);
            for (size_t i = 0; i < dp.natStations.size(); ++i) { nat += (i ? "," : "") + std::to_string(dp.natStations[i]).substr(0, 6); fin += (i ? "," : "") + std::to_string(dp.stations[i]).substr(0, 6); }
            LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] M2d-4 perch deepest detail: cell " << dp.cell << " base by round [" << hist << "] natural stations [" << nat << "] final [" << fin << "]");
            if (dp.rounds > 0)
                LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] M2d-4 perch deepest drive: cell " << dp.cell << " bank (" << dp.bankX << "," << dp.bankZ << ") local rim " << dp.bankRim
                         << " at t " << dp.bankT << " | winner " << dp.lastSrc << " env " << dp.srcEnv << " rim " << dp.srcRim << " perp " << dp.srcPerp << " behind " << dp.srcBehind
                         << " floor " << dp.srcFloor << " penalty " << dp.srcPenalty << " | deficit " << dp.lastDeficit);
        }
        for (const FlowField::PerchStats::Deep& dp : ps.deepest)
            LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] M2d-4 perch deepest: cell " << dp.cell << " (" << dp.cell % m_flow->cellsX() << "," << dp.cell / m_flow->cellsX()
                     << ") lowered " << dp.lowering << " u over " << dp.rounds << " rounds, last driven by source " << dp.lastSrc
                     << (dp.lastSrc >= 0 ? " (" + std::to_string(dp.lastSrc % m_flow->cellsX()) + "," + std::to_string(dp.lastSrc / m_flow->cellsX()) + ")" : std::string())
                     << " folded " << (dp.lastSrc >= 0 && m_flow->isFoldedSource(dp.lastSrc) ? 1 : 0) << " deficit " << dp.lastDeficit << " u");
    }
    LOG_INFO_FMT("WorldGenerator", "[WORLD_GENERATOR] Hydrology baked: " << hydroCells << "x" << hydroCells
             << " cells at " << hydroCell << " u" << (mesoBake ? " (meso, centre-sampled, " : " (")
             << inflows.size() << " macro inflows), seaLevel=" << seaLvl << ", maxAccum=" << m_flow->maxAccum()
             << " maxOrder=" << m_flow->maxOrder()
             << " drainageComplete=" << (m_flow->drainageComplete() ? 1 : 0));
    // Loud misconfiguration guard (docs/archive/Water.md §2e): terrain that never reaches
    // sea level gives Priority-Flood no ocean outlet, so the whole region is one closed basin that
    // fills to its spill — lakes perch on hillsides and every downstream water diagnosis is chasing
    // a config error. Say so HERE, at bake time, instead of letting it surface as a "water bug".
    if (!m_hydro->hasOutlet()) {
        LOG_WARN_FMT("WorldGenerator", "[WORLD_GENERATOR] Hydrology bake has NO sea outlet: min terrain "
                 << m_hydro->minTerrain() << " sits ABOVE seaLevel " << seaLvl
                 << ". Every basin fills to its spill (perched hillside lakes). Set game.json "
                    "water.seaLevel to a level the terrain actually reaches.");
    }
    // Store in the cache (another thread may have baked the same key meanwhile — keep the first, they
    // are identical). Bounded: evict oldest once over the cap (few distinct configs in practice).
    {
        std::lock_guard<std::mutex> lock(g_hydroCacheMutex);
        bool present = false;
        for (const auto& e : g_hydroCache)
            if (e.first == key) present = true;  // someone else inserted it; ours is identical
        if (!present) {
            HydroBake b;
            b.hydro = m_hydro; b.flow = m_flow; b.bodies = m_waterBodies;
            b.rim = m_rimCorrector; b.coast = m_coast;   // M2c / M2e-2
            b.stage = m_stageProfile; b.store = m_bakeStoreStats; b.seconds = m_bakeSeconds;   // 58.5 / 51.17
            for (int p = 0; p < 5; ++p) b.phase[p] = m_bakePhase[p];
            g_hydroCache.push_back({key, b});
            if (g_hydroCache.size() > kHydroCacheCap) g_hydroCache.erase(g_hydroCache.begin());
        }
    }
    bakeWorldForgePlan();
}

// Bake (or clear) the WorldForge plan against the current hydrology backings. Runs at the
// end of every rebuildCoarseModel — columns sampled for the biome-hostility probe see NO
// roads (m_worldForge was reset at the top of the rebuild), so the plan cannot feed back
// into its own siting and two generators with identical config bake identical plans.
void WorldGenerator::bakeWorldForgePlan() {
    m_worldForge.reset();
    m_civ.reset();
    m_corridors.reset();
    m_boxDemand.clear();
    m_boxRealizedRoute.clear();
    if (!m_worldForgeParams.enabled) return;
    // M3a (D18): the continent-wide civ plan over the macro sheet; the box plan below is then
    // seeded by the civ sites inside the hydrology box (city..hamlet; outposts wait for M4's
    // routes), tiers mapped to the three the realizer knows.
    constexpr bool kCivEnabled = true;
    WorldForgeParams boxParams = m_worldForgeParams;
    if (kCivEnabled && m_worldForgeParams.civ && m_sheetMode && m_macroSheet) {
        CivPlan::Inputs in;
        in.macro = m_macroSheet.get();
        in.seaLevel = terrainParams.seaLevelY;
        in.seed = seed;
        const float cf = terrainParams.climateFrequency;
        const uint32_t s = seed;
        in.climate = [s, cf](float x, float z, float& t, float& m) {
            t = tnFbm(x * cf, 100.0f, z * cf, 4, 0.5f, 2.0f, s);
            m = tnFbm(x * cf, 200.0f, z * cf, 4, 0.5f, 2.0f, s);
        };
        m_civ = CivPlan::bake(in, m_worldForgeParams);
        LOG_INFO_FMT("WorldGenerator", "[CIV] continent plan: " << m_civ->sites().size() << " sites over "
                     << m_civ->landKm2() << " km2 of land in " << m_civ->bakeMs() << " ms; refusals " << m_civ->refusals().size());
        // M4a (D25/D27/D28): the continent corridor graph over the live civ sites; the box plan
        // below routes along it and the column sampler stamps it at macro fidelity outside the box.
        constexpr bool kCorridorsEnabled = true;
        if (kCorridorsEnabled) {
            CorridorGraph::Inputs cin;
            cin.macro = m_macroSheet.get();
            cin.civ = m_civ.get();
            cin.seaLevel = terrainParams.seaLevelY;
            m_corridors = CorridorGraph::bake(cin, m_worldForgeParams);
            LOG_INFO_FMT("WorldGenerator", "[CORRIDORS] " << m_corridors->routes().size() << " routes, "
                         << m_corridors->totalLengthU() / 1000.0f << " km, shared cells " << m_corridors->sharedCells()
                         << ", junction cells " << m_corridors->junctionCells() << ", unroutable " << m_corridors->unroutable()
                         << " in " << m_corridors->bakeMs() << " ms");
        }
        boxParams.sitePins.clear();
        boxParams.pinTiers.clear();
        if (m_hydro) {
            const float x0 = m_hydro->originX(), z0 = m_hydro->originZ();
            const float x1 = x0 + m_hydro->cellsX() * m_hydro->cellSize(), z1 = z0 + m_hydro->cellsZ() * m_hydro->cellSize();
            for (const auto& site : m_civ->sites()) {
                if (site.tier > CivPlan::Hamlet) continue;
                // M3b (D22): a ruin is a state the forge cannot dress yet - never seeded as a live
                // settlement (red 2026-10-22: an abandoned hamlet came back as a live box hamlet)
                if (site.state == CivPlan::Abandoned) continue;
                if (site.pos.x < x0 + kBoxEdgeInsetU || site.pos.x >= x1 - kBoxEdgeInsetU || site.pos.y < z0 + kBoxEdgeInsetU || site.pos.y >= z1 - kBoxEdgeInsetU) continue;
                boxParams.sitePins.push_back(glm::ivec2(static_cast<int>(std::lround(site.pos.x)), static_cast<int>(std::lround(site.pos.y))));
                // M5b-1 (D45, ruled 2026-11-06): the ladder's CITY maps to the city program now that the box plan
                // has a city rect (tierPresetDerived); before, city -> town because it had none. Outposts stay hamlets.
                boxParams.pinTiers.push_back(site.tier == CivPlan::City ? "city" : site.tier == CivPlan::Town ? "town" : (site.tier == CivPlan::Village ? "village" : "hamlet"));
            }
        }
        boxParams.derivedSiteRects = true;   // M5b-1 (D43 (b)): civ-seeded plans take the program-derived site rects
        boxParams.siteCount = std::max(3, static_cast<int>(boxParams.sitePins.size()));
        boxParams.pinRefine = true;   // D18: the macro centre is refined on the 16 u grid (dry, flattest footprint)
        // M4a (D25/D28): the box routes ONLY the corridor graph's demand. Each corridor polyline is
        // walked; every run inside the box (minus the pin margin) becomes a demand edge whose ends
        // are the pinned site there or the point where the corridor crosses the box edge, so the
        // fine road meets the macro stamp outside. Corridors to outposts (not pinned) still get
        // their inside runs as exit-to-exit edges where they pass through.
        if (m_corridors && m_hydro) {
            const float x0 = m_hydro->originX() + kBoxEdgeInsetU, z0 = m_hydro->originZ() + kBoxEdgeInsetU;
            const float x1 = m_hydro->originX() + m_hydro->cellsX() * m_hydro->cellSize() - kBoxEdgeInsetU;
            const float z1 = m_hydro->originZ() + m_hydro->cellsZ() * m_hydro->cellSize() - kBoxEdgeInsetU;
            auto inside = [&](const glm::vec2& p) { return p.x >= x0 && p.x < x1 && p.y >= z0 && p.y < z1; };
            std::unordered_map<int, int> pinOf;   // civ site id -> pin index
            for (size_t i = 0; i < boxParams.sitePins.size(); ++i) {
                for (const auto& site : m_civ->sites())
                    if (static_cast<int>(std::lround(site.pos.x)) == boxParams.sitePins[i].x &&
                        static_cast<int>(std::lround(site.pos.y)) == boxParams.sitePins[i].y) { pinOf[site.id] = static_cast<int>(i); break; }
            }
            auto edgePoint = [&](const glm::vec2& in, const glm::vec2& out) {   // where the segment in->out leaves the box
                float t = 1.0f;
                if (out.x < x0) t = std::min(t, (x0 - in.x) / (out.x - in.x));
                if (out.x >= x1) t = std::min(t, (x1 - 1.0f - in.x) / (out.x - in.x));
                if (out.y < z0) t = std::min(t, (z0 - in.y) / (out.y - in.y));
                if (out.y >= z1) t = std::min(t, (z1 - 1.0f - in.y) / (out.y - in.y));
                return in + (out - in) * glm::clamp(t, 0.0f, 1.0f);
            };
            m_boxDemand.clear();
            m_boxRealizedRoute.assign(m_corridors->routes().size(), 0);
            for (size_t ri = 0; ri < m_corridors->routes().size(); ++ri) {
                const auto& r = m_corridors->routes()[ri];
                const auto& pl = r.polyline;
                if (pl.size() < 2) continue;
                const auto pa = pinOf.find(r.a), pb = pinOf.find(r.b);
                // A TRANSIT track (neither end pinned in the box, class track) is not realized by
                // the box plan — the macro stamp carries it through the box (measured 2026-10-22:
                // 41 demand edges / 47 149 segments / 95-135 s Debug with every transit run
                // realized; the junction reconciliation is O(roads^2 * verts^2)). Roads and
                // highways in transit, and every corridor with a pinned end, are realized.
                if (pa == pinOf.end() && pb == pinOf.end() && r.cls < CorridorGraph::Road) continue;
                m_boxRealizedRoute[ri] = 1;
                int runStartPin = -1; glm::vec2 runStart{0.0f}; bool inRun = false;
                for (size_t k = 0; k < pl.size(); ++k) {
                    const bool in = inside(pl[k]);
                    if (in && !inRun) {   // entering (or starting inside)
                        inRun = true;
                        if (k == 0 && pa != pinOf.end()) { runStartPin = pa->second; runStart = pl[0]; }
                        else { runStartPin = -1; runStart = k == 0 ? pl[0] : edgePoint(pl[k], pl[k - 1]); }
                    } else if (!in && inRun) {   // leaving
                        inRun = false;
                        WorldForgePlan::DemandEdge d; d.a = runStartPin; d.pa = runStart; d.b = -1; d.pb = edgePoint(pl[k - 1], pl[k]); d.cls = r.cls;
                        m_boxDemand.push_back(d);
                    }
                }
                if (inRun) {   // ended inside
                    WorldForgePlan::DemandEdge d; d.a = runStartPin; d.pa = runStart; d.cls = r.cls;
                    if (pb != pinOf.end()) { d.b = pb->second; d.pb = pl.back(); } else { d.b = -1; d.pb = pl.back(); }
                    m_boxDemand.push_back(d);
                }
            }
            LOG_INFO_FMT("WorldGenerator", "[CORRIDORS] box demand: " << m_boxDemand.size() << " edges from " << m_corridors->routes().size() << " corridors");
            if (m_boxDemand.empty())
                LOG_WARN_FMT("WorldGenerator", "[CORRIDORS] no corridor runs inside the box - the box plan falls back to the version-1 siting/routing path (no grade caps, no grade blend)");
        }
    }
    m_worldForge = previewWorldForge(boxParams);
    m_siteFloraMasks = std::make_shared<SiteFloraMasks>();   // M6-8a: the new plan's masks (shared by copies made from here on)
    // Columns memoized during the bake are road-free; road stamping (M1) must re-sample.
    clearColumnCache();
}

// M4a: half a macro cell either side of a corridor polyline (DESIGN: the corridor is one
// macro cell wide; the box plan's fine route is free to wander inside that band).
constexpr float kCorridorBandU = 256.0f;

float WorldGenerator::bakeHeightAt(float x, float z) const {
    if (!m_coarse) return 0.0f;
    const CoarseSample cs = m_coarse->sample(x, z);
    return cs.baseHeight + reliefAt(generationType, seed, static_cast<int>(std::floor(x)), static_cast<int>(std::floor(z)),
                                    cs.continentalness);
}

std::shared_ptr<const WorldForgePlan> WorldGenerator::previewWorldForge(
    const WorldForgeParams& params) {
    if (!m_hydro || !m_flow || !m_waterBodies || !m_coarse) return nullptr;
    // The full-surface height the DRAINAGE network routes on (pure: immutable shared state + seed/type by value — the
    // worker-copy contract). Since WaterCore.md 51.13 the lakes flood the generated surface instead when the recipe's
    // bakeFloodsTerrain is on; the siting keeps this input.
    auto heightAt = baseHeightFn();   // v1: coarse + reliefAt; v2: the meso sheet + the fine band
    // Biome-hostility probe: the full resolved surface material (biome + physical overrides).
    // Captures `this` but is only invoked DURING the bake, on this thread — never stored.
    auto surfaceMat = [this](int x, int z) { return sampleColumn(x, z).surfaceMat; };
    // Bridge probes: the REAL emitted surface (deck ends must meet the actual ground) and the
    // carve-accurate, meander-warped channel line (spans must clear the channel AS CARVED —
    // the raw FlowField line can sit ~a channel-width away from the carved bed).
    auto surfaceY = [this](int x, int z) { return sampleColumn(x, z).surfaceY; };
    auto channel = [this](float x, float z) { return channelHitAt(x, z); };
    auto levelAt = [this](float x, float z) { return waterLevelAt(x, z); };   // M2c: rim-corrected
    // M4a: inside the continent corridor band (half a macro cell either side of the polyline —
    // DESIGN: the corridor is one macro cell wide) a routing step costs the reuse fraction.
    const float reuse = params.clamped().routeReuseFraction;
    auto corridorMul = [this, reuse](float x, float z) {
        if (!m_corridors) return 1.0f;
        int cls = 0;
        return m_corridors->distanceToCorridorU(x, z, &cls) <= kCorridorBandU ? reuse : 1.0f;
    };
    return WorldForgePlan::bake(params, seed, heightAt, *m_hydro, *m_flow, *m_waterBodies,
                                surfaceMat, surfaceY, channel, levelAt, m_corridors ? WorldForgePlan::CorridorFn(corridorMul) : nullptr,
                                (m_corridors && !m_boxDemand.empty()) ? &m_boxDemand : nullptr);
}

std::shared_ptr<const std::vector<WorldGenerator::ColumnSample>>
WorldGenerator::columnsForChunk(const glm::ivec2& colChunk) {
    const uint64_t key = (uint64_t(uint32_t(colChunk.x)) << 32) | uint64_t(uint32_t(colChunk.y));
    auto it = m_lru.columnCache.find(key);
    if (it != m_lru.columnCache.end()) {
        m_lru.columnLru.splice(m_lru.columnLru.begin(), m_lru.columnLru, it->second.second);   // LRU touch
        return it->second.first;
    }

    auto fresh = std::make_shared<std::vector<ColumnSample>>();
    fresh->reserve(32 * 32);
    const auto tsC0 = std::chrono::steady_clock::now();
    for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z)
            fresh->push_back(sampleColumn(colChunk.x * 32 + x, colChunk.y * 32 + z));
    t_columnSampleUs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - tsC0).count());
    ++t_columnBlocks;

    while (m_lru.columnCache.size() >= kColumnCacheMax) {   // LRU eviction
        m_lru.columnCache.erase(m_lru.columnLru.back());
        m_lru.columnLru.pop_back();
    }
    m_lru.columnLru.push_front(key);
    m_lru.columnCache.emplace(key, ColumnCacheEntry(fresh, m_lru.columnLru.begin()));
    return fresh;
}

size_t WorldGenerator::columnCacheSize() const { return m_lru.columnCache.size(); }
size_t WorldGenerator::surfaceCacheSize() const { return m_lru.surfaceCache.size(); }
bool WorldGenerator::cachesSelfConsistent() const {
    auto owned = [](const std::list<uint64_t>& lru, const auto& map) {
        std::unordered_map<const uint64_t*, uint64_t> nodes;
        for (const uint64_t& k : lru) nodes.emplace(&k, k);
        if (nodes.size() != map.size()) return false;
        for (const auto& kv : map) {
            const auto it = nodes.find(&*kv.second.second);
            if (it == nodes.end() || it->second != kv.first) return false;
        }
        return true;
    };
    return owned(m_lru.columnLru, m_lru.columnCache) && owned(m_lru.surfaceLru, m_lru.surfaceCache);
}

std::shared_ptr<const WorldGenerator::SurfaceBlock>
WorldGenerator::surfaceBlockForChunk(const glm::ivec2& colChunk) {
    const uint64_t key = (uint64_t(uint32_t(colChunk.x)) << 32) | uint64_t(uint32_t(colChunk.y));
    auto it = m_lru.surfaceCache.find(key);
    if (it != m_lru.surfaceCache.end()) {
        m_lru.surfaceLru.splice(m_lru.surfaceLru.begin(), m_lru.surfaceLru, it->second.second);
        return it->second.first;
    }
    auto block = std::make_shared<SurfaceBlock>();
    auto colIt = m_lru.columnCache.find(key);
    if (colIt != m_lru.columnCache.end()) {
        // Already sampled for generation: just compact it (no new column samples).
        const std::vector<ColumnSample>& cols = *colIt->second.first;
        for (size_t i = 0; i < 1024; ++i) {
            block->surfaceY[i] = cols[i].surfaceY;
            block->channelDepth[i] = cols[i].channelDepth;
            block->riverOrder[i] = static_cast<int8_t>(cols[i].riverOrder);
            block->carved[i] = cols[i].carvedRiver ? 1 : 0;
            block->riverStage[i] = cols[i].riverStage;   // 51.14 (merge: main's level stage rides the compact record)
            block->groundHeight[i] = cols[i].graded ? cols[i].gradedHeight : cols[i].bedHeight;   // §60 (merge)
        }
    } else {
        // A padding-only block (never generated here): sample the columns once, keep only the
        // surface record. Counted as a fresh block (t_columnBlocks) like any other sampling.
        const auto tsC0 = std::chrono::steady_clock::now();
        for (int x = 0; x < 32; ++x)
            for (int z = 0; z < 32; ++z) {
                const ColumnSample c = sampleColumn(colChunk.x * 32 + x, colChunk.y * 32 + z);
                const size_t i = static_cast<size_t>(x) * 32 + z;
                block->surfaceY[i] = c.surfaceY;
                block->channelDepth[i] = c.channelDepth;
                block->riverOrder[i] = static_cast<int8_t>(c.riverOrder);
                block->carved[i] = c.carvedRiver ? 1 : 0;
                block->riverStage[i] = c.riverStage;
                block->groundHeight[i] = c.graded ? c.gradedHeight : c.bedHeight;   // §60 (merge)
            }
        t_columnSampleUs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - tsC0).count());
        ++t_columnBlocks;
    }
    while (m_lru.surfaceCache.size() >= kSurfaceCacheMax) {
        m_lru.surfaceCache.erase(m_lru.surfaceLru.back());
        m_lru.surfaceLru.pop_back();
    }
    m_lru.surfaceLru.push_front(key);
    m_lru.surfaceCache.emplace(key, SurfaceCacheEntry(block, m_lru.surfaceLru.begin()));
    return block;
}

// docs/VoxelFoundationPlan.md F7.18: one chunk's generation-time water spans, a pure function of the chunk coordinate
// (the memoized column flood clipped to the chunk's y range; bridge piers displace their column). The switched world
// fills ChunkManager's span store from it (WorldGenerator::generateChunk, which stored them on today's Chunk, went
// with D4).
std::vector<WaterSpanLocal> waterSpansForChunk(WorldGenerator& gen, const glm::ivec3& chunkCoord) {
    std::vector<WaterSpanLocal> local;
    if (!gen.hydrology()) return local;
    const WorldForgePlan* forge = gen.worldForge();
    const auto ws = gen.waterColumnSpans(glm::ivec2(chunkCoord.x, chunkCoord.z));
    const float base = static_cast<float>(chunkCoord.y * 32);
    for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z) {
            const size_t i = static_cast<size_t>(x) * 32 + z;
            if (!ws->has[i]) continue;
            // A bridge pier displaces the water in its column (solid from the bed up
            // through the water surface): emit no span there, or the water ribbon
            // renders inside the stone.
            if (forge &&
                forge->bridgeAt(static_cast<float>(chunkCoord.x * 32 + x),
                                static_cast<float>(chunkCoord.z * 32 + z))
                    .pier)
                continue;
            const float lo = std::max(ws->spans[i].waterFloor(), base);   // §60: the water's floor
            const float hi = std::min(ws->spans[i].topY, base + 32.0f);
            if (hi <= lo) continue;   // the span lives in another vertical chunk
            local.push_back({static_cast<uint8_t>(x), static_cast<uint8_t>(z), lo - base, hi - base});
        }
    return local;
}

std::shared_ptr<const WorldGenerator::ChunkColumnSpans>
WorldGenerator::waterSpansForChunkColumn(const glm::ivec2& colChunk) {
    const uint64_t key = (uint64_t(uint32_t(colChunk.x)) << 32) | uint64_t(uint32_t(colChunk.y));
    auto it = m_waterSpanCache.find(key);
    if (it != m_waterSpanCache.end()) return it->second;

    auto fresh = std::make_shared<ChunkColumnSpans>();
    std::vector<WaterSpan> blockSpans;
    std::vector<uint8_t> blockHas, blockFlowing;
    waterSpansForBlock(colChunk.x * 32, colChunk.y * 32, 32, 32, blockSpans, blockHas, &blockFlowing);
    fresh->spans.resize(32 * 32);
    fresh->has.assign(32 * 32, 0);
    fresh->flowing.assign(32 * 32, 0);
    // waterSpansForBlock is row-major (index = z*32 + x); re-index to the ColumnSample order
    // (x*32 + z) so every per-column consumer walks the same layout.
    for (int z = 0; z < 32; ++z)
        for (int x = 0; x < 32; ++x) {
            const size_t src = static_cast<size_t>(z) * 32 + x;
            const size_t dst = static_cast<size_t>(x) * 32 + z;
            if (src < blockHas.size() && blockHas[src]) {
                fresh->spans[dst] = blockSpans[src];
                fresh->has[dst] = 1;
                fresh->flowing[dst] = blockFlowing[src];
            }
        }

    if (m_waterSpanCache.size() >= kColumnCacheMax) {   // FIFO eviction, same policy as columns
        m_waterSpanCache.erase(m_waterSpanCacheOrder.front());
        m_waterSpanCacheOrder.erase(m_waterSpanCacheOrder.begin());
    }
    m_waterSpanCache.emplace(key, fresh);
    m_waterSpanCacheOrder.push_back(key);
    return fresh;
}

bool WorldGenerator::isHeightBased() const {
    switch (generationType) {
        case GenerationType::Perlin:
        case GenerationType::Flat:
        case GenerationType::Mountains:
        case GenerationType::Caves:
            return true;
        default:
            return false;  // Random, City, Custom keep per-voxel paths
    }
}

// Layer-1 ridged relief at a column — PURE (a free function of generation type + seed + position +
// continentalness), so both surfaceVariationFor and the hydrology bake (rebuildCoarseModel) compute
// the SAME surface without a `this` capture or a duplicated copy of the math that could drift.
static float reliefAt(WorldGenerator::GenerationType genType, uint32_t seed, int wx, int wz, float cont) {
    // Layer-1 mountain relief (docs/TerrainGenerationV2.md P0): ridged multifractal, domain-
    // warped so ridgelines bend, gated by a "mountainousness" mask from continentalness so
    // plains stay flat and only high continental interiors grow rough peaks. Returns voxels of
    // relief >= 0 (the continental base + sea level are added in sampleColumn). Flat = no relief.
    if (genType == WorldGenerator::GenerationType::Flat) return 0.0f;

    // Domain warp the sample position (Quilez: fbm(p + fbm(p))) so ridges braid organically.
    const float warpF = 0.006f, warpAmp = 40.0f;
    const float wxw = wx + tnFbm(wx * warpF, 900.0f, wz * warpF, 2, 0.5f, 2.0f, seed) * warpAmp;
    const float wzw = wz + tnFbm(wx * warpF, 950.0f, wz * warpF, 2, 0.5f, 2.0f, seed) * warpAmp;

    // Two ridged bands: a BROAD massif (the sloped bulk of a mountain) + FINE detail (roughness).
    // Summed, a peak's height is reached gradually over the broad wavelength → flanks slope up
    // instead of jumping vertically. The fine band is decorrelated by a distinct seed.
    const float broad = clamp01(tnRidgedMultifractal(wxw * kRmFreqBroad, wzw * kRmFreqBroad, seed) / kRidgedNorm);
    const float fine  = clamp01(tnRidgedMultifractal(wxw * kRmFreq, wzw * kRmFreq, seed ^ 0x51EDu) / kRidgedNorm);

    // Mountainousness mask (continentalness passed in by the caller): low continental land is
    // gentle, high continental interior is alpine. Mountains bias the whole map upward and rougher;
    // Perlin/Caves get gentler rolling hills.
    if (genType == WorldGenerator::GenerationType::Mountains) {
        const float mask = smoothstep01(0.20f, 0.70f, cont);
        return (broad * kMtnBroadAmp + fine * kMtnFineAmp) * mask;
    }
    // Perlin / Caves: gentler, hills emerge above mid-continentalness.
    const float mask = smoothstep01(0.40f, 0.85f, cont);
    return (broad * kHillBroadAmp + fine * kHillFineAmp) * mask;
}

// M1 (v2 sheet mode): reliefAt's two bands served separately: the BROAD band is baked into the
// meso tile at 32 u (then relaxed), the FINE band stays per column at 1 u. Same warp, same mask,
// same amplitudes; v1's reliefAt stays byte-identical (D10).
static float broadReliefAt(WorldGenerator::GenerationType genType, uint32_t seed, int wx, int wz, float cont) {
    if (genType == WorldGenerator::GenerationType::Flat) return 0.0f;
    const float warpF = 0.006f, warpAmp = 40.0f;
    const float wxw = wx + tnFbm(wx * warpF, 900.0f, wz * warpF, 2, 0.5f, 2.0f, seed) * warpAmp;
    const float wzw = wz + tnFbm(wx * warpF, 950.0f, wz * warpF, 2, 0.5f, 2.0f, seed) * warpAmp;
    const float broad = clamp01(tnRidgedMultifractal(wxw * kRmFreqBroad, wzw * kRmFreqBroad, seed) / kRidgedNorm);
    if (genType == WorldGenerator::GenerationType::Mountains)
        return broad * kMtnBroadAmp * smoothstep01(0.20f, 0.70f, cont);
    return broad * kHillBroadAmp * smoothstep01(0.40f, 0.85f, cont);
}
static float fineReliefAt(WorldGenerator::GenerationType genType, uint32_t seed, int wx, int wz, float cont) {
    if (genType == WorldGenerator::GenerationType::Flat) return 0.0f;
    const float warpF = 0.006f, warpAmp = 40.0f;
    const float wxw = wx + tnFbm(wx * warpF, 900.0f, wz * warpF, 2, 0.5f, 2.0f, seed) * warpAmp;
    const float wzw = wz + tnFbm(wx * warpF, 950.0f, wz * warpF, 2, 0.5f, 2.0f, seed) * warpAmp;
    const float fine = clamp01(tnRidgedMultifractal(wxw * kRmFreq, wzw * kRmFreq, seed ^ 0x51EDu) / kRidgedNorm);
    if (genType == WorldGenerator::GenerationType::Mountains)
        return fine * kMtnFineAmp * smoothstep01(0.20f, 0.70f, cont);
    return fine * kHillFineAmp * smoothstep01(0.40f, 0.85f, cont);
}

float WorldGenerator::surfaceVariationFor(int wx, int wz, float cont) {
    return reliefAt(generationType, seed, wx, wz, cont);
}

// How far the shoreline refinement may search for the body a column belongs to.
// ⚑THIS IS A CORRECTNESS BOUND, NOT A TUNING KNOB — set by the DIRECTIVE, not by cost. A budget
// smaller than the bake's worst shoreline error TRUNCATES a basin's fill mid-slope, and the
// exposed cross-section renders as a free-standing WALL of water — impossible-by-construction
// water, the exact thing "water must be tied to the terrain holding it" forbids. That defect
// SHIPPED at 48 ("covers the 128 m cell, with margin" — wrong: the fine contour can sit multiple
// cells beyond the coarse boundary on gentle shelves; the user stood on span-dry seabed at
// (156,701) facing the truncation wall, 2026-08-04). 256 covers TWO full bake cells including
// diagonals. The cost is real (the sampling margin grows with this number) and is paid, measured,
// and reported — not traded against the invariant.
static constexpr int kWaterExtentSteps = 256;

bool WorldGenerator::waterSpanAt(int worldX, int worldZ, WaterSpan& out) {
    // ⚑NO LONGER GATED ON THE BAKE. The bake used to decide both whether a column was wet and how
    // high the water stood; it now decides neither. Terrain shape plus the world's sea level are
    // sufficient, which is what "water bodies are defined by the terrain holding them" means once
    // it reaches code. Flat worlds are exempt: they are authored, not sculpted, and have no basins.
    if (generationType == GenerationType::Flat) return false;

    // ⚑THE LEVEL IS DERIVED FROM THE TERRAIN, NOT SUPPLIED. USER DIRECTIVE: "it should be impossible
    // to just add water without a basin to put it in." So nothing here proposes a water height —
    // fillBasinAt reports the SPILL, the cheapest way out of this column's container, and the rule
    // below only chooses which kind of container it is. The coarse bake is not consulted for the
    // level at all; it is a hint about where bodies exist, never the authority on their surface.
    // ⚑A PURE TERRAIN-DERIVED FILL WAS TRIED HERE AND MEASURED FAILING. `fillBasinAt` alone —
    // spill <= sea means ocean, spill > sea means an enclosed basin at its own rim — is correct in
    // principle and unaffordable in practice. Measured over the inland lake at (4200..4500,
    // -14950..-14600): the bake calls 1079 columns wet, the terrain-derived fill found **14**, a
    // 99.3% disagreement, with a mean depth of 1.07 voxels. It was finding puddles, not a lake.
    //
    // Cause: that body's bbox is ~512 units across and the budget is 48 steps, so the flood walks
    // its budget WITHOUT EVER LEAVING THE LAKE BED, escapes having crossed nothing but bed, and
    // reports a spill of ~120 against a true rim of 148.9 — depth zero, no water. A bounded local
    // flood cannot find a large basin's rim, and a budget big enough to try would be ruinous at
    // 3.4 ms/column.
    //
    // So the division of labour is: the COARSE BAKE supplies global connectivity (which is exactly
    // what a 32 km Priority-Flood is good at and what a local search can never be), and the fine
    // pass refines only the BOUNDARY — which is local, and therefore cheap. fillBasinAt keeps its
    // job as the API that makes "water without a basin" unrepresentable; it is just not the right
    // tool for identifying a continent's lakes.
    // ⚑ONE DEFINITION OF THE ANSWER, NOT TWO. This delegates to the batch pass over a 1x1 block
    // rather than running its own flood. An earlier version had a separate per-column implementation
    // (`connectedBodyLevel`) and the batch pass was written to "match" it — the equivalence test
    // immediately found them disagreeing, because the batch flood had no step bound. Two
    // implementations of one rule will always drift; the second one silently becomes the definition
    // once generation calls it. So the batch IS the definition, and the single-column form is a
    // view onto it. Costly per column (it samples the whole padded neighbourhood for one answer),
    // which is correct for what this now is: a probe, not the generation path.
    std::vector<WaterSpan> spans;
    std::vector<uint8_t> hasSpan;
    waterSpansForBlock(worldX, worldZ, 1, 1, spans, hasSpan);
    if (spans.empty() || !hasSpan[0]) return false;
    out = spans[0];
    return true;
}

// Padding sampled around a requested block so its border columns can still see the bodies they
// belong to, and so neighbouring blocks agree where they meet. Matches kWaterExtentSteps: the batch
// pass must be able to reach exactly as far as the per-column query it replaces, or the two would
// disagree at precisely the shoreline columns this whole exercise is about.
static constexpr int kWaterBlockMargin = kWaterExtentSteps;

void WorldGenerator::waterSpansForBlock(int minX, int minZ, int w, int d,
                                        std::vector<WaterSpan>& spans, std::vector<uint8_t>& hasSpan,
                                        std::vector<uint8_t>* flowing) {
    if (w <= 0 || d <= 0) { spans.clear(); hasSpan.clear(); if (flowing) flowing->clear(); return; }
    spans.assign(static_cast<size_t>(w) * d, WaterSpan{});
    hasSpan.assign(static_cast<size_t>(w) * d, 0);
    if (flowing) flowing->assign(static_cast<size_t>(w) * d, 0);
    if (generationType == GenerationType::Flat || !m_hydro) return;   // same exemptions as waterSpanAt

    // Sample the padded area ONCE. This is the entire cost of the function and the reason it is
    // affordable: (w + 2m) * (d + 2m) terrain samples total, versus w*d separate floods each
    // re-sampling hundreds of columns.
    const int pw = w + 2 * kWaterBlockMargin, pd = d + 2 * kWaterBlockMargin;
    const int px = minX - kWaterBlockMargin, pz = minZ - kWaterBlockMargin;
    const size_t pn = static_cast<size_t>(pw) * static_cast<size_t>(pd);

    std::vector<float> ground(pn), baked(pn), level(pn), filled(pn), rdepth(pn), rstage(pn), cground(pn);
    std::vector<float> lowGround(pn, std::numeric_limits<float>::infinity());   // §60: a column's lowest 1/8 m ground, where it dips under its cube
    std::vector<int>   surf(pn);
    std::vector<uint8_t> river(pn, 0);

    // ⚑SAMPLED THROUGH THE CHUNK COLUMN CACHE, NOT COLUMN-BY-COLUMN. The margin is a real tax —
    // resolving one 32x32 chunk means sampling a 128x128 padded area, 16x more columns than the
    // chunk itself contains. But neighbouring chunks' padded areas OVERLAP almost entirely, and
    // `columnsForChunk` already memoizes a whole chunk's samples. Going through it means the margin
    // is paid once per chunk-of-terrain across a streaming session instead of once per chunk-of-water,
    // so the amortized cost collapses toward one sample per column. A padded area spans at most 5x5
    // chunk columns, and kColumnCacheMax is sized to hold that whole padded area at once.
    //
    // The span is checked at COMPILE TIME rather than described in prose: the previous version of
    // this comment claimed "at most 5x5 chunk columns, comfortably inside the 128-entry cache",
    // which was true at margin 48 and silently became false at 256 (18x18 = 324 columns vs a
    // 128-entry FIFO cache — every block evicting what it was about to re-read). Raising the
    // extent again now fails the build instead of quietly destroying the amortization.
    {
        constexpr int    kPaddedSide = 32 + 2 * kWaterExtentSteps;      // a chunk request, padded
        constexpr size_t kChunkSpan  = static_cast<size_t>(kPaddedSide / 32 + 2);  // worst-case, both edges
        static_assert(kChunkSpan * kChunkSpan <= kSurfaceCacheMax,
                      "kWaterExtentSteps grew past what kSurfaceCacheMax can hold: one padded water "
                      "block no longer fits the surface cache, so it will thrash. Raise "
                      "kSurfaceCacheMax (WorldGenerator.h) to at least kChunkSpan^2.");
    }
    auto floorDiv = [](int a, int b) { return (a >= 0) ? (a / b) : -(((-a) + b - 1) / b); };
    const int c0x = floorDiv(px, 32), c1x = floorDiv(px + pw - 1, 32);
    const int c0z = floorDiv(pz, 32), c1z = floorDiv(pz + pd - 1, 32);
    for (int cz = c0z; cz <= c1z; ++cz)
        for (int cx = c0x; cx <= c1x; ++cx) {
            const auto blk = surfaceBlockForChunk(glm::ivec2(cx, cz));   // compact LRU, not the column cache (M1e)
            for (int lx = 0; lx < 32; ++lx)
                for (int lz = 0; lz < 32; ++lz) {
                    const int gx = cx * 32 + lx - px, gz = cz * 32 + lz - pz;   // into the padded grid
                    if (gx < 0 || gz < 0 || gx >= pw || gz >= pd) continue;
                    const size_t i = static_cast<size_t>(gz) * pw + gx;
                    const size_t ci = static_cast<size_t>(lx) * 32 + lz;
                    surf[i]   = blk->surfaceY[ci];  // x-major, z-minor
                    river[i]  = blk->carved[ci];   // Phase D4: a carved channel column holds its river span (M2b-2: the class)
                    rdepth[i] = blk->channelDepth[ci];
                    rstage[i] = blk->riverStage[ci];   // 51.14: the level stage (-1e30 = none)
                    filled[i] = m_hydro->filledAt(static_cast<float>(cx * 32 + lx) + 0.5f,
                                                  static_cast<float>(cz * 32 + lz) + 0.5f);
                    ground[i] = static_cast<float>(surf[i]) + 1.0f;   // top face of the solid voxel
                    cground[i] = blk->groundHeight[ci];   // §60: the 1/8 m terrain's ground height (StorageLab's groundOf)
                    baked[i]  = waterLevelAt(static_cast<float>(cx * 32 + lx) + 0.5f,   // M2c: rim-corrected
                                             static_cast<float>(cz * 32 + lz) + 0.5f);
                }
        }

    // §60: the flood and the spans read the 1/8 m terrain's ground (ContinuousGround.h - the function the terrain is built from,
    // equal to its grid at every sub-column). Where a column's sand dips under its whole cube (the bed's fraction under one half), its
    // LOWEST sub-column ground is the column's ground: under the water there, the column holds it (it was called dry, and the wet
    // column beside it drew its side face down to the sand - the shore's water walls). Exact over the 8 x 8 sub-columns only where the
    // 3 x 3 neighbours' lowest height lets the ground dip under the cube (a lower bound: the bilinear never goes under its corners).
    if (!s_waterOnCubeGroundForTest) {
        auto cg = [&](int ix, int iz) { return cground[static_cast<size_t>(iz - pz) * pw + static_cast<size_t>(ix - px)]; };
        for (int gz = 1; gz < pd - 1; ++gz)
            for (int gx = 1; gx < pw - 1; ++gx) {
                const size_t i = static_cast<size_t>(gz) * pw + gx;
                if (river[i]) continue;   // a carved channel keeps its own span
                float lowest = cground[i];
                for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) lowest = std::min(lowest, cground[i + static_cast<size_t>(dz) * pw + dx]);
                if (continuousSolidTop(lowest) >= ground[i]) continue;   // the ground cannot dip under the cube here
                const int wx = px + gx, wz = pz + gz;
                float low = std::numeric_limits<float>::infinity();
                for (int sz = 0; sz < kContinuousVoxelsPerM; ++sz)
                    for (int sx = 0; sx < kContinuousVoxelsPerM; ++sx)
                        low = std::min(low, continuousSolidTop(continuousGroundAt(static_cast<float>(wx) + (sx + 0.5f) / kContinuousVoxelsPerM,
                                                                                  static_cast<float>(wz) + (sz + 0.5f) / kContinuousVoxelsPerM, cg)));
                if (low < ground[i]) { lowGround[i] = low; ground[i] = low; }
            }
    }
    floodBodiesOverGrid(pw, pd, ground.data(), baked.data(), level.data(), kWaterExtentSteps, filled.data(), river.data());

    // Keep only the requested block; the margin's answers are under-resolved by construction.
    for (int z = 0; z < d; ++z)
        for (int x = 0; x < w; ++x) {
            const size_t src = static_cast<size_t>(z + kWaterBlockMargin) * pw + (x + kWaterBlockMargin);
            const size_t dst = static_cast<size_t>(z) * w + x;
            // Phase D4 (WaterRethink 8.8 step 1): a carved channel column holds ONE river span, bed
            // (the top face of the carved bed voxel) to bed + the parabolic carve depth - the
            // water that fills the carve back to the valley floor, sloping along the reach as the
            // per-column representation allows and the flat 128 m grid could not. Orders 1-2
            // (creek shelves at 2/3) need a float bottom in WaterSpan and stay a logged gap.
            if (river[src]) {
                if (flowing) (*flowing)[dst] = 1;   // §3.9: the same river[] decision, exposed (spans unchanged)
                WaterSpan rs; rs.bottomY = surf[src] + 1; rs.topY = static_cast<float>(rs.bottomY) + rdepth[src];
                if (m_levelRivers && rstage[src] > -1e29f) rs.topY = rstage[src];   // 51.14: the level stage
                if (rs.depth() >= kMinSpanDepthFwd) { spans[dst] = rs; hasSpan[dst] = 1; }
                continue;
            }
            if (level[src] <= kNoBody * 0.5f) continue;
            // Containment is still decided by buildOpenWaterSpan against the column's REAL surface,
            // exactly as in the single-column path. The batch pass changes how the LEVEL is found,
            // never whether the terrain holds it.
            // §60: a column whose 1/8 m ground dips under its cube - its water starts at its lowest sand (a run's top is the water's
            // LEVEL, 58.18: the record fills the air under it, between the sand's bumps, up to the true waterline)
            if (lowGround[src] < static_cast<float>(surf[src]) + 1.0f) {
                if (!std::isfinite(level[src]) || level[src] - lowGround[src] < kMinSpanDepthFwd) continue;
                WaterSpan s; s.bottomY = static_cast<int>(std::floor(lowGround[src])); s.floorY = lowGround[src]; s.topY = level[src];
                spans[dst] = s; hasSpan[dst] = 1;
                continue;
            }
            if (buildOpenWaterSpan(surf[src], level[src], spans[dst])) hasSpan[dst] = 1;
        }
}

// 58.5: sampleColumn's valley floor (col.valleyFloor = the coarse base + the biomes' blended height offset), alone: the climate
// warp, the climate fields and the Gaussian biome blend exactly as sampleColumn computes them (ValleyFloorAtMatchesTheColumn pins it)
float WorldGenerator::valleyFloorAt(int wx, int wz) {
    auto to01 = [](float n) { float v = (n + 1.0f) * 0.5f; return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    const float cf = terrainParams.climateFrequency;
    const float warpAmp = 16.0f, warpF = cf * 2.0f;
    const float swx = wx + perlinNoise3D(wx * warpF, 500.0f, wz * warpF, 2, 0.5f, 2.0f) * warpAmp;
    const float swz = wz + perlinNoise3D(wx * warpF, 600.0f, wz * warpF, 2, 0.5f, 2.0f) * warpAmp;
    const float temperature = expandContrast(to01(perlinNoise3D(swx * cf, 100.0f, swz * cf, 4, 0.5f, 2.0f)));
    const float moisture = expandContrast(to01(perlinNoise3D(swx * cf, 200.0f, swz * cf, 4, 0.5f, 2.0f)));
    const CoarseSample coarse = m_coarse->sample(static_cast<float>(wx), static_cast<float>(wz));
    float totalW = 0.0f, blendOffset = 0.0f;
    constexpr float kSigma2 = 2.0f * 0.15f * 0.15f;
    for (const Biome& b : m_biomes) {
        const float dt = temperature - (b.tempMin + b.tempMax) * 0.5f, dm = moisture - (b.moistMin + b.moistMax) * 0.5f;
        const float dc = coarse.continentalness - (b.contMin + b.contMax) * 0.5f;
        const float w = std::exp(-(dt * dt + dm * dm + dc * dc) / kSigma2);
        totalW += w; blendOffset += w * b.heightOffset;
    }
    blendOffset = totalW > 0.0f ? blendOffset / totalW : 0.0f;
    return coarse.baseHeight + blendOffset;
}

// 58.5 (54.2's call): A RIVER'S STAGE FALLS DOWNSTREAM. 51.14 set the stage to the column's valley floor - smooth, level across the
// channel, but not monotone along it (RiverCarve: +0.3 m over 40 m downstream - a reach stood 0.45 m above the record at its upstream
// edge and a dam's pool was refilled backwards from below). Per river cell (order >= 3), its segment (the cell's centre to its
// downstream cell's) sampled every 4 m: the running minimum of the valley floor, entered at the minimum of the upstream cells' ends
// (cells processed by ascending accumulation: every upstream cell first). A pure function of the bake - the same in any order and
// for any chunk. A column's stage is then min(its valley floor, the profile at its t) - never above its own floor (the banks hold
// it); the profile is sampled on the segment's straight line where the column sits on the meandered channel, so a column can sit a
// little below the profile and a neighbour back on it (bounded and measured by RiverStageFallsDownstream).
void WorldGenerator::buildStageProfiles() {
    m_stageProfile.reset();
    if (!m_levelRivers || !m_fallingRiverStage || !m_flow) return;
    const FlowField& F = *m_flow;
    const int n = F.cellsX() * F.cellsZ();
    auto prof = std::make_shared<std::vector<std::vector<float>>>(static_cast<size_t>(n));
    std::vector<int> cells;
    for (int c = 0; c < n; ++c) if (F.orderOfCell(c) >= 3) cells.push_back(c);
    std::stable_sort(cells.begin(), cells.end(), [&F](int a, int b) { return F.accumOfCell(a) < F.accumOfCell(b); });
    std::vector<float> capIn(static_cast<size_t>(n), std::numeric_limits<float>::infinity());
    for (int c : cells) {
        const int d = F.downstreamOfCell(c);
        const glm::vec2 a = F.cellCentre(c), b = (d != c && d >= 0) ? F.cellCentre(d) : a;
        std::vector<float>& p = (*prof)[static_cast<size_t>(c)];
        p.resize(kStageSamples + 1);
        float run = capIn[static_cast<size_t>(c)];
        for (int k = 0; k <= kStageSamples; ++k) {
            const glm::vec2 q = a + (b - a) * (static_cast<float>(k) / kStageSamples);
            run = std::min(run, valleyFloorAt(static_cast<int>(std::floor(q.x)), static_cast<int>(std::floor(q.y))));
            p[static_cast<size_t>(k)] = run;
        }
        if (d != c && d >= 0 && F.orderOfCell(d) >= 3) capIn[static_cast<size_t>(d)] = std::min(capIn[static_cast<size_t>(d)], run);
    }
    m_stageProfile = prof;
}

float WorldGenerator::stageProfileAt(int cell, float t) const {
    if (!m_stageProfile || cell < 0 || static_cast<size_t>(cell) >= m_stageProfile->size()) return std::numeric_limits<float>::quiet_NaN();
    const auto& p = (*m_stageProfile)[static_cast<size_t>(cell)];
    if (p.empty()) return std::numeric_limits<float>::quiet_NaN();
    const float x = std::clamp(t, 0.0f, 1.0f) * kStageSamples;
    const int i = std::min(static_cast<int>(x), kStageSamples - 1);
    const float f = x - static_cast<float>(i);
    return p[static_cast<size_t>(i)] + (p[static_cast<size_t>(i) + 1] - p[static_cast<size_t>(i)]) * f;
}

WorldGenerator::ColumnSample WorldGenerator::sampleColumn(int wx, int wz) {
    ColumnSample col;
    // Empty worlds are populated exclusively by authored structures. Keep a
    // finite sentinel for surface-only consumers, while the grid-8 terrain
    // builder uses isEmpty() to bypass rasterization at every elevation.
    if (generationType == GenerationType::Empty) {
        col.surfaceY = -1000000;
        col.bedHeight = -1000000.0f;
        col.valleyFloor = -1000000.0f;
        return col;
    }
    auto tpPhase = std::chrono::steady_clock::now();
    auto markPhase = [&tpPhase](int k) {
        const auto n = std::chrono::steady_clock::now();
        const uint64_t ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(n - tpPhase).count());
        t_colPhaseNs[k] += ns;
        g_colPhaseNs[k].fetch_add(ns, std::memory_order_relaxed);
        tpPhase = n;
    };
    // Low-frequency climate fields, decorrelated via distinct sample offsets, mapped to [0,1].
    // Continentalness is lower-frequency still (continents larger than biomes).
    auto to01 = [](float n) { float v = (n + 1.0f) * 0.5f; return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    const float cf = terrainParams.climateFrequency;
    // Domain warp: offset the climate sample position by a separate noise so biome borders
    // are organic and wandering instead of straight Voronoi contours. 4 climate octaves add
    // fine detail so borders are ragged, not clean curves.
    const float warpAmp = 16.0f;
    const float warpF = cf * 2.0f;
    const float swx = wx + perlinNoise3D(wx * warpF, 500.0f, wz * warpF, 2, 0.5f, 2.0f) * warpAmp;
    const float swz = wz + perlinNoise3D(wx * warpF, 600.0f, wz * warpF, 2, 0.5f, 2.0f) * warpAmp;
    // Expand contrast so climate reaches its hot/cold and wet/dry extremes; without it the central
    // full-range biome (Plains) wins ~98% and extreme biomes (Desert/Tundra/Jungle) never appear.
    // M1 (v2 sheet mode, D10): climate from the meso tile's raw planes at the WARPED position
    // (the warp above keeps biome borders ragged), base + continentalness from the macro sheet:
    // zero noise evals in this block (ColumnCostBench). v1 keeps the per-column noise + the
    // coarse model byte-for-byte.
    const bool sheet = m_sheetMode && m_macroSheet && m_mesoPager;
    CoarseSample coarse;
    if (sheet) {
        float tRaw = 0.0f, mRaw = 0.0f;
        m_mesoPager->climateAt(swx, swz, tRaw, mRaw);
        col.temperature = expandContrast(to01(tRaw));
        col.moisture    = expandContrast(to01(mRaw));
        const MacroCell mc = m_macroSheet->sampleAt(static_cast<float>(wx), static_cast<float>(wz));
        coarse.baseHeight = mc.baseHeight;
        coarse.continentalness = mc.continentalness;
    } else {
        col.temperature     = expandContrast(to01(perlinNoise3D(swx * cf, 100.0f, swz * cf, 4, 0.5f, 2.0f)));
        col.moisture        = expandContrast(to01(perlinNoise3D(swx * cf, 200.0f, swz * cf, 4, 0.5f, 2.0f)));
        // Continentalness + continental base elevation come from the Layer-0 coarse model
        // (docs/TerrainGenerationV2.md). It is very low frequency, so per-chunk interpolation is
        // effectively exact; this is the seam where Layer 1 reads the global landmass shape.
        coarse = m_coarse->sample(static_cast<float>(wx), static_cast<float>(wz));
    }
    col.continentalness = coarse.continentalness;

    markPhase(0);
    // Biome selection + height blending: weight each biome by a Gaussian of the distance
    // from this column's climate to the biome's climate-cell CENTRE (a smooth Voronoi). The
    // dominant (nearest) biome supplies materials — hard material borders are fine — while the
    // height params are BLENDED across biomes so elevation transitions don't cliff.
    float totalW = 0.0f, blendScale = 0.0f, blendOffset = 0.0f, bestW = -1.0f;
    int best = 0;
    constexpr float kSigma2 = 2.0f * 0.15f * 0.15f;  // blend width in climate space
    for (size_t i = 0; i < m_biomes.size(); ++i) {
        const Biome& b = m_biomes[i];
        float ct = (b.tempMin + b.tempMax) * 0.5f;
        float cm = (b.moistMin + b.moistMax) * 0.5f;
        float cc = (b.contMin + b.contMax) * 0.5f;   // continentalness cell centre
        float dt = col.temperature - ct, dm = col.moisture - cm, dc = col.continentalness - cc;
        // Continentalness is a 3rd Voronoi axis. Biomes that leave it full-range share centre 0.5,
        // so dc is identical across them and cancels — temp+moisture alone decide (no regression).
        // A biome with a narrow continentalness range pulls its centre off 0.5 and genuinely gates
        // on ocean-distance/elevation (the hook for P2 ocean/coast biomes).
        float w = std::exp(-(dt * dt + dm * dm + dc * dc) / kSigma2);
        totalW += w;
        blendScale  += w * b.heightScale;
        blendOffset += w * b.heightOffset;
        if (w > bestW) { bestW = w; best = static_cast<int>(i); }
    }
    col.biomeIndex = best;
    if (totalW > 0.0f) { blendScale /= totalW; blendOffset /= totalW; }
    else { blendScale = 1.0f; blendOffset = 0.0f; }

    markPhase(1);
    // Resolve the surface material, applying per-column scatter in patches (e.g. a forest
    // floor that's mostly dirt with grass patches). Patch-frequency noise so it clumps.
    const Biome& sel = m_biomes.empty() ? Biome{} : m_biomes[best];
    col.surfaceMat = sel.surfaceMaterial;
    if (!sel.surfaceAlt.empty() && sel.surfaceAltChance > 0.0f) {
        float s = to01(perlinNoise3D(wx * 0.15f, 700.0f, wz * 0.15f, 2, 0.5f, 2.0f));
        if (s < sel.surfaceAltChance) col.surfaceMat = sel.surfaceAlt;
    }

    markPhase(2);
    if (generationType == GenerationType::Flat) {
        // Deliberately the ENGINE constant, not terrainParams.seaLevelY: Flat worlds are authored
        // against "solid below Y=16", and a water.seaLevel override must not move their ground.
        col.surfaceY = static_cast<int>(kSeaLevelY);  // Flat stays flat; biome affects material only
    } else {
        // surfaceY = Layer-0 continental base (sea level + landmass rise/ocean carve)
        //          + Layer-1 ridged mountain relief, scaled by the biome's height extremeness.
        // The old ±9 continental cap is gone — the base now spans kContinentalMin..kContinentalMax
        // and peaks reach ~kSeaLevelY + kContinentalMax + kMountainAmp (~384 above sea level).
        // v2: the meso tile holds base + the BROAD band (relaxed); the fine band stays per column.
        // Clamped >= 0 so the valley rule below ("drive relief to 0 at the thalweg") still holds.
        float relief = sheet
            ? std::max(0.0f, m_mesoPager->heightAt(static_cast<float>(wx), static_cast<float>(wz)) - coarse.baseHeight)
                  + fineReliefAt(generationType, seed, wx, wz, coarse.continentalness)
            : surfaceVariationFor(wx, wz, coarse.continentalness);

        // P2 valley shaping (docs/TerrainGenerationV2.md §P2): near a river, attenuate Layer-1 relief
        // toward the channel centreline so the river seats in a SMOOTH valley floor rather than a thin
        // slot buried by relief roughness. Relief is >= 0, so driving it to 0 at the thalweg makes the
        // channel the local minimum by construction. The corridor is a few channel-widths wide
        // (kValleyWidthMul); outside it, relief is untouched. Guarded on m_flow.
        // MEANDER: warp the query coordinate so straight D8 cell-channels carve as SINUOUS rivers in
        // world space. The SAME warped (mwx,mwz) drives BOTH the valley shaping and the carve below, so
        // valley and channel stay aligned. Two decorrelated fbm bands (distinct offsets) give an x/z
        // displacement of up to ~kMeanderAmp; smooth, so the meandered channel is continuous (no seam).
        float mwx = static_cast<float>(wx), mwz = static_cast<float>(wz);
        float creekSwale = 0.0f;   // bounded creek dip (water-as-terrain-stage P2), voxels
        float channelBedSlope = -1.0f;   // M2d-3: >= 0 on a profiled channel column (bed material)
        bool nearCreek = false;    // 25.22: within the swale - the only columns the carve's corner fill looks at
        float nearRiverDist = 1e30f; int nearRiverOrder = 0;   // 51.14: the nearest order >= 3 channel (warped distance)
        if (m_flow) {
            const glm::vec2 m = meanderedChannelPos(static_cast<float>(wx), static_cast<float>(wz));
            mwx = m.x;
            mwz = m.y;
        }
        // M2d perf: the local-width field is zero farther than ~2 cells (64 u) from every channel,
        // beyond every query's reach (hit test <= 3.4 u, the warp <= 14 u, the creek swale), so such
        // a column skips the channel queries entirely. v1 has no field: always. (The M2d-4 valley
        // envelope reaches farther and is read for every v2 column below — a baked per-cell list.)
        const bool nearChannel = m_flow && (!m_flow->areaLaw() || m_flow->localHalfWidthAt(mwx, mwz) > 0.0f ||
                                            m_flow->localHalfWidthAt(static_cast<float>(wx), static_cast<float>(wz)) > 0.0f);

        // M2d-4 (D36, version 2): the valley SECTION beside carved channels is an ENVELOPE the ground
        // may not exceed — a flat alluvial floor at the bankfull rim across kValleyWidthMul half-widths,
        // then a side at FlowField::kValleySideSlope — the natural wins where lower or steeper
        // (applied below, after the coast).
        // read at the column's WORLD centre: the envelope is baked in world space (its polylines are
        // the channels' inverse-warped lines), so no warp and no stretch estimate here
        const float valleyEnv = (m_flow && m_flow->areaLaw())
            ? m_flow->valleyEnvelopeAt(static_cast<float>(wx) + 0.5f, static_cast<float>(wz) + 0.5f, mwx, mwz) : 1e30f;

        // P2 valley shaping (docs/TerrainGenerationV2.md §P2): attenuate Layer-1 relief toward the
        // (meandered) channel centreline so the river seats in a SMOOTH valley floor, not a thin slot.
        if (nearChannel) {
            // Version 1 ONLY (the per-order table, byte for byte — the pinned hashes): a FRACTION of
            // the relief, 0 at the centreline. Version 2 uses the envelope instead: on 100–300 u of
            // mountain relief the fraction made walls of 10–64 u per column (m2d4_red_green.txt).
            if (!m_flow->areaLaw()) {
                const float maxValleyHalf = FlowField::channelHalfWidth(6) * kValleyWidthMul;
                const FlowField::NearestChannel nc = m_flow->nearestChannel(mwx, mwz, maxValleyHalf);
                nearRiverDist = nc.dist; nearRiverOrder = nc.order;   // 51.14: the bank guarantee's reach
                if (nc.carved) {
                    const float valleyHalf = nc.halfWidth * kValleyWidthMul;
                    relief *= smoothstep01(0.0f, valleyHalf, nc.dist);  // 0 at centreline → full at edge
                }
            }

            // Creek SWALE (water-as-terrain-stage P2): orders 1-2 get a NARROW, BOUNDED parabolic
            // dip — a swale the creek lies in, over a band ~2 channel-widths wide, aligned with the
            // ribbon via the same meandered (mwx,mwz). This is what makes a creek read as shaped BY
            // the terrain instead of painted across it. The dip is an ABSOLUTE depth (~1.6 voxels
            // at the centreline), deliberately NOT a fraction of relief: a fractional attenuation
            // (the big rivers' valley rule) scaled by mountain relief cut measured 55-voxel slot
            // canyons along 3-voxel-wide creeks — a fraction is only safe over a wide valley.
            // M2b-2: under the law the swale is two of THAT creek's widths; the table keeps 3 u.
            const float creekSearchHalf = m_flow->areaLaw() ? std::max(2.0f, 2.0f * m_flow->maxCreekHalfWidth())
                                                            : FlowField::channelHalfWidth(2) * 2.0f;   // 3 voxels
            const FlowField::NearestChannel cs = m_flow->nearestChannel(mwx, mwz, creekSearchHalf, 1);
            const float creekSwaleHalf = m_flow->areaLaw() ? std::max(2.0f, 2.0f * cs.halfWidth) : creekSearchHalf;
            if (cs.order >= 1 && !cs.carved && cs.dist < creekSwaleHalf) {
                constexpr float kCreekSwaleDepth = 1.6f;
                const float t = cs.dist / creekSwaleHalf;
                creekSwale = kCreekSwaleDepth * (1.0f - t * t);
                nearCreek = true;
            }
        }
        col.bedHeight = coarse.baseHeight + relief * blendScale + blendOffset - creekSwale;   // 25.22: the continuous height
        col.valleyFloor = coarse.baseHeight + blendOffset;   // 51.14: the relief-free height (the valley floor at a centreline)
        // M2e-2: the coast shape — beach face + berm + backshore ramp on land, the Dean profile at
        // sea — applied before the river carve so a mouth cuts through the beach.
        if (kCoastShapingEnabled && m_coast && m_coast->hasOcean()) {
            const float sd = m_coast->signedDistAt(static_cast<float>(wx), static_cast<float>(wz));
            const float sea = terrainParams.seaLevelY;
            if (sd > -kNearshoreWidth && sd < 1e29f) {
                float profile;
                if (sd >= 0.0f) {
                    profile = (sd <= kBeachFaceWidth) ? sea + sd * kBeachFaceSlope
                                                      : sea + kBermHeight + (sd - kBeachFaceWidth) * kBackshoreRise;
                } else {
                    profile = sea - kDeanA * std::pow(-sd, 2.0f / 3.0f);
                }
                const bool onFace = sd >= 0.0f && sd <= kBeachFaceWidth;
                if (col.bedHeight > profile) {
                    // cliff coasts keep their rock: the scree rule's slope on the meso height
                    const auto gr = m_mesoPager ? m_mesoPager->gradientAt(static_cast<float>(wx), static_cast<float>(wz)) : std::pair<float, float>(0.0f, 0.0f);
                    const float localSlope = std::sqrt(gr.first * gr.first + gr.second * gr.second);
                    if (localSlope > kRockSlope && sd >= 0.0f) col.coastCliff = true;
                    else { col.bedHeight = profile; col.coastBand = onFace || sd < 0.0f; }
                } else if (onFace) {
                    // The beach FACE is a sediment body: a shore lying below it (a low flat, a creek
                    // swale running onto the beach) is filled up to it, so the face is the profile
                    // exactly; the river carve that follows cuts the creek's own channel across it.
                    col.bedHeight = profile;
                    col.coastBand = true;
                } else if (sd < 0.0f) {
                    col.coastBand = true;   // nearshore seabed deeper than the profile: left as it is
                }
            }
        }
        // M2d-4 (D36): cut to the valley envelope, never filled - AFTER the coast (the beach face and the
        // backshore ramp are part of the natural the bed profile is sampled from: naturalGroundAt) and
        // BEFORE the carve (the bed overrides the envelope inside the channel). GREEN 3's diagnostics
        // found the two in the wrong order: the backshore ramp had cut a coastal mountain 64 u below the
        // river's rim (an "embankment"), and the beach-face fill stood 7 u over an envelope-cut column.
        if (col.bedHeight > valleyEnv) col.bedHeight = valleyEnv;
        col.surfaceY = static_cast<int>(std::floor(col.bedHeight));

        markPhase(3);
        // P2 river carve: lower the smooth valley floor further where the network runs a channel
        // (order ≥ 3; orders 1-2 are sub-voxel → no bed), a parabolic bed (deepest at the centreline).
        // Done BEFORE the material overrides so a carved bed that dips below sea level reads as seabed
        // Sand. riverOrder marks the bed for the flora gate + the water runtime (WaterSystemV2 fills
        // the channel; the carve only shapes the terrain).
        if (nearChannel) {
            const FlowField::ChannelHit ch = m_flow->channelAt(mwx, mwz);
            if (ch.hit) {
                // TERRAIN carve is order ≥ 3 ONLY. Orders 1-2 (creeks) report fractional WATER
                // depths for the runtime's ribbon pin — an order-2 centreline (0.66) would lround
                // to a full-voxel trench here, which is exactly the wrong outcome for a sub-voxel
                // creek. riverOrder is still recorded for every order: the water runtime and the
                // flora gate both consume it (no trees standing in the creek line).
                if (ch.carved && ch.hasProfile && !ch.inBasin) {
                    // M2d-1 (v2): the bed IS the longitudinal profile — carved where the terrain
                    // stands above it, filled where it dips below (a dried pit on the river line
                    // becomes an alluvial floor, not a step up) — with the parabolic cross-section
                    // rising from the profile at the centreline to profile + depth at the bank, and
                    // the surface voxel on the 1/3 u grid (bedShelf). Inside a coarse basin the bed
                    // is the basin floor: untouched (D17: the basin shape is the deliverable).
                    const float t2 = ch.fullDepth > 0.0f ? std::max(0.0f, 1.0f - ch.depth / ch.fullDepth) : 1.0f;
                    const float bed = ch.bedProfile + ch.fullDepth * t2;
                    col.bedHeight = bed;
                    col.surfaceY = static_cast<int>(std::floor(bed));
                    col.bedShelf = true;
                } else if (ch.carved) {
                    // (merge) the table's carve, with main's level rivers (51.14 / 58.5). A profiled version-2 bed above
                    // is NOT levelled: the flags are ignored on a version-2 recipe (see rebuildCoarseModel).
                    const int carved = col.surfaceY - static_cast<int>(std::lround(ch.depth));
                    col.bedHeight -= ch.depth;
                    col.surfaceY = carved;
                    if (m_levelRivers && !m_flow->areaLaw()) {   // merge: never on a version-2 bake (a carved reach inside a basin lands here)
                        // WaterCore.md 51.14 RIVERS HOLD LEVEL WATER. D4's span (bed + this carve depth, <= 1 m) draped a film over
                        // ground that still carries the relief term inside the channel (2.8 m on average across one, RiverCarve),
                        // so water stood over water in steps (10-14 thousand faces > 0.25 m a 768 m region). The water stands at
                        // the relief-free height instead - the valley floor the valley shaping drives the ground to at a
                        // centreline: level across the channel and smooth along it (neighbours differ by <= 0.02 m). The bed is cut
                        // at least kMinRiverDepth below it (deeper at the centreline), never raised: depth in [m, m + 1).
                        constexpr float kMinRiverDepth = 1.0f / 3.0f;   // the subcube step; a look default (the owner's call)
                        float S = col.valleyFloor;
                        if (m_fallingRiverStage && m_stageProfile) {   // 58.5: the stage falls downstream - never above the local floor;
                            // set BEFORE the carve below (the bed is cut against the stage that stands, not the floor's)
                            const FlowField::ChannelSeg sg = m_flow->channelSegAt(mwx, mwz);
                            const float P = sg.hit ? stageProfileAt(sg.cell, sg.t) : std::numeric_limits<float>::quiet_NaN();
                            if (!std::isnan(P) && P < S) S = P;
                        }
                        const float m = std::max(ch.depth, kMinRiverDepth);
                        const int stageBed = static_cast<int>(std::floor(S - m)) - 1;   // bed top = floor(S - m) <= S - m
                        // Cut only where the carved ground is within kMaxRiverCut of the stage. Higher ground (the relief term left
                        // toward a wide channel's edges, up to ~10 m) stays as BANK above the water - cutting it to the stage made
                        // 4-8+ m gorge walls along every river (51.14's first try: 2,812 bank faces >= 8 m in the view).
                        constexpr float kMaxRiverCut = 1.0f;   // = the D4 carve depth (orders 3-5)
                        // 58.5: eligibility against the FLOOR (51.14's rule: relief left toward the edges stays bank), the cut to the stage that stands
                        if (static_cast<float>(carved + 1) <= col.valleyFloor + kMaxRiverCut) col.surfaceY = std::min(carved, stageBed);
                        col.bedHeight = std::min(col.bedHeight, static_cast<float>(col.surfaceY + 1));
                        col.riverStage = S;
                    }
                } else if (ch.hasProfile && !ch.inBasin) {
                    // M2d-1, creeks (v2): a creek never climbs over a bump on its line — where the
                    // terrain stands above the longitudinal profile the bed is cut down to it (the
                    // same parabolic section); a DIP below the profile is left as it is (a sub-cell
                    // pit on a creek line is a pond basin, the fine-pond machinery's shape).
                    const float t2 = ch.fullDepth > 0.0f ? std::max(0.0f, 1.0f - ch.depth / ch.fullDepth) : 1.0f;
                    const float bed = ch.bedProfile + ch.fullDepth * t2;
                    if (bed < col.bedHeight) {
                        col.bedHeight = bed;
                        col.surfaceY = static_cast<int>(std::floor(bed));
                        col.bedShelf = true;
                    }
                }
                col.riverOrder = ch.order;
                col.carvedRiver = ch.carved;   // M2b-2: the class, not the order, says "carved"
                if (ch.hasProfile && !ch.inBasin) channelBedSlope = ch.bedSlope;
                col.channelDepth = ch.depth;
                // Creek BED RECESS (water-as-terrain-stage P2): the inner band of an order 1-2
                // channel — same 0.15 depth threshold the runtime pin uses (WaterManager::
                // applyRiverInflows), so every pinned ribbon cell gets a recess and the parabolic
                // band edges get neither. generateChunk emits the surface voxel as a 2-layer
                // subcube shelf (floor 2/3): the ribbon rests 1/3 voxel below its banks.
                // WaterCore.md 25.22: with the 1/3 m carve on, the WHOLE channel width is bed - the 0.15 band (the old CA ribbon's
                // pin threshold) is ~0.74 voxel either side of a warped, meandering centreline: a 1-voxel line that steps
                // DIAGONALLY, and water, which crosses faces not corners, pooled at the first step (C-T10, 2026-10-11)
                col.creekBed = (!ch.carved && ch.depth >= (m_creekCarve ? 1e-4f : 0.15f));
            }
            // 25.22 CORNER FILL: a band around a warped, meandering centreline still pinches to a diagonal step in places (40
            // corner-only joins in 8 test windows with the full-width band), and water crosses faces, not corners. A column is
            // also bed when it is a face shared by two diagonal band columns that share no other face. Pure: four channel
            // queries of neighbouring POSITIONS, no neighbour's sample - a chunk and a whole region agree by construction.
            if (m_creekCarve && nearCreek && !col.creekBed) {
                bool fill = false;
                for (int sx = -1; sx <= 1 && !fill; sx += 2)
                    for (int dz = -1; dz <= 1 && !fill; dz += 2)
                        fill = inCreekBand(wx + sx, wz) && inCreekBand(wx, wz + dz) && !inCreekBand(wx + sx, wz + dz);
                if (fill) { col.creekBed = true; if (col.riverOrder == 0) col.riverOrder = 1; }
            }
        }

        // WaterCore.md 51.13 THE SHORE GUARANTEE: no wall of water. A column whose own bake cell is dry, beside a cell holding water
        // at level L, never has its top below L - the cell minima the bake flooded put such a cell's sampled minimum at >= L, and
        // this lifts whatever the sampling missed (51.13 measured <= 3 m at 8 m spacing). Carved river columns (order >= 3) keep
        // their channel and their own span. Reads only the bake at this column's cell and its four neighbours: a pure function of
        // world position, so a chunk and a whole region agree. Off while a bake is made (m_shoreLip) - the bake must see the
        // terrain without it.
        if (m_shoreLip && m_hydro && col.riverOrder < 3) {
            const float fx = static_cast<float>(wx) + 0.5f, fz = static_cast<float>(wz) + 0.5f;
            if (!m_hydro->hasWater(fx, fz)) {
                const float cs = m_hydro->cellSize();
                float L = HydrologyMap::NO_WATER;
                L = std::max(L, m_hydro->waterLevelAt(fx + cs, fz));
                L = std::max(L, m_hydro->waterLevelAt(fx - cs, fz));
                L = std::max(L, m_hydro->waterLevelAt(fx, fz + cs));
                L = std::max(L, m_hydro->waterLevelAt(fx, fz - cs));
                // 51.14: a creek shelf's drawn top is below surfaceY + 1 (25.22's 1/3 m carve) - compare what is drawn, or a lake
                // stands up to 1 m over the shelf at a creek mouth (11 faces in the 51.4c view, found when the census read it).
                const float top = (col.creekBed && m_levelRivers) ? drawnTop(col) : static_cast<float>(col.surfaceY + 1);
                if (L > HydrologyMap::NO_WATER * 0.5f && top < L) {
                    const int lifted = std::max(col.surfaceY, static_cast<int>(std::ceil(L)) - 1);
                    col.shoreLift = lifted - col.surfaceY;
                    col.surfaceY = lifted;
                    col.bedHeight = static_cast<float>(lifted) + 1.0f;
                    col.creekBed = false;   // a lifted column is bank, not a creek's shelf
                }
            }
            // 51.14: a creek SHELF beside or in a lake cell, drawn below a level its full voxel would hold, loses the shelf. The column
            // flood reads whole-voxel tops (a span's bottom is a whole voxel), so the lake stops at surfaceY + 1 >= L and stood over
            // the 1/3-2/3 m shelf as a wall (11 faces in the 51.4c view, inside the lake's own cell where the lift above never looks).
            if (m_levelRivers && col.creekBed) {
                const float cs = m_hydro->cellSize();
                float L = m_hydro->waterLevelAt(fx, fz);
                L = std::max(L, m_hydro->waterLevelAt(fx + cs, fz));
                L = std::max(L, m_hydro->waterLevelAt(fx - cs, fz));
                L = std::max(L, m_hydro->waterLevelAt(fx, fz + cs));
                L = std::max(L, m_hydro->waterLevelAt(fx, fz - cs));
                if (L > HydrologyMap::NO_WATER * 0.5f && drawnTop(col) < L && static_cast<float>(col.surfaceY + 1) >= L)
                    col.creekBed = false;
            }
        }

        markPhase(4);
        // P1 slope + altitude/temperature material overrides (docs/TerrainGenerationV2.md §P1).
        // These layer physical surfacing ON TOP of the biome material: a sand seabed below sea
        // level, exposed rock past the angle of repose, and a lapse-rate snow line. Moderate,
        // gently-sloped land keeps its biome surface. (Flat is exempt — it stays a clean biome map.)
        // Per-world sea level (terrainParams.seaLevelY): the material gates below must agree with
        // the hydrology bake's outlet, or seabed sand / the snow line disagree with where water
        // actually sits. (kSeaLevelY remains the default when no world override exists.)
        const int altitude = col.surfaceY - static_cast<int>(terrainParams.seaLevelY);
        // Local slope (rise/run) via central difference over ±1 column. Reuse the centre column's
        // biome blend (climate varies far slower than the ±1 step) instead of re-running biome
        // selection per neighbor — an approximation good to well under a voxel at this scale.
        auto nbSurfaceY = [&](int nx, int nz) {
            const CoarseSample c = m_coarse->sample(static_cast<float>(nx), static_cast<float>(nz));
            return c.baseHeight + surfaceVariationFor(nx, nz, c.continentalness) * blendScale + blendOffset;
        };
        float dhx, dhz;
        if (sheet) {
            // M1 (resolution 3): the analytic bicubic gradient of the meso height (base + broad
            // band, relaxed): zero evals. The fine band's roughness and the biome blend scale are
            // not in it (an approximation stated in the plan; the 4-neighbour re-sample cost 96 of
            // the 136 evals per column).
            const auto g = m_mesoPager->gradientAt(static_cast<float>(wx), static_cast<float>(wz));
            dhx = g.first;
            dhz = g.second;
        } else {
            dhx = (nbSurfaceY(wx + 1, wz) - nbSurfaceY(wx - 1, wz)) * 0.5f;
            dhz = (nbSurfaceY(wx, wz + 1) - nbSurfaceY(wx, wz - 1)) * 0.5f;
        }
        const float slope = std::sqrt(dhx * dhx + dhz * dhz);
        const float effTemp = col.temperature - altitude * kLapse01PerVoxel;  // colder with altitude

        if (col.surfaceY < static_cast<int>(terrainParams.seaLevelY)) {
            col.surfaceMat = "Sand";    // ocean floor / seabed (water itself arrives in P2)
        } else if (slope > kRockSlope) {
            col.surfaceMat = "Stone";   // too steep for soil to hold → exposed rock / scree
        } else if (effTemp < kTreelineTemp01) {
            col.surfaceMat = "Snow";       // above treeline: bare permanent snowpack (blocks flora)
        } else if (effTemp < kSnowTemp01) {
            col.surfaceMat = "SnowGrass";  // snow lies on forested ground (taiga) — conifers persist
        }
        // else: keep the biome surface material set above (moderate, gently-sloped land).
        // M2e-2 (v2): the shaped coast is sand (the seabed rule above already sands below sea level).
        if (col.coastBand && !col.coastCliff) col.surfaceMat = "Sand";
        // M2d-3 (v2): a channel's bed reads as a bed — gravel on a falling profile, sand on a flat
        // one (kBedGravelSlope). Carved beds and the creek band only; the seabed rule above wins.
        if (channelBedSlope >= 0.0f && (col.carvedRiver || col.creekBed) &&
            col.surfaceY >= static_cast<int>(terrainParams.seaLevelY))
            col.surfaceMat = channelBedSlope >= kBedGravelSlope ? "Gravel" : "Sand";

        markPhase(5);
        // WorldForge road stamp (docs/WorldForge.md M1) — the riverOrder pattern: roads are a
        // pure function of world position via the baked plan, so a streamed chunk and a
        // whole-region pass agree by construction (RoadFieldSeamTest). Roads DRAPE the
        // terrain (no cut/fill at generation time — logged gap); the stamp is the surface
        // material + the flora-gate flag. Where a road meets an order>=3 channel the plan
        // bakes a BRIDGE SPAN (#44): the column keeps its carved/wet terrain and instead
        // carries bridgeDeckY — generateChunk emits a plank deck there, above the surface.
        // Order 1-2 creeks stay fords (sub-voxel deep; the road simply breaks over the line).
        if (m_worldForge) {
            const WorldForgePlan::RoadHit rh =
                m_worldForge->roadAt(static_cast<float>(wx), static_cast<float>(wz));
            const float half = WorldForgePlan::roadHalfWidth(rh.cls);
            const bool onRoad = rh.cls > 0 && rh.dist <= half;
            // Road GRADING: pull the corridor surface to the plan's slope-limited grade
            // profile — LOWERING surfaceY cuts through bumps, RAISING it fills dips and
            // climbs to bridge decks, both falling out of just moving surfaceY before
            // emission. A 3 u shoulder blends back to natural terrain so the earthwork
            // has banks instead of cliffs. Dry columns only: never grade a carved channel
            // (the bridge deck spans it), below sea, or under standing water (a filled
            // causeway must not dam a lake).
            constexpr float kGradeBlend = 3.0f;
            // M4b-2: a corridor-driven plan grades through the CONTINUOUS blend over every road
            // whose corridor + shoulder reaches the column (no nearest-road seam); the version-1
            // plan keeps the nearest road's grade below.
            if (m_worldForge->blendsGrades()) {
                const WorldForgePlan::GradeBlend gb = m_worldForge->gradeBlendAt(static_cast<float>(wx), static_cast<float>(wz), static_cast<float>(col.surfaceY));
                if (gb.weight > 0.0f && col.riverOrder == 0 &&
                    col.surfaceY >= static_cast<int>(terrainParams.seaLevelY) &&
                    !(m_hydro && waterLevelAt(static_cast<float>(wx), static_cast<float>(wz)) > static_cast<float>(col.surfaceY))) {
                    if (gb.surfaceY > -1e29f) {   // M4b-4: an earthwork section (wall tier / rock face / repose bank)
                        col.surfaceY = static_cast<int>(std::lround(gb.surfaceY));
                        if (gb.wallTopY > -1e29f) {
                            col.wallBaseY = static_cast<int>(std::lround(gb.wallBaseY));
                            col.wallTopY = std::max(col.wallBaseY + 1, static_cast<int>(std::lround(gb.wallTopY)));
                            col.surfaceY = col.wallTopY;
                            col.surfaceMat = "Cobblestone";
                            col.wallFace = std::fabs(gb.towardRoad.x) >= std::fabs(gb.towardRoad.y) ? (gb.towardRoad.x < 0.0f ? 0 : 1) : (gb.towardRoad.y < 0.0f ? 2 : 3);
                        }
                        if (gb.rockTopY > -1e29f) {
                            col.rockBaseY = static_cast<int>(std::lround(gb.rockBaseY));
                            col.rockTopY = static_cast<int>(std::lround(gb.rockTopY));
                            if (col.rockTopY > col.rockBaseY && col.rockTopY >= col.surfaceY) col.surfaceMat = "Stone";
                        }
                    } else
                        col.surfaceY = static_cast<int>(std::lround(gb.gradeY * gb.weight + static_cast<float>(col.surfaceY) * (1.0f - gb.weight)));
                    // M4 water-aware routing (2026-11-02): a cut never goes BELOW a water level standing beside the column
                    // - the grading was judged on the natural (dry) surface and could cut a shore column under the
                    // lake's level (the baseline's two residual wet road columns, 0.9 u under): the road is cut down
                    // to the water line, not into the lake
                    if (m_hydro) {
                        const float wl = waterLevelAt(static_cast<float>(wx), static_cast<float>(wz));
                        if (wl > HydrologyMap::NO_WATER + 1.0f && static_cast<float>(col.surfaceY) < wl) {
                            const int atLine = static_cast<int>(std::ceil(wl));
                            if (col.wallTopY != INT_MIN && col.wallTopY < atLine) { col.wallTopY = atLine; }
                            col.surfaceY = std::max(col.surfaceY, atLine);
                        }
                    }
                }
            } else
            if (rh.cls > 0 && rh.gradeY > -1e29f && rh.dist <= half + kGradeBlend &&
                col.riverOrder == 0 &&
                col.surfaceY >= static_cast<int>(terrainParams.seaLevelY) &&
                !(m_hydro && waterLevelAt(static_cast<float>(wx),
                                          static_cast<float>(wz)) >
                                 static_cast<float>(col.surfaceY))) {
                const float w =
                    rh.dist <= half ? 1.0f : 1.0f - (rh.dist - half) / kGradeBlend;
                col.surfaceY = static_cast<int>(std::lround(
                    rh.gradeY * w + static_cast<float>(col.surfaceY) * (1.0f - w)));
                col.graded = true;   // F7.20: the same blend, continuous (top face at gradeY + 1 where w = 1)
                col.gradedHeight = (rh.gradeY + 0.5f) * w + col.bedHeight * (1.0f - w);
            }
            // Deck query gated to road/channel columns so the per-column cost stays bounded
            // (a deck always lies on the road corridor or over the carved channel).
            if (onRoad || col.riverOrder > 0) {
                const WorldForgePlan::BridgeHit bh =
                    m_worldForge->bridgeAt(static_cast<float>(wx), static_cast<float>(wz));
                if (bh.hit()) {
                    col.roadClass = std::max(col.roadClass, bh.cls);   // flora gate covers the deck
                    col.bridgeDeckY = static_cast<int>(bh.deckY);
                    col.bridgeRail = bh.rail;
                    // A pier only exists where there is water/air to stand in: bed below deck.
                    if (bh.pier && col.bridgeDeckY - 1 > col.surfaceY)
                        col.bridgePierTopY = col.bridgeDeckY - 1;
                }
            }
            if (onRoad && col.bridgeDeckY == INT_MIN && col.riverOrder == 0 &&
                col.surfaceY >= static_cast<int>(terrainParams.seaLevelY)) {
                col.roadClass = rh.cls;
                col.roadDist = rh.dist;
                col.surfaceMat = WorldForgePlan::roadMaterial(rh.cls);
            }
        }

        // WaterCore.md 51.14 THE RIVER BANK GUARANTEE: a column that is not a carved channel but lies within reach of one (its
        // half-width + 3, warped distance) never has its top below its own valley floor - the stage of the river beside it, to
        // within the floor's slope (<= 0.02 m between neighbours, measured). Relief is never negative, so ordinary banks already
        // hold; this catches the terms that cut below the floor - a creek swale at a mouth, road grading. After the roads, which
        // would otherwise cut it again. Pure: this column's own floor and channel distance.
        if (m_levelRivers && col.riverOrder < 3 && nearRiverOrder >= 3 &&
            nearRiverDist < FlowField::channelHalfWidth(nearRiverOrder) + 3.0f) {
            const float top = (col.creekBed ? drawnTop(col) : static_cast<float>(col.surfaceY + 1));
            if (top < col.valleyFloor) {
                const int lifted = static_cast<int>(std::ceil(col.valleyFloor)) - 1;
                if (lifted > col.surfaceY || col.creekBed) {
                    col.shoreLift += std::max(0, lifted - col.surfaceY);
                    col.surfaceY = std::max(col.surfaceY, lifted);
                    col.bedHeight = static_cast<float>(col.surfaceY) + 1.0f;
                    col.creekBed = false;   // a lifted column is bank, not a creek's shelf
                }
            }
        }
    }
    // M6-8b-1 (pm_chain691.txt): a planned settlement's terraces, emitted (recipe opt-in). A column on a world road, in
    // a carved channel or under standing water keeps its generated level - the road, the channel and the water line win.
    {
        int terraceY = 0;
        // (D97 - "and over a dry channel" - was built at chain 795 and TAKEN OUT at chain 801: waterLevelAt knows lakes and
        // seas only, so it called every creek channel dry and would have dammed a flowing creek. A channel is left alone.)
        if (/* O57 (pm_chain767.txt): the site wins over a world road */ col.riverOrder == 0 && siteTerraceAt(wx, wz, terraceY) &&
            !(m_hydro && waterLevelAt(static_cast<float>(wx), static_cast<float>(wz)) > static_cast<float>(col.surfaceY))) {
            // the fourth audit of M6 (pm_chain708.txt, G1): never below a water level standing at the column or at one
            // of its 4 neighbours - the rim of a lake is not cut by a terrace, whatever the planner asked
            bool keep = true;
            if (m_hydro) {
                const float levels[5] = {waterLevelAt(static_cast<float>(wx), static_cast<float>(wz)),
                                         waterLevelAt(static_cast<float>(wx + 1), static_cast<float>(wz)), waterLevelAt(static_cast<float>(wx - 1), static_cast<float>(wz)),
                                         waterLevelAt(static_cast<float>(wx), static_cast<float>(wz + 1)), waterLevelAt(static_cast<float>(wx), static_cast<float>(wz - 1))};
                keep = terraceKeepsWater(terraceY, levels);
            }
            // merge with main (WaterCore 65.3: the far tier's near rings are bounded under the 1/8 m continuous ground,
            // graded ? gradedHeight : bedHeight): the terrace is written into that ground too, its top face at terraceY + 1
            // as the cube figure's (the ground's top face is h + 0.5 - the graded road's gradeY + 0.5 rule). It changed
            // surfaceY alone, so the 1/8 m world and the far tier drew the natural ground under a planned terrace.
            if (keep) { col.surfaceY = terraceY; col.bedHeight = static_cast<float>(terraceY) + 0.5f; if (col.graded) col.gradedHeight = col.bedHeight; }
        }
        // M6-8c (pm_chain739.txt; D90 a, PROPOSED): a planned way's cube-level bench - after the terraces, as the
        // realizer does (a way across a terrace's skirt wins); the same exclusions and the same water guard
        int benchY = 0;
        if (/* O57 */ col.riverOrder == 0 && siteWayAt(wx, wz, benchY) &&
            !(m_hydro && waterLevelAt(static_cast<float>(wx), static_cast<float>(wz)) > static_cast<float>(col.surfaceY))) {
            bool keep = true;
            if (m_hydro) {
                const float levels[5] = {waterLevelAt(static_cast<float>(wx), static_cast<float>(wz)),
                                         waterLevelAt(static_cast<float>(wx + 1), static_cast<float>(wz)), waterLevelAt(static_cast<float>(wx - 1), static_cast<float>(wz)),
                                         waterLevelAt(static_cast<float>(wx), static_cast<float>(wz + 1)), waterLevelAt(static_cast<float>(wx), static_cast<float>(wz - 1))};
                keep = terraceKeepsWater(benchY, levels);
            }
            // merge with main (65.3): the bench into the continuous ground too, as the terrace above
            if (keep) { col.surfaceY = benchY; col.bedHeight = static_cast<float>(benchY) + 0.5f; if (col.graded) col.gradedHeight = col.bedHeight; }
        }
    }
    // M4a / D28: beyond the hydrology box the continent corridor is stamped at macro fidelity —
    // material + drape only (no grade, no crossings; those are the box's); inside the box the box
    // plan's roads already follow the corridor at full fidelity, so the stamp is box-exclusive.
    if (m_corridors && col.roadClass == 0 && col.riverOrder == 0 && col.bridgeDeckY == INT_MIN &&
        col.surfaceY >= static_cast<int>(terrainParams.seaLevelY)) {
        // The box plan's roads end at the box edge INSET by the pin margin (kBoxEdgeInsetU, the
        // same inset the demand builder uses), so the stamp must begin there — with the full box
        // here the 512 u ring carried neither road (audit 2026-10-22: a gap at all 27 exits).
        const bool inBox = m_hydro && static_cast<float>(wx) >= m_hydro->originX() + kBoxEdgeInsetU &&
                           static_cast<float>(wz) >= m_hydro->originZ() + kBoxEdgeInsetU &&
                           static_cast<float>(wx) < m_hydro->originX() + m_hydro->cellsX() * m_hydro->cellSize() - kBoxEdgeInsetU &&
                           static_cast<float>(wz) < m_hydro->originZ() + m_hydro->cellsZ() * m_hydro->cellSize() - kBoxEdgeInsetU;
        {
            int cls = 0, route = -1;
            const float d = m_corridors->distanceToCorridorU(static_cast<float>(wx), static_cast<float>(wz), &cls, &route);
            // inside the box only the corridors the box plan does NOT realize (transit tracks)
            const bool stampHere = !inBox || (route >= 0 && route < static_cast<int>(m_boxRealizedRoute.size()) && !m_boxRealizedRoute[static_cast<size_t>(route)]);
            if (stampHere && cls > 0 && d <= WorldForgePlan::roadHalfWidth(cls) &&
                !(m_hydro && waterLevelAt(static_cast<float>(wx), static_cast<float>(wz)) > static_cast<float>(col.surfaceY))) {
                col.roadClass = cls;
                col.roadDist = d;
                col.surfaceMat = WorldForgePlan::roadMaterial(cls);
            }
        }
    }
    markPhase(6);
    return col;
}

// ── Fine-scale ponds (tangible-water Phase B) ────────────────────────────────────────────────

std::shared_ptr<const std::vector<WorldGenerator::StoredFinePond>>
WorldGenerator::finePondsForCell(int cellX, int cellZ) {
    const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(cellX)) << 32) |
                         static_cast<uint64_t>(static_cast<uint32_t>(cellZ));
    auto it = m_finePondCache.find(key);
    if (it != m_finePondCache.end()) return it->second;

    auto fresh = std::make_shared<std::vector<StoredFinePond>>();
    // No fine ponds without a bake (Flat/heightmap worlds keep authored water only).
    if (m_flow && m_hydro) {
        constexpr int kWin = 64, kMargin = 16;
        const int ox = cellX * 32 - kMargin, oz = cellZ * 32 - kMargin;
        auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : (a - b + 1) / b; };
        // Heights via the chunk-column cache (shared with generation — hot when the area has
        // generated). Surface = top face of the surface voxel: water rests on it.
        auto heightAt = [&](int x, int z) -> float {
            const int wx = ox + x, wz = oz + z;
            const int ccx = floorDiv(wx, 32), ccz = floorDiv(wz, 32);
            const auto blk = surfaceBlockForChunk(glm::ivec2(ccx, ccz));   // compact LRU (M1e)
            return static_cast<float>(blk->surfaceY[static_cast<size_t>(wx - ccx * 32) * 32 + (wz - ccz * 32)] + 1);
        };
        int index = 0;
        for (const FinePond& p : discoverFinePonds(heightAt, kWin, kWin)) {
            // OWNERSHIP: the cell containing the deepest column owns the pond — every window
            // that fully contains the basin computes it identically, and exactly one cell
            // claims it (basins near a cell edge whose window can't contain them are dropped
            // by the border rule; accepted coverage loss, documented).
            const glm::ivec2 deepW(ox + p.deepest.x, oz + p.deepest.y);
            if (floorDiv(deepW.x, 32) != cellX || floorDiv(deepW.y, 32) != cellZ) continue;
            // Reject overlap with baked water or a carved channel — those columns already have
            // an owner (the bake's bodies / the river ribbon).
            const float cx = ox + (p.bboxMin.x + p.bboxMax.x + 1) * 0.5f;
            const float cz = oz + (p.bboxMin.y + p.bboxMax.y + 1) * 0.5f;
            if (m_hydro->hasWater(cx, cz) ||
                m_hydro->hasWater(static_cast<float>(deepW.x), static_cast<float>(deepW.y)))
                continue;
            if (channelHitAt(static_cast<float>(deepW.x) + 0.5f,
                             static_cast<float>(deepW.y) + 0.5f).hit)
                continue;

            StoredFinePond sp;
            // Namespaced above bake-body ids; deterministic in (cell, discovery order).
            sp.id = (int64_t(1) << 40) |
                    (static_cast<int64_t>(static_cast<uint16_t>(cellX)) << 24) |
                    (static_cast<int64_t>(static_cast<uint16_t>(cellZ)) << 8) |
                    static_cast<int64_t>(index++);
            sp.level = p.level;
            sp.bboxMinW = glm::ivec2(ox + p.bboxMin.x, oz + p.bboxMin.y);
            sp.bboxMaxW = glm::ivec2(ox + p.bboxMax.x, oz + p.bboxMax.y);
            sp.columns.reserve(p.columns.size());
            for (uint32_t pc : p.columns) {
                const int lx = static_cast<int>(pc >> 16), lz = static_cast<int>(pc & 0xffffu);
                sp.columns.push_back(
                    (static_cast<uint64_t>(static_cast<uint32_t>(ox + lx)) << 32) |
                    static_cast<uint64_t>(static_cast<uint32_t>(oz + lz)));
            }
            std::sort(sp.columns.begin(), sp.columns.end());
            fresh->push_back(std::move(sp));
        }
    }
    if (m_finePondCache.size() >= kFinePondCacheMax) {   // FIFO eviction (column-cache pattern)
        m_finePondCache.erase(m_finePondCacheOrder.front());
        m_finePondCacheOrder.erase(m_finePondCacheOrder.begin());
    }
    m_finePondCache.emplace(key, fresh);
    m_finePondCacheOrder.push_back(key);
    return fresh;
}

WorldGenerator::FinePondHit WorldGenerator::finePondAt(int worldX, int worldZ) {
    FinePondHit hit;
    if (!m_flow || !m_hydro) return hit;
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : (a - b + 1) / b; };
    const int cellX = floorDiv(worldX, 32), cellZ = floorDiv(worldZ, 32);
    const uint64_t colKey = (static_cast<uint64_t>(static_cast<uint32_t>(worldX)) << 32) |
                            static_cast<uint64_t>(static_cast<uint32_t>(worldZ));
    // A pond's columns lie within its owner's ±16-margin window, so the owner is one of the
    // 3×3 cells around this column's cell.
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx) {
            const auto ponds = finePondsForCell(cellX + dx, cellZ + dz);
            for (const StoredFinePond& sp : *ponds) {
                if (worldX < sp.bboxMinW.x || worldX > sp.bboxMaxW.x ||
                    worldZ < sp.bboxMinW.y || worldZ > sp.bboxMaxW.y)
                    continue;
                if (std::binary_search(sp.columns.begin(), sp.columns.end(), colKey)) {
                    hit.id = sp.id;
                    hit.level = sp.level;
                    hit.areaColumns = static_cast<int>(sp.columns.size());
                    return hit;
                }
            }
        }
    return hit;
}

glm::vec2 WorldGenerator::meanderDisplacementForHalfWidth(float wx, float wz, float halfWidth) const {
    // Position in log-λ space; outside the band range the nearest band alone (wide rivers keep the
    // shipped warp; a column far from any channel reads the narrowest band, which no query reaches).
    const float w = 2.0f * halfWidth;
    float lam = (w > 0.0f) ? kMeanderLawCoeff * std::pow(w, kMeanderLawExp) : kMeanderBandLambda[0];
    lam = std::clamp(lam, kMeanderBandLambda[0], kMeanderBandLambda[kMeanderBands - 1]);
    const float L = std::log(lam);
    float wgt[kMeanderBands] = {0.0f, 0.0f, 0.0f};
    if (lam <= kMeanderBandLambda[0]) wgt[0] = 1.0f;
    else if (lam >= kMeanderBandLambda[kMeanderBands - 1]) wgt[kMeanderBands - 1] = 1.0f;
    else {
        for (int k = 0; k + 1 < kMeanderBands; ++k) {
            const float l0 = std::log(kMeanderBandLambda[k]), l1 = std::log(kMeanderBandLambda[k + 1]);
            if (L >= l0 && L <= l1) { const float t = (L - l0) / (l1 - l0); wgt[k] = 1.0f - t; wgt[k + 1] = t; break; }
        }
    }
    glm::vec2 d(0.0f);
    for (int k = 0; k < kMeanderBands; ++k) {
        if (wgt[k] <= 0.0f) continue;    // only the bands in play are evaluated (the M1 eval gate)
        const float f = 1.0f / kMeanderBandLambda[k], amp = kMeanderBandLambda[k] * (kMeanderAmp * kMeanderFreq);
        d.x += wgt[k] * amp * tnFbm(wx * f, kMeanderBandOffset[k], wz * f, 2, 0.5f, 2.0f, seed ^ 0x9271u);
        d.y += wgt[k] * amp * tnFbm(wx * f, kMeanderBandOffset[k] + 60.0f, wz * f, 2, 0.5f, 2.0f, seed ^ 0x9271u);
    }
    return d;
}

glm::vec2 WorldGenerator::meanderedChannelPos(float wx, float wz) const {
    // The ONE meander warp (docs/TerrainGenerationV2.md §P2): everything that touches the channel
    // line — carve, valley, swale, bed shelf (sampleColumn) AND the water runtime's ribbon queries
    // (channelHitAt) — must go through this same displacement, or the water lands beside its bed.
    if (m_flow && m_flow->areaLaw()) {   // M2d-3 (v2): the wavelength follows the local channel width
        const glm::vec2 d = meanderDisplacementForHalfWidth(wx, wz, m_flow->localHalfWidthAt(wx, wz));
        return glm::vec2(wx + d.x, wz + d.y);
    }
    return glm::vec2(
        wx + kMeanderAmp * tnFbm(wx * kMeanderFreq, 71.0f, wz * kMeanderFreq, 2, 0.5f, 2.0f, seed ^ 0x9271u),
        wz + kMeanderAmp * tnFbm(wx * kMeanderFreq, 131.0f, wz * kMeanderFreq, 2, 0.5f, 2.0f, seed ^ 0x9271u));
}

std::vector<WorldGenerator::SpringSite> WorldGenerator::springSites() const {
    std::vector<SpringSite> out;
    if (!m_flow) return out;
    const float cellAreaM2 = m_flow->cellSize() * m_flow->cellSize();
    const float runoffMPerS = (m_runoffMmPerYear * 1e-3f) / (365.25f * 86400.0f);
    for (const FlowField::Spring& s : m_flow->springs()) {
        SpringSite site;
        site.pos = glm::vec2(s.x, s.z);
        site.kind = s.kind;
        site.catchmentKm2 = static_cast<float>(s.catchmentCells) * cellAreaM2 * 1e-6f;
        site.dischargeM3s = static_cast<float>(s.catchmentCells) * cellAreaM2 * runoffMPerS;
        out.push_back(site);
    }
    return out;
}

float WorldGenerator::waterLevelAt(float worldX, float worldZ) {
    if (!m_hydro) return HydrologyMap::NO_WATER;
    if (!m_rimCorrector) return m_hydro->waterLevelAt(worldX, worldZ);
    return m_rimCorrector->waterLevelAt(worldX, worldZ,
                                        [this](int x, int z) { return sampleSurface(x, z).surfaceY; });
}

float WorldGenerator::basinLevel(int32_t bodyId) {
    if (!m_waterBodies) return HydrologyMap::NO_WATER;
    const WaterBodyIndex::Body* b = m_waterBodies->body(bodyId);
    if (!b) return HydrologyMap::NO_WATER;
    if (!m_rimCorrector) return b->level;
    return m_rimCorrector->level(bodyId, [this](int x, int z) { return sampleSurface(x, z).surfaceY; });
}

FlowField::ChannelHit WorldGenerator::channelHitAt(float worldX, float worldZ) const {
    if (!m_flow) return {};
    const glm::vec2 m = meanderedChannelPos(worldX, worldZ);
    return m_flow->channelAt(m.x, m.y);
}

glm::vec2 WorldGenerator::channelFlowDirAt(float worldX, float worldZ) const {
    if (!m_flow) return glm::vec2(0.0f);
    const glm::vec2 m = meanderedChannelPos(worldX, worldZ);
    // Only claim a direction where there IS a channel (a spill on open ground must not read as a
    // river); direction itself is cell-granular, sampled at the warped position for consistency.
    return m_flow->channelAt(m.x, m.y).hit ? m_flow->flowDirAt(m.x, m.y) : glm::vec2(0.0f);
}

WorldGenerator::RiverCurrent WorldGenerator::riverCurrentAt(float worldX, float worldZ) const {
    RiverCurrent rc;
    if (!m_flow || !m_coarse) return rc;
    const glm::vec2 m = meanderedChannelPos(worldX, worldZ);
    const FlowField::ChannelSeg sg = m_flow->channelSegAt(m.x, m.y);
    if (!sg.hit || sg.order < 3) return rc;   // the carve's rule: orders 1-2 shape no channel
    rc.river = true; rc.order = sg.order; rc.cell = sg.cell; rc.t = sg.t;
    if (sg.down == sg.cell) return rc;         // a sink: the river ends here (a lake), no current
    const float L = m_flow->cellSize();
    const glm::vec2 a(sg.ax, sg.az), b(sg.bx, sg.bz);
    const glm::vec2 tS = glm::normalize(b - a);
    // the next segment downstream (b -> its own target) and the main stem upstream (up -> a); absent = this segment's own
    glm::vec2 tN = tS, tU = tS;
    const int dd = m_flow->downstreamOfCell(sg.down);
    if (dd != sg.down && dd >= 0) tN = glm::normalize(m_flow->cellCentre(dd) - b);
    if (sg.up >= 0) tU = glm::normalize(a - m_flow->cellCentre(sg.up));
    // slope (54, measured: the coarse base does not follow a river - flat over the RiverCarve reach - and the bake's filled height
    // falls in whole metres, 20.00 for ~500 m then 19.00): the FILLED height's drop over a window of +-kSlopeCells cells along the
    // drainage chain (the main stem up, the D8 targets down), the chain's height linear between cell centres and the window centred
    // on the column's position (cell + t), so it is continuous along the river. Short chains (a source, a sink) shorten the window.
    constexpr int kSlopeCells = 4;
    float F[2 * kSlopeCells + 2]; int nUp = 0, nDown = 0;   // F[kSlopeCells] = this cell, F[kSlopeCells + 1] = its target
    auto fill = [&](int c) { const glm::vec2 p = m_flow->cellCentre(c); return m_hydro ? m_hydro->filledAt(p.x, p.y) : 0.0f; };
    F[kSlopeCells] = fill(sg.cell); F[kSlopeCells + 1] = fill(sg.down);
    for (int c = sg.up; c >= 0 && nUp < kSlopeCells; c = m_flow->mainUpstreamOfCell(c)) F[kSlopeCells - ++nUp] = fill(c);
    for (int c = sg.down, k = 0; k < kSlopeCells; ++k) {
        const int n = m_flow->downstreamOfCell(c);
        if (n == c || n < 0) break;
        F[kSlopeCells + 2 + nDown++] = fill(n); c = n;
    }
    const float sLo = -static_cast<float>(nUp), sHi = 1.0f + static_cast<float>(nDown);   // the chain's extent, cells from this one
    auto chainAt = [&](float s) {   // s: cells from this cell's centre along the chain
        s = std::clamp(s, sLo, sHi);
        const int i = std::min(static_cast<int>(std::floor(s)), static_cast<int>(sHi) - 1);
        const float f = s - static_cast<float>(i);
        return glm::mix(F[kSlopeCells + i], F[kSlopeCells + i + 1], f);
    };
    const float s0 = std::max(sLo, sg.t - kSlopeCells), s1 = std::min(sHi, sg.t + kSlopeCells);
    rc.slope = s1 > s0 ? (chainAt(s0) - chainAt(s1)) / ((s1 - s0) * L) : 0.0f;
    // direction: this segment's, blended toward the neighbour's within B of a joint (half and half AT the joint: continuous)
    const float B = FlowField::channelHalfWidth(sg.order) + 4.0f;
    const float ds = sg.t * L, de = (1.0f - sg.t) * L;
    glm::vec2 tM = tS;
    if (de < B) tM = glm::mix(tS, tN, 0.5f * (1.0f - de / B));
    else if (ds < B) tM = glm::mix(tS, tU, 0.5f * (1.0f - ds / B));
    if (glm::dot(tM, tM) < 1e-8f) tM = tS;     // opposite neighbours cancelled (a U-turn joint): keep the segment's own
    // the meander warp maps world -> channel space; the channel's world tangent is J^-1 tM (J by central differences, 0.5 m)
    const float e = 0.5f;
    const glm::vec2 dx = (meanderedChannelPos(worldX + e, worldZ) - meanderedChannelPos(worldX - e, worldZ)) / (2.0f * e);
    const glm::vec2 dz = (meanderedChannelPos(worldX, worldZ + e) - meanderedChannelPos(worldX, worldZ - e)) / (2.0f * e);
    const float det = dx.x * dz.y - dz.x * dx.y;   // J = [dx dz] (columns)
    rc.warpDet = det;
    // the ADJUGATE (det x J^-1), not J^-1 (54, measured): where the warp FOLDS (det <= 0, 3 % of the reach's centre band) J^-1
    // reverses the tangent and neighbours ran head-on (179 deg); the adjugate is J^-1's direction where det > 0 and continuous through
    // the fold, keeping the downstream sense
    const glm::vec2 w(dz.y * tM.x - dz.x * tM.y, -dx.y * tM.x + dx.x * tM.y);
    const float len = glm::length(w);
    rc.dir = len > 1e-6f ? w / len : glm::normalize(tM);
    return rc;
}

std::string WorldGenerator::materialForColumn(int worldY, const ColumnSample& col) const {
    if (m_biomes.empty()) return "Stone";
    const Biome& b = m_biomes[col.biomeIndex];
    // M4b-4: the retaining tier and the rock face own their vertical bands of the column
    if (col.wallTopY != INT_MIN && worldY > col.wallBaseY && worldY <= col.wallTopY) return "Cobblestone";
    if (col.rockTopY != INT_MIN && worldY > col.rockBaseY && worldY <= col.rockTopY) return "Stone";
    const int depth = col.surfaceY - worldY;  // 0 at the surface
    if (depth <= 0) return col.surfaceMat;  // per-column (may be a scatter patch)
    if (depth < 4)  return b.subsurfaceMaterial;
    return b.deepMaterial;
}

}  // namespace Phyxel (reopened below: SiteFloraMasks is a namespace-level type)
namespace Phyxel {
struct SiteFloraMasks {
    struct Mask {
        std::once_flag once; int x0 = 0, z0 = 0, w = 0, d = 0; std::vector<uint8_t> cells; nlohmann::json mapJson;
        std::vector<int> terrace;        ///< M6-8b-1: the terrace target (top cube y) per cell of the same extent; INT_MIN = none
        std::vector<int> way;            ///< M6-8c: the way's bench (top cube y) per cell of the same extent; INT_MIN = none
        std::vector<glm::ivec2> terraceChannelCells;   ///< pm_chain824: channel cells the planner left out of its terrace model
        int gradeDisagreements = 0;      ///< lots whose grade here is not the map's terrace_y
    };
    std::mutex mutex;
    std::unordered_map<int, std::unique_ptr<Mask>> bySite;
};

// One bake per site, shared by the generator's copies: the settlement map from the generator's fields alone (M6-8-0)
// and, from it, the cells generation plants no tree on. Used by siteMapJson (M6-8b-0) and siteFloraGated (M6-8a).
// M6-8b-1: while a site is being baked on this thread the ground modifier is bypassed - the planner must read the
// ground BEFORE the terraces (and a re-entry into the same bake would wait on itself)
static thread_local int t_inSiteBake = 0;

static SiteFloraMasks::Mask* bakedSite(WorldGenerator* gen, std::shared_ptr<SiteFloraMasks>& masks, const WorldForgePlan& plan, const WorldForgeSite& site) {
    static constexpr int kReach = 8;         // the mask's skirt around a site's rect (lots and ways lie inside the rect; their margins reach < 8)
    static constexpr int kParcelMargin = 4;  // the realizer's own parcelClearMargin default (SettlementBuildService.cpp)
    static constexpr int kWayShoulder = 2;   // the road gate's own shoulder ("its 2-column shoulder")
    if (!masks) masks = std::make_shared<SiteFloraMasks>();
    SiteFloraMasks::Mask* mk = nullptr;
    {
        std::lock_guard<std::mutex> lock(masks->mutex);
        auto& slot = masks->bySite[site.id];
        if (!slot) slot = std::make_unique<SiteFloraMasks::Mask>();
        mk = slot.get();
    }
    std::call_once(mk->once, [&] {
        struct Bypass { Bypass() { ++t_inSiteBake; } ~Bypass() { --t_inSiteBake; } } bypass;
        const int x0 = site.pos.x - site.width / 2 - kReach, z0 = site.pos.y - site.depth / 2 - kReach;
        const int w = site.width + 2 * kReach + 1, d = site.depth + 2 * kReach + 1;
        nlohmann::json params = Core::WorldForgeBuildService::settlementParamsFor(plan, site);
        params["map_only"] = true;
        Core::SettlementBuildService::Deps deps;
        deps.mapGenerator = gen;
        const auto planned = Core::SettlementBuildService::plan(params, deps);
        if (!planned.ok() || !planned.map.is_object()) {
            LOG_WARN_FMT("WorldGenerator", "site map: site " << site.id << " has no map from the generator ("
                         << planned.error.dump().substr(0, 160) << ") - NO flora gate there, and no stored map for its build");
            return;
        }
        mk->mapJson = planned.map;
        {   // M6-8c (pm_chain739.txt): the ways' bench, from the planner's own paving surface
            mk->terraceChannelCells = planned.terraceChannelCells;   // pm_chain824
            mk->way.assign(static_cast<size_t>(w) * d, INT_MIN);
            for (const auto& wc : planned.wayGrade) {
                const int lx = wc.x - x0, lz = wc.z - z0;
                if (lx >= 0 && lz >= 0 && lx < w && lz < d) mk->way[static_cast<size_t>(lz) * w + lx] = wc.y;
            }
        }
        const Core::SettlementMap map = Core::SettlementMap::fromJson(planned.map);
        mk->x0 = x0; mk->z0 = z0; mk->w = w; mk->d = d;
        mk->cells.assign(static_cast<size_t>(w) * d, 0);
        const auto mark = [&](int ax, int az) {
            const int lx = ax - x0, lz = az - z0;
            if (lx >= 0 && lz >= 0 && lx < w && lz < d) mk->cells[static_cast<size_t>(lz) * w + lx] = 1;
        };
        for (const auto& l : map.lots)   // the lot's RECT and its PARCEL, both (the fourth audit: either can reach where the other does not)
            for (const Core::Rect& pr : {l.rect, l.parcelRect()})
                for (int az = map.originZ + pr.z - kParcelMargin; az < map.originZ + pr.z + pr.d + kParcelMargin; ++az)
                    for (int ax = map.originX + pr.x - kParcelMargin; ax < map.originX + pr.x + pr.w + kParcelMargin; ++ax) mark(ax, az);
        // M6-8b-1: the terraces - the planner's own rule (planParcelTerrace over each parcel in map order, on the
        // ground the earlier ones left, the realizer's 4-cube skirt), read on the generator's emitted surface
        {
            mk->terrace.assign(static_cast<size_t>(w) * d, INT_MIN);
            std::unordered_map<long long, int> terraced;
            const auto key = [](int lx, int lz) { return (static_cast<long long>(lx) << 32) ^ static_cast<unsigned int>(lz); };
            const auto groundAt = [&](int lx, int lz) {
                const auto it = terraced.find(key(lx, lz));
                if (it != terraced.end()) return it->second;
                // Stage 1: the planner's terrace ground (SettlementMapInput::terraceHeightAt) - one under the surface on
                // a creek bed / shelf
                const auto col = gen->sampleSurface(map.originX + lx, map.originZ + lz);
                return col.surfaceY - ((col.creekBed || col.bedShelf) ? 1 : 0);
            };
            for (const auto& l : map.lots) {
                const Core::ParcelTerrace t = Core::planParcelTerrace(l.parcelRect(), 4, groundAt);
                if (!t.ok) continue;
                if (l.hasTerrace && l.terraceY != t.grade) ++mk->gradeDisagreements;
                std::vector<std::pair<long long, int>> apply;
                for (const auto& c : t.cells) {
                    // Stage 1: a channel's column is not terraced (the planner's and the build's rule, O70 / D98) - so it
                    // is not ground a later parcel's median reads as graded either
                    if (gen->sampleSurface(map.originX + c.x, map.originZ + c.z).riverOrder <= 0) apply.push_back({key(c.x, c.z), c.target});
                    const int lx = map.originX + c.x - x0, lz = map.originZ + c.z - z0;
                    if (lx >= 0 && lz >= 0 && lx < w && lz < d) mk->terrace[static_cast<size_t>(lz) * w + lx] = c.target;
                }
                for (const auto& a : apply) terraced[a.first] = a.second;
            }
            if (mk->gradeDisagreements)
                LOG_WARN_FMT("WorldGenerator", "site " << site.id << ": " << mk->gradeDisagreements << " lots' terrace grades differ from the map's terrace_y");
        }
        for (const auto& wy : map.ways) {
            const int r = static_cast<int>(std::ceil(wy.width * 0.5f)) + kWayShoulder;
            for (size_t i = 0; i < wy.nodes.size(); ++i) {
                const Core::MapNode* a = map.node(wy.nodes[i]);
                const Core::MapNode* b = map.node(wy.nodes[std::min(i + 1, wy.nodes.size() - 1)]);
                if (!a || !b) continue;
                const int steps = std::max(std::abs(b->x - a->x), std::abs(b->z - a->z));
                for (int t = 0; t <= steps; ++t) {
                    const int cx = map.originX + a->x + (steps ? (b->x - a->x) * t / steps : 0);
                    const int cz = map.originZ + a->z + (steps ? (b->z - a->z) * t / steps : 0);
                    for (int dz = -r; dz <= r; ++dz) for (int dx = -r; dx <= r; ++dx) mark(cx + dx, cz + dz);
                }
            }
        }
    });
    return mk;
}

std::vector<glm::ivec2> WorldGenerator::siteTerraceChannelCells(int siteId) {
    if (!m_worldForge) return {};
    for (const auto& site : m_worldForge->sites())
        if (site.id == siteId) return bakedSite(this, m_siteFloraMasks, *m_worldForge, site)->terraceChannelCells;
    return {};
}

std::vector<glm::ivec3> WorldGenerator::siteTerraceTargets(int siteId, int* gradeDisagreements) {
    std::vector<glm::ivec3> out;
    if (gradeDisagreements) *gradeDisagreements = 0;
    if (!m_worldForge) return out;
    for (const auto& site : m_worldForge->sites()) {
        if (site.id != siteId) continue;
        const SiteFloraMasks::Mask* mk = bakedSite(this, m_siteFloraMasks, *m_worldForge, site);
        if (gradeDisagreements) *gradeDisagreements = mk->gradeDisagreements;
        for (size_t i = 0; i < mk->terrace.size(); ++i)
            if (mk->terrace[i] != INT_MIN) out.push_back({mk->x0 + static_cast<int>(i % mk->w), mk->terrace[i], mk->z0 + static_cast<int>(i / mk->w)});
    }
    return out;
}

static thread_local int t_noWayBench = 0;
int WorldGenerator::topCubeBeforeWaysAt(int wx, int wz) {
    ++t_noWayBench;
    const ColumnSample col = sampleColumn(wx, wz);
    --t_noWayBench;
    return col.surfaceY - ((col.creekBed || col.bedShelf) ? 1 : 0);
}
int WorldGenerator::wayBenchAt(int wx, int wz) { int y = 0; return siteWayAt(wx, wz, y) ? y : INT_MIN; }
bool WorldGenerator::wayGateOn() const { return m_worldForge && m_worldForge->params().siteWayGate; }

bool WorldGenerator::siteWayAt(int wx, int wz, int& benchY) {
    if (t_noWayBench > 0) return false;
    if (t_inSiteBake > 0 || !m_worldForge || !m_worldForge->params().siteWayGate) return false;
    if (BasinRimCorrector::inCorrection()) return false;   // as the terraces: water levels are read on the ground before the site's shaping
    static constexpr int kReach = 8;   // bakedSite's skirt
    for (const auto& site : m_worldForge->sites()) {
        const int x0 = site.pos.x - site.width / 2 - kReach, z0 = site.pos.y - site.depth / 2 - kReach;
        const int w = site.width + 2 * kReach + 1, d = site.depth + 2 * kReach + 1;
        if (wx < x0 || wz < z0 || wx >= x0 + w || wz >= z0 + d) continue;
        const SiteFloraMasks::Mask* mk = bakedSite(this, m_siteFloraMasks, *m_worldForge, site);
        if (mk->way.empty()) continue;
        const int t = mk->way[static_cast<size_t>(wz - mk->z0) * mk->w + (wx - mk->x0)];
        if (t != INT_MIN) { benchY = t; return true; }
    }
    return false;
}

bool WorldGenerator::siteTerraceAt(int wx, int wz, int& targetY) {
    if (m_testTerraceAt) {   // the test seam: the same bypass as the site table's
        if (t_inSiteBake > 0 || BasinRimCorrector::inCorrection()) return false;
        return m_testTerraceAt(wx, wz, targetY);
    }
    if (t_inSiteBake > 0 || !m_worldForge || !m_worldForge->params().siteGroundGate) return false;
    // the audit of M6-8 (pm_chain699.txt, findings 2 / 3): while the rim corrector works on this thread the ground is
    // the ground BEFORE the terraces - water levels never depend on who asked first, and a correction never waits
    // on a site's bake
    if (BasinRimCorrector::inCorrection()) return false;
    static constexpr int kReach = 8;   // bakedSite's skirt
    for (const auto& site : m_worldForge->sites()) {
        const int x0 = site.pos.x - site.width / 2 - kReach, z0 = site.pos.y - site.depth / 2 - kReach;
        const int w = site.width + 2 * kReach + 1, d = site.depth + 2 * kReach + 1;
        if (wx < x0 || wz < z0 || wx >= x0 + w || wz >= z0 + d) continue;
        const SiteFloraMasks::Mask* mk = bakedSite(this, m_siteFloraMasks, *m_worldForge, site);
        if (mk->terrace.empty()) continue;
        const int t = mk->terrace[static_cast<size_t>(wz - mk->z0) * mk->w + (wx - mk->x0)];
        if (t != INT_MIN) { targetY = t; return true; }
    }
    return false;
}

bool WorldGenerator::terraceKeepsWater(int targetY, const float levels[5]) {
    for (int i = 0; i < 5; ++i)
        if (levels[i] > HydrologyMap::NO_WATER + 1.0f && static_cast<float>(targetY) < levels[i]) return false;
    return true;
}

nlohmann::json WorldGenerator::siteMapJson(int siteId) {
    if (!m_worldForge) return nullptr;
    for (const auto& site : m_worldForge->sites())
        if (site.id == siteId) return bakedSite(this, m_siteFloraMasks, *m_worldForge, site)->mapJson;
    return nullptr;
}

bool WorldGenerator::siteFloraGated(int wx, int wz) {
    if (!m_worldForge || !m_worldForge->params().siteFloraGate) return false;
    static constexpr int kReach = 8;   // bakedSite's skirt
    for (const auto& site : m_worldForge->sites()) {
        const int x0 = site.pos.x - site.width / 2 - kReach, z0 = site.pos.y - site.depth / 2 - kReach;
        const int w = site.width + 2 * kReach + 1, d = site.depth + 2 * kReach + 1;
        if (wx < x0 || wz < z0 || wx >= x0 + w || wz >= z0 + d) continue;
        const SiteFloraMasks::Mask* mk = bakedSite(this, m_siteFloraMasks, *m_worldForge, site);
        if (!mk->cells.empty() && mk->cells[static_cast<size_t>(wz - mk->z0) * mk->w + (wx - mk->x0)]) return true;
    }
    return false;
}

bool WorldGenerator::floraSiteGated(int jx, int jz, const ColumnSample& col) {
    // Physical surface gate (P1): flora follows the surfaced material, not just the biome, so trees
    // don't grow on the seabed, bare-rock cliffs, or snow above the treeline. The lapse-rate override
    // stamps "Snow" (pure alpine snowpack) on ANY column above the treeline -- including the Snow
    // biome's own high ground -- and that blocks flora. The Snow biome's lower ground is "SnowGrass"
    // (snow-dusted soil), which is NOT gated, so boreal conifers still grow there. sampleColumn
    // already applied the override to col.surfaceMat. (docs/TerrainGenerationV2.md §P1)
    if (col.surfaceY < static_cast<int>(terrainParams.seaLevelY)) return true; // seabed / underwater (per-world sea level)
    if (col.surfaceMat == "Stone") return true;                                // cliff (slope override; no biome surfaces Stone)
    if (col.surfaceMat == "Snow") return true;                                 // alpine permanent-snow cap (above treeline)
    // P2: no trees in a carved river channel, nor on land that sits below a lake/sea surface (the
    // water runtime will flood it). Keeps flora off the water line. (docs/TerrainGenerationV2.md §P2)
    if (col.riverOrder > 0) return true;                                       // carved riverbed
    // WorldForge road gate (M1): no trunks on the road or its 2-column shoulder — the road
    // corridor stays clear by CONSTRUCTION (canopy overhang past the shoulder is fine).
    if (col.roadClass > 0) return true;
    if (siteFloraGated(jx, jz)) return true;   // M6-8a: a planned settlement's parcels and ways (recipe opt-in)
    if (m_worldForge) {
        const WorldForgePlan::RoadHit rh =
            m_worldForge->roadAt(static_cast<float>(jx), static_cast<float>(jz));
        if (rh.cls > 0 && rh.dist <= WorldForgePlan::roadHalfWidth(rh.cls) + 2.0f) return true;
    }
    if (m_corridors) {   // M4a: the macro-fidelity corridor stamp keeps its shoulder clear too
        int cls = 0;
        const float d = m_corridors->distanceToCorridorU(static_cast<float>(jx), static_cast<float>(jz), &cls);
        if (cls > 0 && d <= WorldForgePlan::roadHalfWidth(cls) + 2.0f) return true;
    }
    if (m_hydro) {
        const float wl = waterLevelAt(static_cast<float>(jx), static_cast<float>(jz));   // M2c: rim-corrected
        if (wl > HydrologyMap::NO_WATER * 0.5f && static_cast<float>(col.surfaceY) < wl) return true;  // under lake/sea
    }
    return false;
}

bool WorldGenerator::floraCellLayer(int cx, int cz, int layerIdx, FloraPlacement& out) {
    if (m_biomes.empty() || m_floraOff) return false;   // floraOff: a forge-v2 recipe that cannot load (§3.7, §3.8)
    // TreeSystemPlan phase 6: forge-v2 is the only flora generator -- a generator with no flora recipe applied
    // plants nothing (the pool-v1 template planner is deleted)
    if (!m_floraForgeV2) return false;
    return floraCellLayerForge(cx, cz, layerIdx, out);   // docs/TreeSystemPlan.md §3.5
}

std::vector<WorldGenerator::FloraPlacement>
WorldGenerator::planFlora(int colMinX, int colMinZ, int colMaxX, int colMaxZ, int edgeInset,
                          const std::function<bool(int, int)>& keepAt, uint64_t layerMask) {
    struct Scope { const std::function<bool(int, int)>*& slot; ~Scope() { slot = nullptr; } } scope{m_floraKeepAt};
    m_floraKeepAt = &keepAt;   // read by floraCellLayerForge on each cell's own jittered site (O65)
    return planFlora(colMinX, colMinZ, colMaxX, colMaxZ, edgeInset, layerMask);
}

std::vector<WorldGenerator::FloraPlacement>
WorldGenerator::planFlora(int colMinX, int colMinZ, int colMaxX, int colMaxZ, int edgeInset, uint64_t layerMask) {
    // forge-v2 cell candidates and the window's planned water, for this call only
    FloraPlanMemoScope floraMemo(colMinX + edgeInset, colMinZ + edgeInset, colMaxX - edgeInset, colMaxZ - edgeInset);
    std::vector<FloraPlacement> out;
    if (m_biomes.empty() || !isHeightBased()) return out;

    const int x0 = colMinX + edgeInset, x1 = colMaxX - edgeInset;
    const int z0 = colMinZ + edgeInset, z1 = colMaxZ - edgeInset;
    if (x1 < x0 || z1 < z0) return out;

    // Max flora layers across all biomes (layer 0 = flat fields; 1+ = extraFloraLayers).
    int maxLayers = 1;
    for (const auto& b : m_biomes)
        maxLayers = std::max(maxLayers, 1 + static_cast<int>(b.extraFloraLayers.size()));

    const bool aquaticLayer = m_floraForgeV2 && m_floraMap && m_floraMap->aquatic.spacing > 0;
    auto floordiv = [](int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); };
    for (int cz = floordiv(z0, kFloraGrid); cz <= floordiv(z1, kFloraGrid); ++cz) {
        for (int cx = floordiv(x0, kFloraGrid); cx <= floordiv(x1, kFloraGrid); ++cx) {
            for (int layer = 0; layer < maxLayers + (aquaticLayer ? 1 : 0); ++layer) {
                FloraPlacement p;
                const int L = layer < maxLayers ? layer : kAquaticLayer;   // §3.9: forge-v2's water plants, last
                if (!((layerMask >> (layer < maxLayers ? std::min(layer, 62) : kLayerMaskAquaticBit)) & 1ull)) continue;
                if (floraCellLayer(cx, cz, L, p) && p.worldX >= x0 && p.worldX <= x1 &&
                    p.worldZ >= z0 && p.worldZ <= z1)
                    out.push_back(std::move(p));
            }
        }
    }
    // §3.3 (phase 3.2): PLACED plants (records keyed by position) join the plan of the window that holds their stem
    appendPlacedFlora(x0, z0, x1, z1, layerMask, out);
    LOG_DEBUG_FMT("WorldGenerator", "planFlora: " << out.size() << " plants over ["
                  << x0 << ".." << x1 << "]x[" << z0 << ".." << z1 << "]");
    return out;
}

void WorldGenerator::appendPlacedFlora(int x0, int z0, int x1, int z1, uint64_t layerMask, std::vector<FloraPlacement>& out) {
    if (m_floraForgeV2 && m_floraRecords)
        for (const auto* r : m_floraRecords->query(x0, z0, x1, z1)) {
            if (!r->placed || !((layerMask >> std::min(std::max(r->layer, 0), 62)) & 1ull)) continue;
            FloraPlacement p;
            p.templateName = r->species;
            p.worldX = r->worldX;
            p.worldZ = r->worldZ;
            p.surfaceY = sampleColumn(r->worldX, r->worldZ).surfaceY;
            p.forge = true;
            p.species = r->species;
            p.leafMat = r->leafMat;
            p.cellSeed = r->seed;
            p.age0 = float(r->age0);
            p.cellX = r->worldX;
            p.cellZ = r->worldZ;
            p.layer = r->layer;
            p.placed = true;
            out.push_back(std::move(p));
        }
}

bool WorldGenerator::faunaCell(int cx, int cz, FaunaPlacement& out) {
    if (m_biomes.empty()) return false;
    auto hashu = [](int a, int b, uint32_t salt) -> uint32_t {
        uint32_t h = static_cast<uint32_t>(a) * 374761393u + static_cast<uint32_t>(b) * 668265263u
                   + salt * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u; h ^= h >> 16; return h;
    };
    auto h01 = [&](int a, int b, uint32_t s) { return (hashu(a, b, s) & 0xFFFFFFu) / static_cast<float>(0x1000000); };

    // Fauna-specific salt so herd anchors are statistically INDEPENDENT of flora placement
    // (an animal isn't forced onto or away from a tree cell).
    const uint32_t fsalt = 0x5EED1234u;

    // Jittered site within the cell (shared kFloraGrid) so herds aren't on a visible lattice.
    const int jx = cx * kFloraGrid + static_cast<int>(hashu(cx, cz, seed ^ (0xA1u ^ fsalt)) % kFloraGrid);
    const int jz = cz * kFloraGrid + static_cast<int>(hashu(cx, cz, seed ^ (0xB2u ^ fsalt)) % kFloraGrid);

    ColumnSample col = sampleColumn(jx, jz);
    const Biome& biome = m_biomes[col.biomeIndex];
    if (biome.fauna.empty() || biome.faunaDensity <= 0.0f) return false;

    // Same physical surface gates as flora: no seabed, cliff, alpine snow, riverbed, or land
    // under a lake/sea surface (animals shouldn't spawn on water or bare rock).
    if (col.surfaceY < static_cast<int>(terrainParams.seaLevelY)) return false;  // per-world sea level
    if (col.surfaceMat == "Stone" || col.surfaceMat == "Snow") return false;
    if (col.riverOrder > 0) return false;
    if (col.roadClass > 0) return false;   // WorldForge road (M1): herds don't anchor on the road
    if (m_hydro) {
        const float wl = waterLevelAt(static_cast<float>(jx), static_cast<float>(jz));   // M2c
        if (wl > HydrologyMap::NO_WATER * 0.5f && static_cast<float>(col.surfaceY) < wl) return false;
    }

    // Local-maximum (Poisson-disk) test over the biome's faunaSpacing radius — order-independent.
    const int spacing = std::max(2, biome.faunaSpacing);
    const int R = (spacing + kFloraGrid - 1) / kFloraGrid;
    const uint32_t psalt = (seed ^ 0x9E3779B9u) ^ fsalt;
    const uint32_t p = hashu(cx, cz, psalt);
    for (int nz = cz - R; nz <= cz + R; ++nz)
        for (int nx = cx - R; nx <= cx + R; ++nx) {
            if (nx == cx && nz == cz) continue;
            const uint32_t q = hashu(nx, nz, psalt);
            if (q > p || (q == p && (nz < cz || (nz == cz && nx < cx)))) return false;  // neighbor wins
        }

    // Density thinning of the spacing-separated winners.
    if (h01(jx, jz, seed ^ (0xC3u ^ fsalt)) >= biome.faunaDensity) return false;

    // Weighted animal pick.
    int total = 0;
    for (const auto& f : biome.fauna) total += f.second;
    int pick = static_cast<int>(h01(jx, jz, seed ^ (0xD4u ^ fsalt)) * total);
    const std::string* chosen = &biome.fauna.front().first;
    for (const auto& f : biome.fauna) { pick -= f.second; if (pick < 0) { chosen = &f.first; break; } }

    out = FaunaPlacement{*chosen, jx, col.surfaceY, jz};
    return true;
}

std::vector<WorldGenerator::FaunaPlacement>
WorldGenerator::planFauna(int colMinX, int colMinZ, int colMaxX, int colMaxZ, int edgeInset) {
    std::vector<FaunaPlacement> out;
    if (m_biomes.empty() || !isHeightBased()) return out;

    const int x0 = colMinX + edgeInset, x1 = colMaxX - edgeInset;
    const int z0 = colMinZ + edgeInset, z1 = colMaxZ - edgeInset;
    if (x1 < x0 || z1 < z0) return out;

    auto floordiv = [](int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); };
    for (int cz = floordiv(z0, kFloraGrid); cz <= floordiv(z1, kFloraGrid); ++cz) {
        for (int cx = floordiv(x0, kFloraGrid); cx <= floordiv(x1, kFloraGrid); ++cx) {
            FaunaPlacement p;
            if (faunaCell(cx, cz, p) && p.worldX >= x0 && p.worldX <= x1 &&
                p.worldZ >= z0 && p.worldZ <= z1)
                out.push_back(std::move(p));
        }
    }
    LOG_DEBUG_FMT("WorldGenerator", "planFauna: " << out.size() << " herds over ["
                  << x0 << ".." << x1 << "]x[" << z0 << ".." << z1 << "]");
    return out;
}

void WorldGenerator::initDefaultBiomes() {
    // Positional aggregate init — field order MUST match the Biome struct:
    // name, surface, subsurface, deep, tempMin, tempMax, moistMin, moistMax, contMin, contMax,
    // heightScale, heightOffset, surfaceAlt, surfaceAltChance. Selection is nearest climate-cell
    // CENTRE (temp+moisture+continentalness); height params blend smoothly across biomes. These
    // defaults use the full continentalness range (0..1) so they're chosen on temp+moisture alone.
    m_biomes = {
        {"Snow",    "SnowGrass",  "Stone",     "Stone", 0.0f, 0.3f, 0.0f, 1.0f,  0.0f, 1.0f, 1.3f,  6.0f, "",      0.0f},
        {"Desert",  "Sand",       "Sandstone", "Stone", 0.6f, 1.0f, 0.0f, 0.35f, 0.0f, 1.0f, 0.5f, -2.0f, "",      0.0f},
        {"Savanna", "GrassSavanna","Dirt",     "Stone", 0.7f, 1.0f, 0.35f, 0.6f, 0.0f, 1.0f, 0.7f,  0.0f, "Dirt",  0.3f},
        {"Forest",  "GrassForest","Dirt",      "Stone", 0.3f, 0.7f, 0.6f, 1.0f,  0.0f, 1.0f, 1.0f,  1.0f, "Dirt",  0.6f},
        {"Plains",  "Grass",      "Dirt",      "Stone", 0.0f, 1.0f, 0.0f, 1.0f,  0.0f, 1.0f, 0.6f,  0.0f, "",      0.0f},
    };
}

WorldRecipe WorldGenerator::makeRecipe() const {
    WorldRecipe r;
    r.seed = seed;
    r.climateFrequency = terrainParams.climateFrequency;
    r.seaLevelY = terrainParams.seaLevelY;
    for (const auto& b : m_biomes) {
        WorldRecipe::BiomeTune bt;
        bt.name = b.name;
        bt.heightScale = b.heightScale;
        bt.floraDensity = b.floraDensity;
        bt.floraSpacing = b.floraSpacing;
        bt.floraAgeMin = b.floraAgeMin; bt.floraAgeMax = b.floraAgeMax;
        for (const auto& f : b.flora) bt.flora.push_back({f.first, f.second});
        for (const auto& L : b.extraFloraLayers) {
            WorldRecipe::FloraLayerTune lt;
            lt.density = L.density; lt.spacing = L.spacing;
            lt.ageMin = L.ageMin; lt.ageMax = L.ageMax;
            for (const auto& f : L.items) lt.items.push_back({f.first, f.second});
            bt.extraLayers.push_back(std::move(lt));
        }
        r.biomes.push_back(std::move(bt));
    }
    // Snapshot the continental height spline so the world round-trips its terrain shape.
    for (const auto& p : m_continentalHeightSpline.points())
        r.heightSpline.push_back({p.x, p.y});
    r.worldforge = m_worldForgeParams;
    r.creekCarve = true;   // 25.22: new worlds carve creek beds to 1/3 m
    r.carveDrainsBasins = true;   // 51.12: new worlds' carved channels drain the basins they cross
    r.bakeFloodsTerrain = true;   // 51.13 step 2: new worlds' lakes flood the cell minima and the shore guarantee holds them
    r.bakeMinStride = m_bakeMinStride;
    r.levelRivers = true;   // 51.14: new worlds' rivers hold level water
    r.fallingRiverStage = true;   // 58.5: new worlds' rivers fall downstream
    makeFloraRecipe(r);           // docs/TreeSystemPlan.md §3.8: new worlds pin forge-v2 + snapshot the species table
    return r;
}

float WorldGenerator::carvedRiverSurfaceInCell(int cell) {
    if (!m_flow) return HydrologyMap::NO_WATER;
    const int cx = cell % m_flow->cellsX(), cz = cell / m_flow->cellsX();
    const int x0 = static_cast<int>(std::floor(m_flow->originX() + cx * m_flow->cellSize()));
    const int z0 = static_cast<int>(std::floor(m_flow->originZ() + cz * m_flow->cellSize()));
    const int side = static_cast<int>(m_flow->cellSize());
    float best = HydrologyMap::NO_WATER;
    for (int z = z0; z < z0 + side; ++z)
        for (int x = x0; x < x0 + side; ++x) {
            // Cheap filter first (the carve's own query), then the column as generated: the span waterSpansForBlock gives it.
            const glm::vec2 m = meanderedChannelPos(static_cast<float>(x), static_cast<float>(z));
            const FlowField::ChannelHit ch = m_flow->channelAt(m.x, m.y);
            if (!ch.hit || ch.order < 3) continue;
            const ColumnSample cs = sampleColumn(x, z);
            if (cs.riverOrder < 3) continue;
            float top = static_cast<float>(cs.surfaceY + 1) + cs.channelDepth;
            if (m_levelRivers && cs.riverStage > -1e29f) top = cs.riverStage;   // 51.14: the river stands at its stage
            if (best <= HydrologyMap::NO_WATER * 0.5f || top < best) best = top;
        }
    return best;
}

bool WorldGenerator::inCreekBand(int wx, int wz) const {
    if (!m_flow) return false;
    const glm::vec2 m = meanderedChannelPos(static_cast<float>(wx), static_cast<float>(wz));
    const FlowField::ChannelHit ch = m_flow->channelAt(m.x, m.y);
    return ch.hit && !ch.carved && ch.depth >= 1e-4f;
}

int WorldGenerator::creekLayers(const ColumnSample& c) {
    const float frac = c.bedHeight - static_cast<float>(c.surfaceY);
    return std::clamp(static_cast<int>(std::floor(3.0f * frac + 1e-5f)), 0, 2);
}

float WorldGenerator::drawnTop(const ColumnSample& c) const {
    if (c.creekBed && m_creekCarve) return static_cast<float>(c.surfaceY) + creekLayers(c) / 3.0f;
    if (c.creekBed) return static_cast<float>(c.surfaceY) + 2.0f / 3.0f;
    return static_cast<float>(c.surfaceY + 1);
}

// ---------------------------------------------------------------------------
// M1 World Sheet (v2 recipes). The macro sheet and the meso pager are memoized process-wide by the
// SHEET key: seed, type, climate frequency, height spline, sheet params; NOT the worldforge params,
// which the sheet never reads (plan resolution 6), so the twice-per-load applyRecipe and every
// generator copy share one bake and one LRU.
// ---------------------------------------------------------------------------
namespace {
struct SheetBakeKey {
    int genType;
    uint32_t seed;
    float climateFreq;
    std::vector<Spline::Point> spline;
    SheetParams sheet;
    bool operator==(const SheetBakeKey& o) const {
        if (genType != o.genType || seed != o.seed || climateFreq != o.climateFreq || !(sheet == o.sheet)) return false;
        if (spline.size() != o.spline.size()) return false;
        for (size_t i = 0; i < spline.size(); ++i)
            if (spline[i].x != o.spline[i].x || spline[i].y != o.spline[i].y) return false;
        return true;
    }
};
struct SheetBakeEntry {
    std::shared_ptr<const MacroSheet> macro;
    std::shared_ptr<MesoPager> pager;
};
std::mutex g_sheetCacheMutex;
std::vector<std::pair<SheetBakeKey, SheetBakeEntry>> g_sheetCache;

uint64_t sheetHashOf(const SheetBakeKey& k) {
    // FNV-1a over the key's text form: a cache identity, not a cryptographic one.
    std::string txt = std::to_string(k.genType) + "|" + std::to_string(k.seed) + "|" + std::to_string(k.climateFreq) +
                      "|" + std::to_string(k.sheet.macroCellU) + "|" + std::to_string(k.sheet.continentCells) +
                      "|" + std::to_string(k.sheet.mesoCellU) + "|" + std::to_string(k.sheet.mesoTileCells) +
                      "|" + std::to_string(k.sheet.mesoSteps) + "|" + std::to_string(k.sheet.diffusion) +
                      "|" + std::to_string(k.sheet.talusSlope) + "|" + std::to_string(k.sheet.thermalRate) +
                      "|" + std::to_string(k.sheet.erosionSteps) + "|" + std::to_string(k.sheet.erosionDt) +
                      "|" + std::to_string(k.sheet.erosionK) + "|" + std::to_string(k.sheet.erosionM) +
                      "|" + std::to_string(k.sheet.erosionUpliftMax);
    for (const auto& p : k.spline) txt += "|" + std::to_string(p.x) + "," + std::to_string(p.y);
    for (const auto& b : k.sheet.upliftMask)
        txt += "|U" + std::to_string(b.x) + "," + std::to_string(b.z) + "," + std::to_string(b.radiusU) + "," + std::to_string(b.deltaU);
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : txt) { h ^= c; h *= 1099511628211ull; }
    return h;
}
}  // namespace

void WorldGenerator::rebuildSheet() {
    m_macroSheet.reset();
    m_mesoPager.reset();
    if (!m_sheetMode || !isHeightBased() || m_mapSource) return;
    const SheetBakeKey key{static_cast<int>(generationType), seed, terrainParams.climateFrequency,
                           m_continentalHeightSpline.points(), m_sheetParams};
    {
        std::lock_guard<std::mutex> lock(g_sheetCacheMutex);
        for (const auto& e : g_sheetCache)
            if (e.first == key) { m_macroSheet = e.second.macro; m_mesoPager = e.second.pager; return; }
    }
    // MACRO bake: continentalness + base elevation at every macro cell centre (the same noise the
    // v1 coarse source evaluates, at 512 u instead of 32 u; bicubic instead of bilinear).
    const uint32_t s = seed;
    const GenerationType gt = generationType;
    const float cf = terrainParams.climateFrequency;
    const float contF = cf * 0.075f;   // continents >> biomes (see rebuildCoarseModel)
    const Spline hspline = m_continentalHeightSpline;
    auto macro = std::make_shared<MacroSheet>(m_sheetParams.continentCells, m_sheetParams.macroCellU, sheetHashOf(key));
    auto to01 = [](float n) { return n < -1.0f ? 0.0f : (n > 1.0f ? 1.0f : (n + 1.0f) * 0.5f); };
    for (int j = 0; j < macro->cells(); ++j) {
        for (int i = 0; i < macro->cells(); ++i) {
            const float cx = macro->originU() + (static_cast<float>(i) + 0.5f) * macro->cellU();
            const float cz = macro->originU() + (static_cast<float>(j) + 0.5f) * macro->cellU();
            MacroCell& c = macro->cell(i, j);
            c.continentalness = expandContrast(to01(tnFbm(cx * contF, 300.0f, cz * contF, 2, 0.5f, 2.0f, s)));
            c.baseHeight = hspline.eval(c.continentalness);
            // Painted uplift (M2 prerequisite): Gaussian bumps/basins on the base before erosion.
            for (const auto& b : m_sheetParams.upliftMask) {
                const float dx = cx - b.x, dz = cz - b.z;
                c.baseHeight += b.deltaU * std::exp(-(dx * dx + dz * dz) / (2.0f * b.radiusU * b.radiusU));
            }
        }
    }
    // M1c: stream-power erosion on the macro grid (core/MacroErosion.h). The uplift field is the
    // normalised base elevation above sea (the spline says where the continent rises); the eroded
    // heights replace baseHeight. At erosionSteps = 0 the pass still runs the ROUTING (flood +
    // receivers + areas) so the sheet always carries the macro drainage M2's tiles build on (D15).
    {
        const int nc = macro->cells();
        std::vector<float> hgt(static_cast<size_t>(nc) * nc), up(hgt.size());
        float maxAbove = 0.0f;
        for (int j = 0; j < nc; ++j)
            for (int i = 0; i < nc; ++i) {
                const float b = macro->cell(i, j).baseHeight;
                hgt[static_cast<size_t>(j) * nc + i] = b;
                maxAbove = std::max(maxAbove, b - terrainParams.seaLevelY);
            }
        for (size_t i = 0; i < hgt.size(); ++i)
            up[i] = maxAbove > 0.0f ? std::max(0.0f, hgt[i] - terrainParams.seaLevelY) / maxAbove : 0.0f;
        MacroErosionParams ep;
        ep.steps = m_sheetParams.erosionSteps;
        ep.dt = m_sheetParams.erosionDt;
        ep.k = m_sheetParams.erosionK;
        ep.m = m_sheetParams.erosionM;
        ep.upliftMax = m_sheetParams.erosionUpliftMax;
        ep.maxSlope = m_sheetParams.erosionMaxSlope;
        ep.cellU = m_sheetParams.macroCellU;
        ep.seaLevel = terrainParams.seaLevelY;
        const MacroErosionResult er = runMacroErosion(hgt, nc, nc, up, ep);
        // The macro drainage rides on the sheet (D15): receivers, areas and the filled surface of
        // the final routing, in macro cell units (receiver = row-major index, self = base level).
        for (int j = 0; j < nc; ++j)
            for (int i = 0; i < nc; ++i) {
                const size_t idx = static_cast<size_t>(j) * nc + i;
                MacroCell& c = macro->cell(i, j);
                c.receiver = er.receiver[idx];
                c.drainageArea = er.drainageArea[idx];
                c.filled = er.filled[idx];
            }
        if (ep.steps == 0) {
            // routing only: heights untouched, nothing to remap or log beyond the structure
        } else {
        // Vertical budget (plan §10 F4e, DESIGN choice a): Cordonnier's configuration builds ~2000 m
        // ranges (hmax = 2.244 u/k in metres) and the engine's spline range is the "how tall" knob,
        // so the eroded relief is remapped monotonically into the spline's own [sea, max] range:
        // the drainage and ridge pattern come from the receivers, not the absolute height.
        float erodedMax = 0.0f;
        for (float v : er.height) erodedMax = std::max(erodedMax, v - terrainParams.seaLevelY);
        const float scale = (erodedMax > 0.0f && maxAbove > 0.0f) ? maxAbove / erodedMax : 1.0f;
        for (int j = 0; j < nc; ++j)
            for (int i = 0; i < nc; ++i) {
                const float v = er.height[static_cast<size_t>(j) * nc + i];
                macro->cell(i, j).baseHeight = v > terrainParams.seaLevelY
                    ? terrainParams.seaLevelY + (v - terrainParams.seaLevelY) * scale : v;
            }
        LOG_INFO_FMT("WorldGenerator", "[WORLD_SHEET] macro erosion " << ep.steps << " steps x " << ep.dt
                     << " yr: mean height " << er.meanHeightBefore << " -> " << er.meanHeightAfter
                     << ", base-level cells " << er.baseLevelCells << ", eroded max above sea " << erodedMax
                     << " u remapped x" << scale << " into the spline range (" << maxAbove << " u)");
        }
    }
    // MESO baker: h0 = macro base (bicubic) + the BROAD ridged band at the cell centre; raw climate
    // planes from the same fbm the v1 column evaluates (contrast expansion stays per column).
    std::shared_ptr<const MacroSheet> macroC = macro;
    auto baker = std::make_shared<MesoBaker>(
        s, m_sheetParams,
        [macroC](float x, float z) { return macroC->sampleAt(x, z).baseHeight; },
        [macroC, s, gt](float x, float z) {
            return broadReliefAt(gt, s, static_cast<int>(std::floor(x)), static_cast<int>(std::floor(z)),
                                 macroC->sampleAt(x, z).continentalness);
        },
        [s, cf](float x, float z, float& t, float& m) {
            t = tnFbm(x * cf, 100.0f, z * cf, 4, 0.5f, 2.0f, s);
            m = tnFbm(x * cf, 200.0f, z * cf, 4, 0.5f, 2.0f, s);
        });
    auto pager = std::make_shared<MesoPager>(baker, static_cast<size_t>(m_sheetParams.pagerTiles));
    LOG_INFO_FMT("WorldGenerator", "[WORLD_SHEET] macro " << macro->cells() << "x" << macro->cells() << " @ "
                 << macro->cellU() << " u baked (hash " << macro->hash() << "); meso tiles "
                 << m_sheetParams.mesoTileCells << " @ " << m_sheetParams.mesoCellU << " u, apron "
                 << m_sheetParams.apronCells() << ", LRU " << m_sheetParams.pagerTiles);
    std::lock_guard<std::mutex> lock(g_sheetCacheMutex);
    g_sheetCache.push_back({key, {macroC, pager}});
    m_macroSheet = macroC;
    m_mesoPager = pager;
}

std::function<float(float, float)> WorldGenerator::baseHeightFn() const {
    if (m_sheetMode && m_macroSheet && m_mesoPager) {
        return [pager = m_mesoPager, macro = m_macroSheet, s = seed, gt = generationType](float x, float z) -> float {
            return pager->heightAt(x, z) + fineReliefAt(gt, s, static_cast<int>(std::floor(x)),
                                                        static_cast<int>(std::floor(z)),
                                                        macro->sampleAt(x, z).continentalness);
        };
    }
    return [coarse = m_coarse, s = seed, gt = generationType](float x, float z) -> float {
        const CoarseSample cs = coarse->sample(x, z);
        return cs.baseHeight + reliefAt(gt, s, static_cast<int>(std::floor(x)),
                                        static_cast<int>(std::floor(z)), cs.continentalness);
    };
}

float WorldGenerator::naturalGroundAt(int wx, int wz) {
    // sampleColumn's phases 0-2 for a version-2 sheet, arithmetic for arithmetic (the pin test holds
    // them equal): the warped climate sample, the Gaussian biome height blend, the meso relief
    // clamped >= 0 plus the fine band, scaled and offset. No valley, coast, swale or carve.
    const bool sheet = m_sheetMode && m_macroSheet && m_mesoPager;
    if (!sheet) return baseHeightFn()(static_cast<float>(wx), static_cast<float>(wz));
    auto to01 = [](float n) { float v = (n + 1.0f) * 0.5f; return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    const float cf = terrainParams.climateFrequency;
    const float warpAmp = 16.0f;
    const float warpF = cf * 2.0f;
    const float swx = wx + perlinNoise3D(wx * warpF, 500.0f, wz * warpF, 2, 0.5f, 2.0f) * warpAmp;
    const float swz = wz + perlinNoise3D(wx * warpF, 600.0f, wz * warpF, 2, 0.5f, 2.0f) * warpAmp;
    float tRaw = 0.0f, mRaw = 0.0f;
    m_mesoPager->climateAt(swx, swz, tRaw, mRaw);
    const float temperature = expandContrast(to01(tRaw));
    const float moisture    = expandContrast(to01(mRaw));
    const MacroCell mc = m_macroSheet->sampleAt(static_cast<float>(wx), static_cast<float>(wz));
    const float baseHeight = mc.baseHeight, continentalness = mc.continentalness;
    float totalW = 0.0f, blendScale = 0.0f, blendOffset = 0.0f;
    constexpr float kSigma2 = 2.0f * 0.15f * 0.15f;
    for (size_t i = 0; i < m_biomes.size(); ++i) {
        const Biome& b = m_biomes[i];
        float ct = (b.tempMin + b.tempMax) * 0.5f;
        float cm = (b.moistMin + b.moistMax) * 0.5f;
        float cc = (b.contMin + b.contMax) * 0.5f;
        float dt = temperature - ct, dm = moisture - cm, dc = continentalness - cc;
        float w = std::exp(-(dt * dt + dm * dm + dc * dc) / kSigma2);
        totalW += w;
        blendScale  += w * b.heightScale;
        blendOffset += w * b.heightOffset;
    }
    if (totalW > 0.0f) { blendScale /= totalW; blendOffset /= totalW; }
    else { blendScale = 1.0f; blendOffset = 0.0f; }
    const float relief = std::max(0.0f, m_mesoPager->heightAt(static_cast<float>(wx), static_cast<float>(wz)) - baseHeight)
                       + fineReliefAt(generationType, seed, wx, wz, continentalness);
    float ground = baseHeight + relief * blendScale + blendOffset;
    // M2e-2 coast shaping, the sampler's rule (sampleColumn): the beach face cut AND filled to the
    // profile, the backshore ramp and the seabed cut only, a column past the repose slope keeps its
    // cliff. The ramp cuts a coastal mountain down to sea + berm + 0.1 x the shore distance.
    if (kCoastShapingEnabled && m_coast && m_coast->hasOcean()) {
        const float sd = m_coast->signedDistAt(static_cast<float>(wx), static_cast<float>(wz));
        const float sea = terrainParams.seaLevelY;
        if (sd > -kNearshoreWidth && sd < 1e29f) {
            float profile;
            if (sd >= 0.0f) {
                profile = (sd <= kBeachFaceWidth) ? sea + sd * kBeachFaceSlope
                                                  : sea + kBermHeight + (sd - kBeachFaceWidth) * kBackshoreRise;
            } else {
                profile = sea - kDeanA * std::pow(-sd, 2.0f / 3.0f);
            }
            const bool onFace = sd >= 0.0f && sd <= kBeachFaceWidth;
            if (ground > profile) {
                const auto gr = m_mesoPager->gradientAt(static_cast<float>(wx), static_cast<float>(wz));
                const float localSlope = std::sqrt(gr.first * gr.first + gr.second * gr.second);
                if (!(localSlope > kRockSlope && sd >= 0.0f)) ground = profile;
            } else if (onFace) {
                ground = profile;
            }
        }
    }
    return ground;
}

void WorldGenerator::applyRecipe(const WorldRecipe& recipe) {
    // The DB recipe OWNS the seed (docs/WorldModel.md: the DB is the source of truth once a
    // world exists) — without this, editing game.json's seed silently re-seeded an existing
    // world and drifted anything keyed on the seed (the WorldForge plan, flora, terrain).
    // Seed 0 means "unowned" (synthesized defaults and pre-fix recipes): keep the ctor seed.
    // Pinned by WorldForgeRecipeTest.RecipeSeedAuthority (shown red first).
    if (recipe.seed != 0) seed = recipe.seed;
    m_worldForgeParams = recipe.worldforge;
    m_creekCarve = recipe.creekCarve;   // 25.22
    m_runoffMmPerYear = recipe.runoffMmPerYear;   // M2e
    m_sheetMode = recipe.version >= 2;                    // M1 (D10): only version-2 recipes get the sheet
    m_sheetParams = SheetParams::clamped(recipe.sheet);
    m_carveDrainsBasins = recipe.carveDrainsBasins;   // 51.12: a bake input - the rebuild below re-bakes with it
    m_bakeFloodsTerrain = recipe.bakeFloodsTerrain;   // 51.13: likewise
    m_levelRivers = recipe.levelRivers;   // 51.14: terrain and a bake input - the rebuild below re-bakes with it
    m_fallingRiverStage = recipe.fallingRiverStage;   // 58.5: likewise
    // 51.13: clamped here - 0 would never advance the sampling loop, and above one cell (128 m) the "minimum" is the corner
    // sample alone, step 1's failure (it moved the walls).
    m_bakeMinStride = std::clamp(recipe.bakeMinStride, 1, 128);
    terrainParams.climateFrequency = recipe.climateFrequency;
    terrainParams.seaLevelY = recipe.seaLevelY;   // rebake below re-floods against this outlet
    // Override per-biome tuning by name; biome category fields (materials, climate) untouched.
    for (const auto& bt : recipe.biomes) {
        for (auto& b : m_biomes) {
            if (b.name != bt.name) continue;
            b.heightScale = bt.heightScale;
            b.floraDensity = bt.floraDensity;
            b.floraSpacing = bt.floraSpacing;
            if (bt.floraAgeMin >= 0.0f) { b.floraAgeMin = bt.floraAgeMin; b.floraAgeMax = bt.floraAgeMax; }
            if (!bt.flora.empty()) {
                b.flora.clear();
                for (const auto& f : bt.flora) b.flora.emplace_back(f.templateName, f.weight);
            }
            // Mirror layer 0's guard above: an ITEM-LESS recipe keeps the biomes.json bands.
            // The clear() used to be unconditional, and every recipe persisted before a biome
            // gained its floraLayers carries an empty list — so loading any pre-existing world
            // silently stripped the undergrowth/giant bands (world-look C2, pinned by
            // FloraLayersTest.RecipeWithoutLayersKeepsTheBiomesJsonLayers).
            if (!bt.extraLayers.empty()) {
                b.extraFloraLayers.clear();
                for (const auto& lt : bt.extraLayers) {
                    FloraLayer L;
                    L.density = lt.density; L.spacing = lt.spacing;
                    L.ageMin = lt.ageMin; L.ageMax = lt.ageMax;
                    for (const auto& f : lt.items) L.items.emplace_back(f.templateName, f.weight);
                    if (!L.items.empty()) b.extraFloraLayers.push_back(std::move(L));
                }
            }
            break;
        }
    }
    applyFloraRecipe(recipe);   // docs/TreeSystemPlan.md §3.8: the flora generator pin + species snapshot
    // A recipe may reshape the continentalness → base-elevation spline (coastline/plateau profile).
    // Empty → keep the current (default) spline so existing worlds are unaffected.
    if (!recipe.heightSpline.empty()) {
        std::vector<Spline::Point> pts;
        pts.reserve(recipe.heightSpline.size());
        for (const auto& p : recipe.heightSpline) pts.push_back({p.x, p.y});
        m_continentalHeightSpline = Spline(std::move(pts));
    }
    // climateFrequency and/or the height spline changed → the coarse model's inputs changed. Rebuild
    // it now so the worker snapshot (taken after applyRecipe) copies an up-to-date Layer 0.
    rebuildCoarseModel();
    LOG_INFO_FMT("WorldGenerator", "Applied world recipe (climateFreq=" << recipe.climateFrequency
                 << ", " << recipe.biomes.size() << " biome tunings)");
}

bool WorldGenerator::loadBiomes(const std::string& path) {
    {   // forge-v2 reads tree_growth.json + flora_species_map.json from beside biomes.json (tests run from build/tests)
        const std::filesystem::path dir = std::filesystem::path(path).parent_path();
        if (std::filesystem::exists(dir / "tree_growth.json")) m_floraResourceDir = dir.string();
    }
    std::ifstream file(path);
    if (!file.is_open()) return false;
    json root;
    try {
        file >> root;
    } catch (const std::exception& e) {
        LOG_WARN_FMT("WorldGenerator", "biomes.json parse error in " << path << ": " << e.what() << " (keeping defaults)");
        return false;
    }
    if (!root.contains("biomes") || !root["biomes"].is_array()) return false;

    std::vector<Biome> loaded;
    for (const auto& b : root["biomes"]) {
        Biome biome;
        biome.name = b.value("name", "Biome");
        biome.surfaceMaterial = b.value("surface", "Grass");
        biome.subsurfaceMaterial = b.value("subsurface", "Dirt");
        biome.deepMaterial = b.value("deep", "Stone");
        if (b.contains("temp") && b["temp"].is_array() && b["temp"].size() == 2) {
            biome.tempMin = b["temp"][0].get<float>();
            biome.tempMax = b["temp"][1].get<float>();
        }
        if (b.contains("moisture") && b["moisture"].is_array() && b["moisture"].size() == 2) {
            biome.moistMin = b["moisture"][0].get<float>();
            biome.moistMax = b["moisture"][1].get<float>();
        }
        if (b.contains("continentalness") && b["continentalness"].is_array() && b["continentalness"].size() == 2) {
            biome.contMin = b["continentalness"][0].get<float>();
            biome.contMax = b["continentalness"][1].get<float>();
        }
        biome.heightScale = b.value("heightScale", 1.0f);
        biome.heightOffset = b.value("heightOffset", 0.0f);
        biome.surfaceAlt = b.value("surfaceAlt", "");
        biome.surfaceAltChance = b.value("surfaceAltChance", 0.0f);
        if (b.contains("flora") && b["flora"].is_object()) {
            const auto& f = b["flora"];
            biome.floraDensity = f.value("density", 0.0f);
            biome.floraSpacing = f.value("spacing", 6);
            if (f.contains("items") && f["items"].is_array()) {
                for (const auto& it : f["items"]) {
                    std::string tmpl = it.value("template", "");
                    int weight = it.value("weight", 1);
                    if (!tmpl.empty() && weight > 0) biome.flora.emplace_back(std::move(tmpl), weight);
                }
            }
            WorldRecipe::standAgePair(f, biome.floraAgeMin, biome.floraAgeMax);   // forge-v2 (§3.5); malformed: ignored
        }
        // Optional additional flora bands, each with its own spacing/density (sparse giants over a
        // dense understory). Backward-compatible: absent = single-layer biome.
        if (b.contains("floraLayers") && b["floraLayers"].is_array()) {
            for (const auto& lj : b["floraLayers"]) {
                FloraLayer L;
                L.density = lj.value("density", 0.0f);
                L.spacing = lj.value("spacing", 6);
                if (lj.contains("items") && lj["items"].is_array())
                    for (const auto& it : lj["items"]) {
                        std::string tmpl = it.value("template", "");
                        int weight = it.value("weight", 1);
                        if (!tmpl.empty() && weight > 0) L.items.emplace_back(std::move(tmpl), weight);
                    }
                WorldRecipe::standAgePair(lj, L.ageMin, L.ageMax);
                if (!L.items.empty()) biome.extraFloraLayers.push_back(std::move(L));
            }
        }
        // Optional fauna pool: wandering animals scattered by the runtime FaunaSpawner. Mirrors
        // the flora block but sparser; "items" carry an animFile instead of a template.
        if (b.contains("fauna") && b["fauna"].is_object()) {
            const auto& fa = b["fauna"];
            biome.faunaDensity = fa.value("density", 0.0f);
            biome.faunaSpacing = fa.value("spacing", 48);
            if (fa.contains("items") && fa["items"].is_array()) {
                for (const auto& it : fa["items"]) {
                    std::string anim = it.value("animFile", "");
                    int weight = it.value("weight", 1);
                    if (!anim.empty() && weight > 0) biome.fauna.emplace_back(std::move(anim), weight);
                }
            }
        }
        loaded.push_back(std::move(biome));
    }
    if (loaded.empty()) return false;
    m_biomes = std::move(loaded);
    clearColumnCache();  // cached samples carry biomeIndex into this table
    LOG_INFO_FMT("WorldGenerator", "Loaded " << m_biomes.size() << " biomes from " << path);
    return true;
}

bool WorldGenerator::generateRandom(const glm::ivec3& chunkCoord, const glm::ivec3& localPos) {
    // Use chunk coordinate and local position to create deterministic randomness
    std::mt19937 gen(seed + hash(chunkCoord.x, chunkCoord.y, chunkCoord.z) + hash(localPos.x, localPos.y, localPos.z));
    std::uniform_real_distribution<float> dist(0.0f, 1.0f);
    
    // 70% chance of having a cube
    if (dist(gen) > 0.3f) {
        return true;
    }
    return false;
}

bool WorldGenerator::generatePerlin(const glm::ivec3& chunkCoord, const glm::ivec3& localPos) {
    // Convert to world coordinates
    glm::vec3 worldPos = glm::vec3(chunkCoord * 32 + localPos);
    
    // Generate height map using Perlin noise
    float height = perlinNoise3D(worldPos.x * terrainParams.frequency, 
                                 0.0f, 
                                 worldPos.z * terrainParams.frequency,
                                 terrainParams.octaves,
                                 terrainParams.persistence,
                                 terrainParams.lacunarity) * terrainParams.heightScale;
    
    // Add some base level
    height += 16.0f;
    
    // Create cube if current position is below height
    if (worldPos.y <= height) {
        return true;
    }
    
    return false;
}

bool WorldGenerator::generateFlat(const glm::ivec3& chunkCoord, const glm::ivec3& localPos) {
    glm::vec3 worldPos = glm::vec3(chunkCoord * 32 + localPos);
    
    // Flat world at Y=16
    if (worldPos.y <= 16.0f) {
        return true;
    }
    
    return false;
}

bool WorldGenerator::generateMountains(const glm::ivec3& chunkCoord, const glm::ivec3& localPos) {
    glm::vec3 worldPos = glm::vec3(chunkCoord * 32 + localPos);
    
    // Use multiple noise octaves for mountainous terrain
    float height = perlinNoise3D(worldPos.x * 0.01f, 0.0f, worldPos.z * 0.01f, 6, 0.7f, 2.0f) * 40.0f;
    height += perlinNoise3D(worldPos.x * 0.03f, 0.0f, worldPos.z * 0.03f, 4, 0.5f, 2.0f) * 20.0f;
    height += 20.0f; // Base level
    
    if (worldPos.y <= height) {
        return true;
    }
    
    return false;
}

bool WorldGenerator::generateCaves(const glm::ivec3& chunkCoord, const glm::ivec3& localPos) {
    glm::vec3 worldPos = glm::vec3(chunkCoord * 32 + localPos);
    
    // Base terrain
    float height = perlinNoise3D(worldPos.x * terrainParams.frequency, 
                                 0.0f, 
                                 worldPos.z * terrainParams.frequency,
                                 terrainParams.octaves,
                                 terrainParams.persistence,
                                 terrainParams.lacunarity) * terrainParams.heightScale + 16.0f;
    
    bool isGround = worldPos.y <= height;
    
    if (isGround && worldPos.y < height - 2.0f) { // Only create caves underground
        // 3D cave noise
        float caveNoise = perlinNoise3D(worldPos.x * 0.05f, worldPos.y * 0.05f, worldPos.z * 0.05f, 3, 0.5f, 2.0f);
        
        // Create cave if noise is above threshold
        if (caveNoise > terrainParams.caveThreshold) {
            return false; // Empty space (cave)
        }
    }
    
    if (isGround) {
        return true;
    }
    
    return false;
}

bool WorldGenerator::generateCity(const glm::ivec3& chunkCoord, const glm::ivec3& localPos) {
    glm::vec3 worldPos = glm::vec3(chunkCoord * 32 + localPos);
    
    // Flat ground first
    if (worldPos.y <= 15.0f) {
        return true;
    }
    
    // Building generation using grid pattern
    int buildingX = static_cast<int>(worldPos.x / 16) * 16; // 16x16 building plots
    int buildingZ = static_cast<int>(worldPos.z / 16) * 16;
    
    // Use building position as seed for height
    std::mt19937 gen(seed + hash(buildingX, 0, buildingZ));
    std::uniform_int_distribution<int> heightDist(20, 60);
    int buildingHeight = heightDist(gen);
    
    // Check if we're in the building area (leave some space for roads)
    bool inBuildingX = (static_cast<int>(worldPos.x) % 16) >= 2 && (static_cast<int>(worldPos.x) % 16) <= 13;
    bool inBuildingZ = (static_cast<int>(worldPos.z) % 16) >= 2 && (static_cast<int>(worldPos.z) % 16) <= 13;
    
    if (inBuildingX && inBuildingZ && worldPos.y <= buildingHeight && worldPos.y > 15) {
        return true;
    }
    
    return false;
}

// The gradient-noise implementation now lives in the file-scope tn* free functions above
// (single source of truth, seed passed explicitly so it's reusable by the coarse-model source
// and the ridged detail). These members delegate, preserving identical behavior — including the
// deliberately-unmasked lattice index that keeps noise continuous across chunk edges / x=z=0.
uint64_t WorldGenerator::noiseEvalsThisThread() { return t_noiseEvals; }
uint64_t WorldGenerator::columnSampleUsThisThread() { return t_columnSampleUs; }
uint64_t WorldGenerator::columnBlocksThisThread() { return t_columnBlocks; }
uint64_t WorldGenerator::columnPhaseNsThisThread(int phase) {
    return (phase >= 0 && phase < kColumnPhaseCount) ? t_colPhaseNs[phase] : 0;
}
uint64_t WorldGenerator::columnPhaseNsAllThreads(int phase) {
    return (phase >= 0 && phase < kColumnPhaseCount) ? g_colPhaseNs[phase].load(std::memory_order_relaxed) : 0;
}
const char* const WorldGenerator::kColumnPhaseNames[kColumnPhaseCount] = {
    "climate+layer0", "biome blend", "material scatter", "relief+meander+valley", "carve+creek fill",
    "slope+material overrides", "roads+bridges+rest"};

glm::ivec2 WorldGenerator::surfaceBandForChunkColumn(int cx, int cz) {
    // A 5x5 sample grid at stride 8 u including both edges (0, 8, 16, 24, 31), min/max of the
    // real surface. The single centre sample this replaces missed on 4 of 120 Mountains chunk
    // columns (1042 columns outside the band, worst in-column span 5 bands:
    // docs/evidence/worldforge_v2/m1d_surface_band_red.txt). Cached per chunk column by the
    // streaming manager, so the 25 samples are paid once per column per world.
    auto band = [](int y) { return y >= 0 ? y / 32 : (y - 31) / 32; };
    static constexpr int kOff[5] = {0, 8, 16, 24, 31};
    int lo = INT_MAX, hi = INT_MIN;
    for (int ox : kOff)
        for (int oz : kOff) {
            const int b = band(sampleColumn(cx * 32 + ox, cz * 32 + oz).surfaceY);
            lo = std::min(lo, b);
            hi = std::max(hi, b);
        }
    return glm::ivec2(lo, hi);
}

float WorldGenerator::perlinNoise3D(float x, float y, float z, int octaves, float persistence, float lacunarity) {
    return tnFbm(x, y, z, octaves, persistence, lacunarity, seed);
}

float WorldGenerator::noise3D(float x, float y, float z) { return tnNoise3D(x, y, z, seed); }
float WorldGenerator::fade(float t) { return tnFade(t); }
float WorldGenerator::lerp(float a, float b, float t) { return tnLerp(a, b, t); }
float WorldGenerator::grad(int hash, float x, float y, float z) { return tnGrad(hash, x, y, z); }
int WorldGenerator::hash(int x, int y, int z) { return tnHash(x, y, z, seed); }

std::string WorldGenerator::getMaterialForPosition(const glm::ivec3& worldPos, float surfaceHeight) const {
    float y = static_cast<float>(worldPos.y);
    
    // City generation uses special materials
    if (generationType == GenerationType::City) {
        if (y <= 15.0f) {
            // Ground layer
            if (y <= 12.0f) return "Stone";
            return "Cobblestone"; // Road/ground surface (was "Default" → magenta missing-texture)
        }
        // Building blocks - use Metal for buildings
        return "Metal";
    }
    
    // Random generation - just use Default for everything
    if (generationType == GenerationType::Random) {
        return "Default";
    }
    
    // Natural terrain material assignment based on depth from surface
    float depthFromSurface = surfaceHeight - y;

    if (depthFromSurface < 0.5f) {
        // Surface layer: grass-topped dirt
        // Mountains above 45 get snow-capped
        if (surfaceHeight > 45.0f && generationType == GenerationType::Mountains) {
            return "Snow";
        }
        return "Grass";
    } else if (depthFromSurface < 4.0f) {
        // Dirt layer (just under surface)
        return "Dirt";
    } else if (depthFromSurface < terrainParams.stoneLevel) {
        // Mid layer - transition to stone
        return "Stone";
    } else {
        // Deep underground - stone
        return "Stone";
    }
}

} // namespace Phyxel
