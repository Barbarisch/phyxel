#pragma once

#include "core/voxfound/PlannedWater.h"
#include <glm/glm.hpp>
#include <climits>
#include <functional>
#include <memory>
#include <string>
#include <list>
#include <unordered_map>
#include <vector>

#include "core/CoarseWorldModel.h"
#include "core/WorldSheet.h"
#include "core/FlowField.h"
#include "core/WaterBodyIndex.h"
#include "core/BasinRimCorrector.h"
#include "core/CoastField.h"
#include "core/CivPlan.h"
#include "core/CorridorGraph.h"
#include "core/WorldForgePlan.h"   // M4a: DemandEdge is a value member
#include "core/Spline.h"
#include "core/WaterOccupancy.h"
#include "core/WorldConstants.h"
#include "core/WorldForgeParams.h"

namespace Phyxel {

struct WorldRecipe;
class HydrologyMap;
class FlowField;
struct MapCoarseData;
class WorldForgePlan;
namespace Core::Water { struct ColumnRuns; }
namespace Core::VoxFound { class FloraSpeciesTable; class FloraRecordIndex; struct PlantLife; struct FloraRecord; }
struct FloraSpeciesMapData;   // voxfound/FloraPlan.h

/**
 * @brief World generation interface for procedural world creation
 * 
 * Provides various world generation algorithms that can be used to create
 * interesting terrain and structures instead of random cubes.
 */
class WorldGenerator {
public:
    // Generation function type: takes chunk coordinate and returns true if a cube should exist at local position
    using GenerationFunction = std::function<bool(const glm::ivec3& chunkCoord, const glm::ivec3& localPos)>;
    
    // Predefined generation types
    enum class GenerationType {
        Random,         // Random cubes (current default)
        Perlin,         // Perlin noise terrain
        Flat,           // Flat world
        Mountains,      // Mountain terrain
        Caves,          // Cave systems
        City,           // Urban structures
        Empty,          // No generated terrain (authored interiors / arenas)
        Custom          // Custom function provided
    };
    
    // Constructor
    explicit WorldGenerator(GenerationType type = GenerationType::Random, uint32_t seed = 0);
    
    // Set custom generation function
    void setCustomGenerator(GenerationFunction func) { customGenerator = func; generationType = GenerationType::Custom; }
    
    // Change generation type
    // Rebuilds Layer-0 (coarse model, hydrology, the M1 sheet) so a type change never serves a
    // stale bake (auditor finding 2026-10-15: the setter only cleared the column cache, leaving the
    // coarse model, hydrology and sheet keyed to the old type until the next applyRecipe).
    void setGenerationType(GenerationType type) { generationType = type; rebuildCoarseModel(); }
    
    // Terrain parameters
    struct TerrainParams {
        float heightScale = 16.0f;      // Maximum terrain height
        float frequency = 0.05f;        // Noise frequency (higher = more detail)
        int octaves = 4;                // Noise octaves (more = more detail layers)
        float persistence = 0.5f;       // How much each octave contributes
        float lacunarity = 2.0f;        // Frequency multiplier per octave
        float caveThreshold = 0.3f;     // Cave generation threshold
        float stoneLevel = 8.0f;        // Below this level, generate stone instead of grass
        float climateFrequency = 0.002f; // Biome size: lower = bigger biomes (~1/cf wavelength). 0.002 ~= 500-unit climate cells, biomes several chunks across.
        // Sea level this world generates against: the hydrology bake's Priority-Flood outlet AND
        // the seabed/altitude/flora material gates. Sourced from game.json `water.seaLevel` via the
        // recipe (applyRecipe rebakes); default keeps legacy behavior. Deliberately NOT consumed by
        // the continental height spline or Flat's surface Y — a water setting must never move
        // terrain that existing worlds/cameras were authored against (WaterLab sets 54).
        float seaLevelY = Core::kSeaLevelY;
    };
    
    TerrainParams& getTerrainParams() { return terrainParams; }

    // How far solid terrain extends below the surface. Default: unbounded (solid stone
    // forever, as you dig down). Set hasBedrock + bedrockY to add an indestructible floor.
    struct DepthProfile {
        bool hasBedrock = false;
        int  bedrockY = -2048;
    };
    DepthProfile& getDepthProfile() { return depthProfile; }

    // One vegetation band: a weighted template/type pool placed at its own spacing/density by an
    // independent local-maxima pass. Biomes stack these (a dense understory + sparse giants) —
    // see Biome::extraFloraLayers. Mirrors the legacy flat flora fields (which are "layer 0").
    struct FloraLayer {
        float density = 0.0f;
        int spacing = 6;
        std::vector<std::pair<std::string, int>> items;  // (template/type, weight)
        // forge-v2 stand age (docs/TreeSystemPlan.md §3.5): [min, max] as fractions of the picked species' maxLifespan;
        // -1 = the default for the layer (resources/flora_species_map.json)
        float ageMin = -1.0f, ageMax = -1.0f;
    };

    // A biome's material rules, selected by climate (temperature + moisture). Data-driven
    // from resources/biomes.json; a built-in default set is always present as a fallback.
    struct Biome {
        std::string name = "Plains";
        std::string surfaceMaterial = "Grass";     // top voxel of the column
        std::string subsurfaceMaterial = "Dirt";   // few voxels below the surface
        std::string deepMaterial = "Stone";        // deep underground
        float tempMin = 0.0f, tempMax = 1.0f;      // climate cell (its CENTRE is the Voronoi site)
        float moistMin = 0.0f, moistMax = 1.0f;
        // Optional third selection axis: continentalness (0 = ocean-adjacent, 1 = deep interior).
        // Defaults to the full range so a biome that doesn't care about it (most land biomes) is
        // selected purely on temp+moisture — its centre 0.5 is shared, so the term cancels in the
        // argmax/blend and adds no bias. Narrow it to gate a biome by ocean-distance/elevation
        // (the hook P2's ocean/coast biomes will use). (docs/TerrainGenerationV2.md §P1)
        float contMin = 0.0f, contMax = 1.0f;
        float heightScale = 1.0f;                  // multiplies terrain height variation
        float heightOffset = 0.0f;                 // added to the surface height (world units)
        // Optional surface scatter: some columns get surfaceAlt instead of surfaceMaterial,
        // in patches, so a floor reads as mixed (e.g. a forest floor of dirt + grass).
        std::string surfaceAlt = "";               // material for the scattered patches
        float surfaceAltChance = 0.0f;             // 0..1 fraction of columns that use surfaceAlt
        // Flora decoration: forge-v2 plants (the item names map to species) scattered on the
        // surface by the decoration pass. floraDensity = probability per candidate grid site;
        // flora = weighted (template name, weight) pool selected per placement.
        float floraDensity = 0.0f;
        int floraSpacing = 6;            // min world-column distance between this biome's plants
        // The flora pair is (template name, weight) -- the name maps to a forge-v2 species
        // (resources/flora_species_map.json). These flat fields ARE flora "layer 0" — the biome's
        // primary vegetation band. (TreeSystemPlan phase 6: the "procedural" mode and its fullness
        // went with ProceduralTree.)
        std::vector<std::pair<std::string, int>> flora;
        float floraAgeMin = -1.0f, floraAgeMax = -1.0f;   // layer 0 stand age (forge-v2; see FloraLayer)
        // Additional flora bands with their OWN spacing/density, each placed by an independent
        // local-maxima pass. Lets one biome carry e.g. sparse giants (spacing 24-32) over a dense
        // understory (spacing 4-6) — the enchanted-forest requirement. Empty = single-layer (legacy).
        std::vector<FloraLayer> extraFloraLayers;
        // Fauna: wandering creatures (animal .anim rigs) that the runtime FaunaSpawner scatters
        // as roaming NPCs — much sparser than flora (spacing measured in tens of columns).
        // faunaDensity = probability per candidate site; fauna = weighted (animFile, weight) pool.
        float faunaDensity = 0.0f;
        int faunaSpacing = 48;            // min world-column distance between herd anchors
        std::vector<std::pair<std::string, int>> fauna;
    };

    // Per-column terrain sample, computed once per (x,z) by the column-first pipeline.
    // Biomes hang off the climate fields here.
    struct ColumnSample {
        int   surfaceY = 16;          // world Y of the top solid voxel
        float temperature = 0.5f;     // [0,1]
        float moisture    = 0.5f;     // [0,1]
        float continentalness = 0.5f; // [0,1] large-scale land elevation
        int   biomeIndex  = 0;        // dominant biome (index into m_biomes)
        std::string surfaceMat = "Grass"; // resolved surface material (biome surface or scatter)
        float channelDepth = 0.0f;    // parabolic carve depth at this column (voxels; orders >= 3 carve it,
                                      // orders 1-2 report it) - the river span's depth (Phase D4)
        int   riverOrder  = 0;        // Strahler order of the channel here (0 = no channel);
                                      // >0 marks a channel column (for the flora gate + water runtime)
        bool  carvedRiver = false;    // M2b-2: the channel here is a CARVED river (voxel bed, full
                                      // pins) rather than a creek — FlowField::kRiverCarveDepth
        bool  bedShelf    = false;    // M2d-1: the bed is on the 1/3 u grid (surface voxel emitted as
                                      // a subcube shelf of creekLayers(col) layers, like a creek bed)
        bool  coastBand   = false;    // M2e-2: inside the shaped coast (beach face, berm, nearshore)
        bool  coastCliff  = false;    // M2e-2: a coast column the scree rule keeps as a cliff
        float bedHeight   = 16.0f;    // WaterCore.md 25.22: the CONTINUOUS ground height (every terrain term, the river carve
                                      // as a continuous depth) - surfaceY is its voxel index; the water's bed (option (a))
        bool  creekBed    = false;    // order 1-2 inner channel band (depth >= the runtime pin
                                      // threshold): the surface voxel is emitted as a 2/3 subcube
                                      // shelf so the creek rests in a 1/3-voxel recess
                                      // (water-as-terrain-stage P2)
        bool  graded       = false;   // F7.20: road grading moved this column's surface (dry columns only)
        float gradedHeight = 0.0f;    // F7.20: the graded CONTINUOUS ground ((gradeY + 0.5) w + bedHeight (1 - w)) -- the
                                      // 1/8 m terrain's ground where graded; bedHeight (the water's bed) is left alone
        int   roadClass   = 0;        // WorldForge road here (1 track/2 road/3 highway; 0 = none) —
                                      // the riverOrder pattern: pure function of world position via
                                      // the baked plan; drives surface material + the flora gate
        float roadDist    = 0.0f;     // distance to the road centreline (valid when roadClass > 0)
        int   bridgeDeckY = INT_MIN;  // WorldForge bridge deck height where a road spans an
                                      // order>=3 channel (INT_MIN = none): generateChunk emits a
                                      // plank layer at this Y (the bridge family is the only
                                      // above-surface emission)
        bool  bridgeRail  = false;    // deck-EDGE column: generation raises a 2/3-voxel subcube
                                      // parapet at deckY+1 (the walkway between the rails stays
                                      // clear — traversability is the invariant)
        int   bridgePierTopY = INT_MIN; // pier column: solid Stone fills (surfaceY, pierTopY]
                                      // from the carved bed up to under the deck (INT_MIN = none)
        // M4b-4 earthwork: a dry-stone retaining tier occupies (wallBaseY, wallTopY] of the column
        // (Cobblestone; the top course a 2/3 subcube coping set back one subcube on the road
        // side - wallFace: 0 -x, 1 +x, 2 -z, 3 +z, the side the road lies on); a rock face
        // occupies (rockBaseY, rockTopY] (Stone - the exposed cut). INT_MIN = none. Pure per
        // column from the plan's grade blend, like roadClass.
        int   wallBaseY = INT_MIN, wallTopY = INT_MIN;
        int   rockBaseY = INT_MIN, rockTopY = INT_MIN;
        int   wallFace  = -1;
        int   shoreLift   = 0;        // WaterCore.md 51.13: metres the shore guarantee raised this column (0 = none)
        float valleyFloor = 16.0f;    // WaterCore.md 51.14: the height with NO relief term (base + biome offset) - where the
                                      // valley shaping drives the ground at a river's centreline; smooth in world position
        float riverStage  = -1e30f;   // WaterCore.md 51.14 (levelRivers): the carved river's water surface here (= valleyFloor),
                                      // -1e30 where this is no carved channel column or the flag is off
    };

    // Load biome definitions from JSON (resources/biomes.json). Returns false (and keeps
    // the built-in defaults) if the file is missing or invalid.
    bool loadBiomes(const std::string& path);
    const std::vector<Biome>& getBiomes() const { return m_biomes; }
    uint32_t getSeed() const { return seed; }
    bool isEmpty() const { return generationType == GenerationType::Empty; }

    // Per-world recipe (docs/WorldModel.md): snapshot the current generation tuning
    // into a recipe, or apply a stored one. applyRecipe overrides climateFrequency + per-biome
    // extremeness (heightScale) + flora (density/spacing/items) by biome name; biome category
    // fields (materials, climate ranges) stay from biomes.json.
    WorldRecipe makeRecipe() const;
    void applyRecipe(const WorldRecipe& recipe);

    // Public surface/climate query: surface height + dominant biome for a world column.
    // Pure function of world (x,z) + seed/params, so it's seam-free and reusable by the
    // flora decoration pass (which lives outside WorldGenerator).
    ColumnSample sampleSurface(int worldX, int worldZ) { return sampleColumn(worldX, worldZ); }

    /// M1d: the {lowest, highest} chunk band (floor(surfaceY / 32)) the SURFACE of chunk column
    /// (cx, cz) touches, for the streaming manager's vertical wanted set. Pure function of the
    /// column's world position (SurfaceBandTest pins that every column's band lies inside it).
    glm::ivec2 surfaceBandForChunkColumn(int cx, int cz);

    /// M1 cost instrument: base 3-D noise evaluations performed on the CALLING thread so far (an
    /// fbm of N octaves counts N). Monotonic; diff two reads around the work you want to cost.
    /// Pinned by ColumnCostBench (docs/WorldForgeV2Plan.md §9: <= 25 per column after M1).
    static uint64_t noiseEvalsThisThread();
    /// M1e: microseconds this thread has spent sampling fresh chunk columns (columnsForChunk);
    /// the streaming worker reports the per-chunk share to the perf recorder.
    static uint64_t columnSampleUsThisThread();
    /// Fresh 32x32 column blocks sampled on this thread (column-cache misses); per generated chunk
    /// this should be ~1 / (chunks per column stack). More means the cache is thrashing.
    static uint64_t columnBlocksThisThread();
    /// The per-phase split of sampleColumn on this thread (NANOseconds), kColumnPhaseNames[i].
    static constexpr int kColumnPhaseCount = 7;
    static const char* const kColumnPhaseNames[kColumnPhaseCount];
    static uint64_t columnPhaseNsThisThread(int phase);
    /// The same split summed over EVERY thread (the streaming workers included), for the recorder.
    static uint64_t columnPhaseNsAllThreads(int phase);

    /// M1 World Sheet (recipe version >= 2, D10): Layer-0 served from the macro/meso sheet. v1
    /// recipes never touch these (null pager, sheetMode false).
    bool sheetMode() const { return m_sheetMode; }
    const SheetParams& sheetParams() const { return m_sheetParams; }
    std::shared_ptr<const MacroSheet> macroSheet() const { return m_macroSheet; }
    std::shared_ptr<MesoPager> mesoPager() const { return m_mesoPager; }
    /// The pure full-surface height (base + relief, before valley shaping and the carve) that the
    /// hydrology bake floods and the worldforge preview reads: v1 = coarse + reliefAt, v2 = meso
    /// sheet + the fine band. Captures shared immutable state only (the worker-copy contract).
    std::function<float(float, float)> baseHeightFn() const;
    /// M2d-4 (D37): the NATURAL EMITTED ground of a column on a version-2 sheet — base + relief ×
    /// the biome height blend + offset, exactly sampleColumn's phases 0–2 before the valley, the
    /// coast and the carve — what the bed profile must be sampled from (baseHeightFn() is the
    /// UNSCALED meso + fine band; the biome blend scales relief by 0.5–1.3, so a profile sampled
    /// from it stood up to 116 u above the land on Mountains: m2d4_red_green.txt GREEN 2). Pinned
    /// equal to sampleSurface().bedHeight off every channel, coast and road by
    /// RiverGeometryTest.NaturalGroundMatchesTheSamplerOffChannel. Version 1: baseHeightFn().
    float naturalGroundAt(int worldX, int worldZ);
    int warpInverseFailures() const { return m_warpInverseFailures; }   // M2d-4: stations the inversion could not place within 1 u
    /// M1 (plan 13.1 "far mesher"): bumped by every Layer-0 rebuild (applyRecipe, setGenerationType,
    /// setHeightmapSource, setWorldForgeParams...). A consumer holding a private generator COPY
    /// (the far-terrain mesher) compares it to the live generator's and reconfigures on a change,
    /// so no rebuild path can leave the far field drawing a stale bake. Copies carry the epoch.
    uint64_t layer0Epoch() const { return m_layer0Epoch; }
    /// WaterCore.md §60 TEST ONLY: water decides wet / dry from the whole-cube ground (the rule before - the red: a column whose
    /// 1/8 m sand is under the water called dry, its wet neighbour's side face drawn down to it: the water walls).
    static inline bool s_waterOnCubeGroundForTest = false;
    /// The layer material at world metre worldY of a sampled column (same rule chunk generation uses).
    /// Public for VoxelFoundationPlan's storage lab, which samples the terrain at 1/8 m.
    std::string columnMaterialAt(int worldY, const ColumnSample& col) const { return materialForColumn(worldY, col); }
    /// WaterCore.md 25.22: is the 1/3 m creek-bed carve on (the recipe's flag)?
    bool creekCarve() const { return m_creekCarve; }
    void setCreekCarve(bool on) { m_creekCarve = on; }
    bool carveDrainsBasins() const { return m_carveDrainsBasins; }
    // 51.12: a bake input - changing it re-bakes the hydrology.
    void setCarveDrainsBasins(bool on) { if (on != m_carveDrainsBasins) { m_carveDrainsBasins = on; rebuildCoarseModel(); } }
    bool bakeFloodsTerrain() const { return m_bakeFloodsTerrain; }
    // 51.13: a bake input - changing it re-bakes the hydrology.
    void setBakeFloodsTerrain(bool on) { if (on != m_bakeFloodsTerrain) { m_bakeFloodsTerrain = on; rebuildCoarseModel(); } }
    int bakeMinStride() const { return m_bakeMinStride; }
    bool levelRivers() const { return m_levelRivers; }
    // 51.14: changes terrain and therefore the bake (its cell minima) - re-bakes.
    void setLevelRivers(bool on) { if (on != m_levelRivers) { m_levelRivers = on; clearColumnCache(); rebuildCoarseModel(); } }
    // 58.5: a river's stage falls downstream (the recipe's fallingRiverStage) - terrain and a bake input, re-bakes
    bool fallingRiverStage() const { return m_fallingRiverStage; }
    void setFallingRiverStage(bool on) { if (on != m_fallingRiverStage) { m_fallingRiverStage = on; clearColumnCache(); rebuildCoarseModel(); } }
    /// 58.5: the valley floor at a column - sampleColumn's col.valleyFloor without the relief, the carve or the cache (the stage profiles'
    /// samples; ValleyFloorAtMatchesTheColumn pins the two equal)
    float valleyFloorAt(int wx, int wz);
    /// 58.5: the falling stage profile of river cell `cell` at t in [0, 1] along its segment (NaN = none: not a river cell / off)
    float stageProfileAt(int cell, float t) const;
    glm::vec2 meanderedChannelPosForTest(float wx, float wz) const { return meanderedChannelPos(wx, wz); }   ///< 58.5 TEST ONLY
    // 51.13: the memoized chunk-column samples, for the chunked-vs-direct equality test of the shore guarantee.
    std::shared_ptr<const std::vector<ColumnSample>> columnsForChunkForTest(const glm::ivec2& c) { return columnsForChunk(c); }
    double bakeSeconds() const { return m_bakeSeconds; }
    double bakePhaseSeconds(int i) const { return (i >= 0 && i < 5) ? m_bakePhase[i] : 0.0; }   // 51.17: see m_bakePhase
    /// The 1/3 m subcube layers the carve leaves in a creek column's surface voxel (0-2): floor(3 (bedHeight - surfaceY)).
    static int creekLayers(const ColumnSample& c);
    /// World Y of the top of the solids generateChunk DRAWS in this column - the carve (creek, flag on), the 2/3 shelf
    /// (creek, flag off), else the full surface voxel. The water reads it to tell generated ground from edited (25.22).
    float drawnTop(const ColumnSample& c) const;

    // ── THE AUTHORITATIVE WATER QUERY (docs/archive/Water.md §5.2) ─────────────────────────
    // What water does the TERRAIN hold at this column? Returns false when the column is dry.
    //
    // This is the answer the whole water system should be built on, and it is cheap: the generator
    // already knows the column's REAL surface height, and the bake supplies a candidate level. The
    // span is then built by Phyxel::buildOpenWaterSpan, which derives its bottom from that real
    // surface — so a column whose ground stands above the level reports DRY, whatever the coarse
    // bake claims.
    //
    // ⚑CONTRAST WITH WHAT SHIPS TODAY: the renderer draws a camera-following sheet at the bake's
    // level with no per-column terrain check, which is why a lake sheet lay over a grass hillside
    // and why the engine's own validator measured 606 of 606 rim columns leaking. Both consult the
    // same bake; only this one consults the ground.
    //
    // ⚑Open-sky water only, inheriting buildOpenWaterSpan's scope: a cave lake beneath a surface
    // lake needs the column's full solidity profile and is a later increment.
    bool waterSpanAt(int worldX, int worldZ, WaterSpan& out);

    // The same answer for a whole rectangular block of columns, in ONE pass — this is the form
    // generation actually calls.
    //
    // ⚑WHY A BATCH FORM EXISTS AT ALL, MEASURED: `waterSpanAt` costs **3.4 ms per column**, because
    // each call re-floods the same neighbourhood and re-samples the same terrain. A 32x32 chunk is
    // 1,024 columns, so per-column resolution would cost ~3.5 s of flood PER CHUNK — generation
    // would stall for minutes. The cost is structural, so the fix is structural: sample each
    // column's terrain once, then run a single multi-source flood over the whole block.
    //
    // `spans` and `hasSpan` are sized w*d, row-major (index = z*w + x), relative to (minX, minZ).
    // `hasSpan[i] == 0` means that column holds no water.
    //
    // ⚑THE MARGIN IS LOAD-BEARING, NOT A TUNING KNOB. The flood can only reach bodies whose baked
    // seeds lie inside the sampled area, so columns near its border under-resolve. The block is
    // therefore sampled with `kWaterBlockMargin` columns of padding on every side and the padding's
    // answers are discarded. That padding is ALSO what keeps the result seam-free: two chunks that
    // overlap in the padding region see the same terrain and the same seeds, so they agree on their
    // shared shoreline. Shrink the margin and shorelines tear at chunk borders.
    void waterSpansForBlock(int minX, int minZ, int w, int d,
                            std::vector<WaterSpan>& spans, std::vector<uint8_t>& hasSpan,
                            std::vector<uint8_t>* flowing = nullptr);   // docs/TreeSystemPlan.md §3.9: river columns

    // Layer-0 from an imported drawn map (docs/TerrainGenerationV2.md P4): drive base
    // elevation from a heightmap instead of noise. Rebuilds the coarse model to sample the
    // map (and drops the procedural hydrology bake — the map's rivers are baked into the
    // height). The shared immutable data is copy-safe for the streaming worker's generator
    // copy. Pass nullptr to revert to the noise source. See core/MapCoarseSource.h.
    void setHeightmapSource(std::shared_ptr<const MapCoarseData> src);
    bool hasHeightmapSource() const { return static_cast<bool>(m_mapSource); }

    // Baked hydrology backings (docs/TerrainGenerationV2.md §P2), for the water runtime + tests.
    // Null for Flat / non-height-based types (nothing baked). Owned by the generator; the pointers
    // are valid until the next rebuild (ctor / applyRecipe).
    const FlowField*      riverNetwork() const { return m_flow.get(); }
    const HydrologyMap*   hydrology()    const { return m_hydro.get(); }
    // Water BODY identity over the bake (tangible-water Phase A): which body a wet column belongs
    // to and what kind (OCEAN/LAKE infinite; POND finite/scoopable). Null when nothing is baked.
    const WaterBodyIndex* waterBodies()  const { return m_waterBodies.get(); }
    // M2c (docs/WorldForgeV2Plan.md M2c): THE water level of a column — the bake's basin level
    // after the rim guarantee (BasinRimCorrector): never above the lowest voxel surface of the
    // basin's rim, NO_WATER where a cell dried under the lowered level. Every consumer that used
    // to read HydrologyMap::waterLevelAt reads this; HydrologyMap keeps the raw coarse spill.
    // Non-const: the correction samples this generator's own columns, lazily, once per basin.
    float waterLevelAt(float worldX, float worldZ);
    float basinLevel(int32_t bodyId);                    // corrected level of a body (raw if no corrector)
    // M2e (D17: data for the water side, no water placed): every spring site of the bake with its
    // discharge Q = runoff × catchment (m³/s; runoff from the recipe, catchment = accumulated cells
    // × cell area). kind: 0 creek head, 1 basin feed, 2 basin outlet. Empty on v1 / no bake.
    struct SpringSite {
        glm::vec2 pos{0.0f};
        int   kind = 0;
        float catchmentKm2 = 0.0f;
        float dischargeM3s = 0.0f;
    };
    std::vector<SpringSite> springSites() const;
    float runoffMmPerYear() const { return m_runoffMmPerYear; }
    const BasinRimCorrector* rimCorrector() const { return m_rimCorrector.get(); }
    const CoastField* coastField() const { return m_coast.get(); }   // M2e-2 (v2 bakes with an ocean)
    const CivPlan* civPlan() const { return m_civ.get(); }           // M3a (v2 bakes with worldforge.civ)
    const CorridorGraph* corridors() const { return m_corridors.get(); }   // M4a (v2 + civ)
    const WorldForgeParams& getWorldForgeParams() const { return m_worldForgeParams; }
    // The single meander displacement every channel-line consumer shares (see channelHitAt). Public
    // since M2d so geometry tests can invert it and find the column under a cell's carved centreline.
    glm::vec2 meanderedChannelPos(float wx, float wz) const;
    // M2d-3: the displacement the warp applies for a given local channel half-width (u) — the
    // band blend by the meander-wavelength law λ = 7.3·w^1.1 u (§10 F4f). Exposed so the law can
    // be measured without the width field; the production path feeds it the field's value.
    glm::vec2 meanderDisplacementForHalfWidth(float wx, float wz, float halfWidth) const;

    // ── WorldForge plan (docs/WorldForge.md) ────────────────────────────────────────────────
    // The world-scale settlement + road plan, baked in rebuildCoarseModel right after the
    // hydrology bake (it consumes hydrology). Null when worldforge is disabled (every legacy
    // world) or nothing is baked. Immutable + shared_ptr → worker-copy-safe like m_hydro.
    const WorldForgePlan* worldForge() const { return m_worldForge.get(); }
    /// M0: shared ownership for long-lived consumers (the worldforge_build job).
    std::shared_ptr<const WorldForgePlan> worldForgeShared() const { return m_worldForge; }
    /// M6-8b-0 (pm_chain688.txt): the site's settlement map AS GENERATION USES IT - planned once from the generator's
    /// fields alone and shared by the generator's copies. Null when the site is unknown or its plan was refused.
    nlohmann::json siteMapJson(int siteId);
    /// The fourth audit of M6 (pm_chain708.txt): the terrace GUARD as a rule - a column may be terraced to `targetY`
    /// (its top cube) only if no water level standing at it or at one of its 4 neighbours is above that level.
    /// `levels` = the column's own and its 4 neighbours' (HydrologyMap::NO_WATER where none).
    static bool terraceKeepsWater(int targetY, const float levels[5]);
    /// A TEST SEAM (the fifth audit of M6, pm_chain715.txt): a function that names a terrace target for a column, used
    /// IN PLACE OF the site table - under the same bypass, the same exclusions and the same water guard - so a test
    /// can ask the ground step for a cut at a chosen column of a real world. Null (the default) = no effect.
    void setTerraceForTest(std::function<bool(int wx, int wz, int& targetY)> fn) { m_testTerraceAt = std::move(fn); }
    /// M6-8b-1 (pm_chain691.txt): the terrace targets generation uses for the site - world (x, target top cube y, z)
    /// per column - and how many lots' grades disagreed with the map's terrace_y when they were computed.
    std::vector<glm::ivec3> siteTerraceTargets(int siteId, int* gradeDisagreements = nullptr);
    /// pm_chain824: the channel cells the bake's planner left out of its terrace model for this site (world x, z)
    std::vector<glm::ivec2> siteTerraceChannelCells(int siteId);
    const WorldForgeParams& worldForgeParams() const { return m_worldForgeParams; }
    void setWorldForgeParams(const WorldForgeParams& p) { m_worldForgeParams = p; rebuildCoarseModel(); }
    // Bake a plan for arbitrary params WITHOUT storing it (the worldforge_plan preview
    // command). Requires a hydrology bake (returns null otherwise).
    std::shared_ptr<const WorldForgePlan> previewWorldForge(const WorldForgeParams& params);
    // The height the hydrology bake floods at a world point (coarse base + relief) - read-only, for measuring the bake against
    // the generated surface (WaterCore.md 51.13).
    float bakeHeightAt(float x, float z) const;

    // ── Fine-scale ponds (tangible-water Phase B) ────────────────────────────────────────────
    // TRUE small ponds — sub-bake-cell depressions the 128 u/cell hydrology can never see —
    // discovered per 32×32-column analysis cell over a ±16 margin window (chunk-column cache
    // reuse; border-touching basins discarded = seam-free by construction; see FinePonds.h).
    // These are the FINITE bodies: contained (level = spill − freeboard, cannot leak),
    // genuinely flat, ≤ 200 columns — the shape the per-body delta store requires. Bake-cell
    // "ponds" stay infinite: their coarse levels fragment against fine terrain (measured).
    struct FinePondHit {
        int64_t id = -1;
        float   level = 0.0f;
        int     areaColumns = 0;
    };
    // The fine pond owning this world column, or id −1. Deterministic and memoized; safe on the
    // generation worker's copy (same argument as the column cache).
    FinePondHit finePondAt(int worldX, int worldZ);
    // Full pond records for one analysis cell (world-space; tests + tooling).
    struct StoredFinePond {
        int64_t id;
        float   level;
        glm::ivec2 bboxMinW, bboxMaxW;         // inclusive world columns
        std::vector<uint64_t> columns;         // packed world columns, sorted (membership test)
    };
    std::shared_ptr<const std::vector<StoredFinePond>> finePondsForCell(int cellX, int cellZ);

    // THE channel line, as the terrain actually carves it (water-as-terrain-stage P2): channelAt
    // through the SAME meander warp sampleColumn uses for the carve, valley, swale, and bed shelf.
    // The water runtime MUST bind these (not FlowField::channelAt on raw coordinates): the warp
    // displaces the channel by up to ~kMeanderAmp, so a raw-coordinate ribbon lands beside the
    // carved bed — measured live as creek pins with no shelf under them (floor 0.0, CreekLab
    // 2026-07-31). Empty hit / zero vector when no network is baked.
    FlowField::ChannelHit channelHitAt(float worldX, float worldZ) const;
    glm::vec2 channelFlowDirAt(float worldX, float worldZ) const;
    // WaterCore.md 54 (W5.1): a carved river's current at a world column - a pure function of world position and the bake (const,
    // immutable data only: safe from the physics workers). river = the column is on an order >= 3 channel (channelHitAt's rule).
    // dir: the WORLD-space downstream tangent - the hit segment's direction through the meander warp's Jacobian (its adjugate:
    // continuous through the warp's folds; the D8 cell direction ignores the warp, up to kMeanderAmp off), blended through each
    // joint over the half-width + 4 m (the 4-connected segments meet at right angles). slope: the bake's FILLED height's drop over
    // +-4 cells (~1 km) along the drainage chain, centred on the column's place on it (continuous; >= 0 by the fill, often 0 on a
    // whole-metre plateau - the host floors it). At a sink (a river ending in a lake) dir = 0. warpDet / cell / t: diagnosis.
    struct RiverCurrent { bool river = false; int order = 0; glm::vec2 dir{0.0f}; float slope = 0.0f; float warpDet = 1.0f; int cell = -1; float t = 0.0f; };
    RiverCurrent riverCurrentAt(float worldX, float worldZ) const;

    // Testing/tooling hook: clear the process-wide hydrology-bake memoization cache so the NEXT
    // generator construction re-bakes independently instead of sharing a cached backing. Used to keep
    // bake determinism genuinely under test (otherwise two same-seed generators share one cached
    // object and a determinism comparison becomes a tautology).
    static void clearHydroBakeCache();

    // WaterCore.md 51.17 - THE BAKE STORED PER WORLD (the owner's decision: paid once). A fresh bake with the flood or the drain on
    // spends ~7 s on the cell minima and ~3 s on the drain's carved river surfaces (RiverCarve, 32 threads); both are pure samples of
    // the generated terrain. The store keeps ONLY those two inputs in a file beside the world DB (<world>.db.hydro: a pure cache,
    // never part of the save, deletable); the flow field, flood, drain logic and body index always re-run from them (~0.13 s).
    // Key: every bake input + the region + kHydroBakeVersion + the format - another key ignores and rewrites the file. Verification
    // (a change that forgot the bump): kBakeVerifyMinima / kBakeVerifyDrain stored cells are recomputed at load and compared
    // bit-exact; any difference rejects the whole file. BUMP kHydroBakeVersion WITH ANY CHANGE TO sampleColumn's SURFACE OR TO
    // carvedRiverSurfaceInCell. An unverified stale cell can move a lake, never stand water as a wall (the 51.13 shore guarantee
    // reads the live bake) - pinned by TheStoredBakeTrustsItsKeyAndHoldsNoWall.
    static constexpr uint32_t kHydroBakeVersion = 1;   // 1 = 51.14's terrain
    static constexpr int kBakeVerifyMinima = 32;
    static constexpr int kBakeVerifyDrain = 8;
    static bool s_bakeStoreOn;   // default true (pinned by TheBakeStoreShipsOn)
    enum BakeStoreState { BsOff = 0, BsNone, BsLoaded, BsWritten, BsRejectedKey, BsRejectedVerify };
    static const char* bakeStoreStateName(int state);
    struct BakeStoreStats {
        int state = BsOff;          // BakeStoreState of the last bake on this generator
        double loadMs = 0.0;        // reading the file
        double verifyMs = 0.0;      // recomputing the verified cells
        int verifiedMinima = 0, verifiedDrain = 0;
        int drainCells = 0;         // the drain surfaces in the file after this bake
        long fileBytes = 0;
        // This generator shares a bake made by another one in this process (the in-memory cache); the fields above, the bake
        // time and the phases are THAT bake's (the streaming generator always shares the up-front generator's).
        bool fromMemory = false;
    };
    /// The file the next bake reads and writes ("" = none). Set BEFORE applyRecipe (which bakes).
    void setBakeStore(const std::string& path) { m_bakeStorePath = path; }
    const std::string& bakeStorePath() const { return m_bakeStorePath; }
    const BakeStoreStats& bakeStoreStats() const { return m_bakeStoreStats; }
    /// The minima cells a load verifies (a fixed spread over the n x n grid).
    static std::vector<int> bakeStoreVerifyCells(int n);

    // A planned piece of flora: which template to stamp, the surface column it belongs to,
    // and the surface Y its trunk base sits on. The caller (which owns ObjectTemplateManager)
    // centers the template footprint on the column and stamps it. Kept template-agnostic so
    // WorldGenerator stays decoupled from the template/stamping subsystem.
    struct FloraPlacement {
        std::string templateName;   // the biome item's template name (mapped to a forge-v2 species)
        int worldX = 0;
        int surfaceY = 16;
        int worldZ = 0;
        // forge-v2 (docs/TreeSystemPlan.md §3): the plant model's inputs. species = a tree_growth.json id; cellSeed =
        // hash(planting cell, layer, world seed) (generation k's seed is floraHash(cellSeed, k)); age0 = its age at
        // G = 0 from the stand-age field; leafMat = a look override (glow bush variants) or empty.
        bool forge = false;
        std::string species;
        std::string leafMat;
        uint64_t cellSeed = 0;
        float age0 = 0.0f;
        int cellX = 0, cellZ = 0, layer = 0;
        float waterDepth = 0.0f;    // §3.9: aquatic plants -- the planned water's depth over the bed
        bool placed = false;        // §3.3: a PLACED plant's record (keyed by position), not a plan cell
    };

    /// docs/TreeSystemPlan.md §3.8: true when this world's recipe pins the forge-v2 flora generator (the age-aware
    /// model); false = no flora recipe applied, or flora OFF (phase 6: pool-v1 is deleted).
    bool floraForgeV2() const { return m_floraForgeV2; }
    bool floraRegrowth() const { return m_floraRegrowth; }
    /// docs/TreeSystemPlan.md §3.4 (phase 3): the world's growth counter G (years) -- plants are stamped at their life
    /// state at T = G + tOffset (records: phase 3b). Set by the host from its FloraGrowthClock; copies carry it.
    double floraGrowthG() const { return m_floraG; }
    void setFloraGrowthG(double g) { m_floraG = g > 0 ? g : 0.0; }
    /// §3.3 (phase 3.2): the plant records -- an immutable snapshot shared by every copy (the host swaps the pointer
    /// when records change). Null = no records (every plant implicit).
    void setFloraRecords(std::shared_ptr<const Core::VoxFound::FloraRecordIndex> r) { m_floraRecords = std::move(r); }
    /// §3.3: the PLACED plants (records) whose stem lies in [x0..x1] x [z0..z1] on the layers of layerMask, appended
    /// to `out` exactly as planFlora joins them (phase 4: the far tier re-plans them without the generated cells).
    void appendPlacedFlora(int x0, int z0, int x1, int z1, uint64_t layerMask, std::vector<FloraPlacement>& out);
    const Core::VoxFound::FloraRecordIndex* floraRecords() const { return m_floraRecords.get(); }
    /// §3.3 / §3.4: a forge placement's life state at its effective time T = G + tOffset, its record applied (age0, g0,
    /// rate / pinned, explicit death, stunting, noRegrow) -- the ONE source the stamp and the far tier use. False when
    /// the species is unknown.
    bool floraLifeOf(const FloraPlacement& p, Core::VoxFound::PlantLife& out) const;
    /// §3.3: the placement's record (null = an implicit plant).
    const Core::VoxFound::FloraRecord* floraRecordOf(const FloraPlacement& p) const;
    /// §4 paint stand age (phase 3.5): takes `withOverrides.floraStandAgeOverrides` as the applied recipe's override
    /// list (the host persists the recipe). Planning is memoized per call only, so nothing else needs clearing.
    void setFloraStandAgeOverrides(const WorldRecipe& withOverrides);
    /// forge-v2 recipe whose species table / map does not load, or whose margin is over the cap: NO flora (never a
    /// silent fall-back to other plants)
    bool floraOff() const { return m_floraOff; }
    /// the recipe's flora generator version differs from this build's kFloraGeneratorVersion (logged at apply)
    bool floraVersionMismatch() const { return m_floraVersionMismatch; }
    /// docs/TreeSystemPlan.md §3.9 test hook (Rig E): answer the planned water from `fn` instead of the adapter (empty =
    /// the adapter). The planner's water then comes only from here.
    void setPlannedWaterForTest(std::function<PlannedWaterColumn(int x, int z)> fn) { m_plannedWaterTest = std::move(fn); }
    /// The aquatic flora layer's index in planFlora (forge-v2 worlds whose species map declares one).
    static constexpr int kAquaticLayer = 64;
    /// The species table the world generates with (its recipe's snapshot; forge-v2 only, else null).
    const Core::VoxFound::FloraSpeciesTable* floraSpecies() const { return m_floraTable.get(); }
    /// §3.7: the planning margin around an area (m): the largest stem-to-crown reach at maxLifespan over the world's
    /// species (tree_growth.json margin_m, hard cap 32 m); 24 with no flora table.
    int floraMarginMeters() const;

    // Deterministically scatter biome-appropriate flora across a world-column rectangle
    // [colMinX,colMaxX] x [colMinZ,colMaxZ] (inclusive, world coords). `edgeInset` columns are
    // skipped at the rectangle border so footprints don't spill past a fixed region's edge.
    std::vector<FloraPlacement> planFlora(int colMinX, int colMinZ, int colMaxX, int colMaxZ,
                                          int edgeInset = 8, uint64_t layerMask = ~0ull);
    /// O65 (pm_chain720.txt): the same plan, asking `keepAt(x, z)` on a plant's jittered site BEFORE its column is
    /// sampled - exactly the placements of planFlora() for which keepAt holds, at a fraction of the cost when the
    /// caller will drop most of them (a far tile's ring thinning). Merge with main: `layerMask` as planFlora's.
    std::vector<FloraPlacement> planFlora(int colMinX, int colMinZ, int colMaxX, int colMaxZ, int edgeInset,
                                          const std::function<bool(int, int)>& keepAt, uint64_t layerMask = ~0ull);
    /// docs/TreeSystemPlan.md 2d.4: planFlora's `layerMask` -- bit L = layer L, bit 63 = the aquatic layer. Layers plan
    /// independently (a cell never reads another cell's result), so a mask only drops whole layers' plants.
    static constexpr int kLayerMaskAquaticBit = 63;
    /// The layers that can hold a far-visible plant (a tree / palm / succulent species, alive or dead, in any biome --
    /// items, forge-only additions and dead templates resolved): the far tier plans only these.
    uint64_t floraFarLayerMask() const;
    /// 2d.4: the far tier's water mode -- plannedWaterForBlock reads direct waterSpansForBlock sub-blocks instead of the
    /// memoized chunk tiles (nothing else computes water out there). Set only on FarTerrainMesher's private copy.
    void setFloraWaterDirect(bool on) { m_floraWaterDirect = on; }
    bool floraWaterDirect() const { return m_floraWaterDirect; }

    // A planned herd anchor: which animal rig, and the surface column it stands on. The
    // runtime FaunaSpawner turns these into wandering NPCs. Kept NPC-subsystem-agnostic so
    // WorldGenerator stays decoupled (same split as FloraPlacement/ObjectTemplateManager).
    struct FaunaPlacement {
        std::string animFile;       // animal rig to spawn (resources/animated_characters/*.anim)
        int worldX = 0;
        int surfaceY = 16;
        int worldZ = 0;
    };

    // Deterministically scatter biome-appropriate fauna anchors across a world-column rectangle
    // (same local-maximum Poisson planner as planFlora, but sparser and single-layer). Pure
    // function of (cell, seed) so a streamed chunk and a whole-region pass agree — the runtime
    // spawner can re-plan per chunk with no double-spawns.
    std::vector<FaunaPlacement> planFauna(int colMinX, int colMinZ, int colMaxX, int colMaxZ,
                                          int edgeInset = 0);

private:
    int m_warpInverseFailures = 0;   // M2d-4 (bake diagnostics)
    /// WaterCore.md 25.22: is world column (wx, wz) inside an order 1-2 channel band (the carve's band)? Pure - the warp and
    /// the channel query only, never another column's sample.
    bool inCreekBand(int wx, int wz) const;

    GenerationType generationType;
    uint32_t seed;
    TerrainParams terrainParams;
    DepthProfile depthProfile;
    std::vector<Biome> m_biomes;
    GenerationFunction customGenerator;

    // Layer 0 (docs/TerrainGenerationV2.md): low-frequency continental base + climate,
    // sampled+interpolated from a coarse grid. sampleColumn (Layer 1) reads the base
    // elevation from here and adds high-frequency ridged mountain detail on top. Held by
    // shared_ptr with a PURE source (captures seed/params by value) so the worker's
    // generator copy shares the same immutable, thread-safe model. Rebuilt whenever seed
    // or generation params change (ctor + applyRecipe).
    std::shared_ptr<CoarseWorldModel> m_coarse;
    void rebuildCoarseModel();

    // M1 World Sheet (v2 recipes). The macro sheet is immutable + shared; the pager is a shared,
    // internally synchronized LRU (one per recipe, process-wide), so a worker's generator copy
    // shares both (plan 13.1). Rebuilt inside rebuildCoarseModel when sheetMode is on.
    bool m_sheetMode = false;
    SheetParams m_sheetParams;
    std::shared_ptr<const MacroSheet> m_macroSheet;
    std::shared_ptr<MesoPager> m_mesoPager;
    void rebuildSheet();
    uint64_t m_layer0Epoch = 0;   // see layer0Epoch()

    // Optional Layer-0 override: an imported heightmap (P4). When set, rebuildCoarseModel
    // sources baseHeight/continentalness from it instead of noise, and skips the hydrology
    // bake. Immutable + shared_ptr → copy-safe for the streaming worker. See setHeightmapSource.
    std::shared_ptr<const MapCoarseData> m_mapSource;

    // Layer-0 hydrology baked over a BOUNDED region (docs/TerrainGenerationV2.md §P2): lake/sea
    // surface levels (m_hydro) and the river drainage network + Strahler-ordered channel geometry
    // (m_flow), computed ONCE per world build in rebuildCoarseModel over the FULL surface height
    // (coarse base + Layer-1 relief) so rivers sit in the rendered valleys. sampleColumn reads
    // m_flow->channelAt to carve riverbeds. Both are immutable plain-grid backings held by
    // shared_ptr with a PURE source, so the streaming worker's generator copy shares them safely
    // (like m_coarse). Columns outside the baked region get no water/rivers (infinite-world
    // partitioning is P5). Null for Flat / non-height-based types.
    std::shared_ptr<HydrologyMap>   m_hydro;
    std::shared_ptr<FlowField>      m_flow;
    std::shared_ptr<WaterBodyIndex> m_waterBodies;  // body identity riding the bake (Phase A)
    std::shared_ptr<BasinRimCorrector> m_rimCorrector;   // M2c: shared by every copy of this generator
    std::shared_ptr<const CoastField> m_coast;           // M2e-2: the signed shoreline distance (v2 only)
    std::shared_ptr<const CivPlan> m_civ;                // M3a: the continent-wide civ plan (v2 + civ)
    std::shared_ptr<const CorridorGraph> m_corridors;    // M4a: the continent corridor graph (v2 + civ)
    std::vector<WorldForgePlan::DemandEdge> m_boxDemand; // M4a: the corridor runs inside the box (pins + edge exits)
    std::vector<uint8_t> m_boxRealizedRoute;             // M4a: per corridor route, 1 = the box plan realizes it (else the macro stamp does, inside the box too)

    // WorldForge (docs/WorldForge.md): params come from the world recipe; the plan is baked
    // at the end of rebuildCoarseModel (after hydrology, which it consumes). NOT memoized
    // process-wide — the bake is cheap and its identity depends on biome tuning the hydro
    // key can't see (see WorldForgePlan::bake).
    WorldForgeParams m_worldForgeParams;
    bool m_creekCarve = false;   // 25.22: from the recipe (WorldRecipe::creekCarve)
    float m_runoffMmPerYear = 500.0f;   // M2e: from the recipe (WorldRecipe::runoffMmPerYear)
    bool m_carveDrainsBasins = false;   // 51.12: from the recipe (WorldRecipe::carveDrainsBasins); a bake input
    bool m_bakeFloodsTerrain = false;   // 51.13: from the recipe (WorldRecipe::bakeFloodsTerrain); a bake input
    int  m_bakeMinStride = 8;           // 51.13: from the recipe (WorldRecipe::bakeMinStride); a bake input, 1..128
    bool m_levelRivers = false;
    bool m_fallingRiverStage = false;   // 58.5: from the recipe (WorldRecipe::fallingRiverStage); terrain AND a bake input
    // 58.5: per flow cell, the falling stage along its segment (kStageSamples + 1 values, t = k / kStageSamples), empty for a
    // non-river cell; built once a bake right after the flow field (rides the hydro cache entry), immutable after
    std::shared_ptr<const std::vector<std::vector<float>>> m_stageProfile;
    static constexpr int kStageSamples = 32;   // 4 m apart on a 128 m segment
    void buildStageProfiles();         // 51.14: from the recipe (WorldRecipe::levelRivers); terrain AND a bake input
    // 51.13: the SHORE GUARANTEE is live - set once a bake with bakeFloodsTerrain is in place, false while one is being made (the
    // bake samples the terrain WITHOUT it; its worker copies are made while it is false).
    bool m_shoreLip = false;
    double m_bakeSeconds = 0.0;         // 51.13: the last fresh bake's wall time (0 on a cache hit)
    // 51.17: a fresh bake's phases, wall seconds: the flow field, the cell minima, the flood, the drain, the body index (0 on a hit)
    double m_bakePhase[5] = {0, 0, 0, 0, 0};
    std::string m_bakeStorePath;            // 51.17
    BakeStoreStats m_bakeStoreStats;        // 51.17
    // 51.12: the carved river's water surface (min over the cell's order >= 3 columns), NO_WATER if none - the drain's exit.
    float carvedRiverSurfaceInCell(int cell);   // 25.22: from the recipe (WorldRecipe::creekCarve)
    std::shared_ptr<const WorldForgePlan> m_worldForge;
    /// M6-8a (pm_chain671.txt): per-site masks of the cells generation plants no tree on (the map's parcels and
    /// ways), baked on first query from the generator's fields and SHARED by the generator's copies.
    std::shared_ptr<struct SiteFloraMasks> m_siteFloraMasks;
    bool siteFloraGated(int wx, int wz);
    bool siteTerraceAt(int wx, int wz, int& targetY);   ///< M6-8b-1: the terrace level generation emits at this column
    bool siteWayAt(int wx, int wz, int& benchY);        ///< M6-8c: the way's cube-level bench at this column
public:
    /// M6-8c (pm_chain739.txt, second attempt): the top cube of this column as generation would emit it WITHOUT the
    /// way bench (terraces kept; a creek bed's shelf read as its top cube) - what the realizer plans its paving on.
    int topCubeBeforeWaysAt(int wx, int wz);
    bool wayGateOn() const;
    int wayBenchAt(int wx, int wz);   ///< the planned bench (top cube y) at this column, INT_MIN where the plan has none (diagnostic)
    /// Stage 1: the terrace level generation emits at this column (the site ground gate ON), INT_MIN where it emits
    /// none - the realizer's terrace unit leaves such a column as generated, as it leaves a way's bench
    int terraceTargetAt(int wx, int wz) { int y = 0; return siteTerraceAt(wx, wz, y) ? y : INT_MIN; }
private:
    std::function<bool(int, int, int&)> m_testTerraceAt;   ///< see setTerraceForTest
    /// O65: set for the span of ONE planFlora(..., keepAt) call on THIS object and cleared after it. A generator object
    /// is used by one thread at a time (each streaming / far worker owns its copy): two threads calling planFlora on
    /// the same object, a nested call, or a copy made while it is set are not supported.
    const std::function<bool(int, int)>* m_floraKeepAt = nullptr;
    void bakeWorldForgePlan();

    // Fine-pond registry cache (Phase B), FIFO-capped like the column cache.
    std::unordered_map<uint64_t, std::shared_ptr<const std::vector<StoredFinePond>>> m_finePondCache;
    std::vector<uint64_t> m_finePondCacheOrder;
    static constexpr size_t kFinePondCacheMax = 256;

    // The continentalness → base-elevation shaping spline (docs/TerrainGenerationV2.md §2a): the
    // "how tall" art-direction curve, decoupled from the "how mountainous" noise. Default is a
    // smoothstep ramp from the ocean/shelf floor to the high-interior plateau (behavior-identical to
    // the old hardcoded continentalBase); a world recipe may override the control points to reshape
    // coastlines/plateaus without recompiling. Captured BY VALUE into the coarse-model source, so it
    // is safe under the streaming worker's generator copy.
    Spline m_continentalHeightSpline;

    // Generation implementations
    bool generateRandom(const glm::ivec3& chunkCoord, const glm::ivec3& localPos);
    bool generatePerlin(const glm::ivec3& chunkCoord, const glm::ivec3& localPos);
    bool generateFlat(const glm::ivec3& chunkCoord, const glm::ivec3& localPos);
    bool generateMountains(const glm::ivec3& chunkCoord, const glm::ivec3& localPos);
    bool generateCaves(const glm::ivec3& chunkCoord, const glm::ivec3& localPos);
    bool generateCity(const glm::ivec3& chunkCoord, const glm::ivec3& localPos);

    // Column-first pipeline (height-based types: Perlin/Flat/Mountains/Caves)
    bool isHeightBased() const;
    ColumnSample sampleColumn(int worldX, int worldZ);   // surface height + climate + blended biome

    // Per-column-chunk memo of the 32x32 sampleColumn results. Every vertical band of a
    // column stack needs the SAME 1024 samples — without the memo, a 5-band stack paid
    // the (dominant) column-sampling cost 5x per (x,z). Per-instance (each streaming
    // worker owns a private generator copy), so no locking. Invalidated at the coarse
    // rebuild points (applyRecipe / setGenerationType / setHeightmapSource / loadBiomes);
    // direct getTerrainParams() mutation is NOT tracked — recipe flows go through
    // applyRecipe, which clears it.
    std::shared_ptr<const std::vector<ColumnSample>> columnsForChunk(const glm::ivec2& colChunk);

    // Per-chunk-column water spans (docs/archive/Water.md §2 layer 1), memoized like columnsForChunk and
    // for the same reason: every vertical chunk of a column stack clips the SAME 32x32 span set,
    // so the flood + margin sampling runs once per (x,z) chunk column, not once per chunk.
    // 1024 dense entries, index = x*32 + z (matches ColumnSample order); has[i] == 0 -> dry.
    struct ChunkColumnSpans {
        std::vector<WaterSpan> spans;   // world-space Y
        std::vector<uint8_t>   has;
        std::vector<uint8_t>   flowing; // docs/TreeSystemPlan.md §3.9: a carved river column (x*32 + z, as the rest)
    };
    std::shared_ptr<const ChunkColumnSpans> waterSpansForChunkColumn(const glm::ivec2& colChunk);
public:
    /// F7.18: the memoized column spans for Phyxel::waterSpansForChunk (core/WaterSpansForChunk.h).
    std::shared_ptr<const ChunkColumnSpans> waterColumnSpans(const glm::ivec2& c) { return waterSpansForChunkColumn(c); }
private:
    // WaterCore 51.4 S3 step 2: the far skin reads a never-loaded chunk column's water through this (WaterSkinSource.h)
    friend void generatedWaterRuns(WorldGenerator& gen, const glm::ivec2& colChunk, std::vector<Core::Water::ColumnRuns>& out);

public:
    // Diagnostics for the LRU caches (ColumnCacheTest.ACopiedGeneratorOwnsItsCacheIterators): the entry counts, and
    // whether every map entry's LRU iterator points at a node of THIS generator's own list holding its own key.
    size_t columnCacheSize() const;
    size_t surfaceCacheSize() const;
    bool cachesSelfConsistent() const;
private:

    void clearColumnCache() {
        m_lru.columnCache.clear(); m_lru.columnLru.clear();
        m_lru.surfaceCache.clear(); m_lru.surfaceLru.clear();
        // Spans derive from the same terrain + bake the column samples do — one lifetime.
        m_waterSpanCache.clear(); m_waterSpanCacheOrder.clear();
    }

    // M1e (measured 2026-10-20, m1e_cpu_profile_summary.json): the streaming workers sampled 32
    // FRESH column blocks per generated chunk — the water-span batch's padded 19x19-block
    // neighbourhood through a 512-entry FIFO under the camera-priority wanted order evicted the hot
    // centre first, and that thrash was ~100 of the ~145 ms per chunk. Two fixes: the column cache
    // is LRU, and the neighbourhood consumers (water spans, fine ponds) read a COMPACT per-block
    // surface record (surfaceY / riverOrder / channelDepth, ~9 KB vs ~100 KB of ColumnSample) from
    // a larger LRU that holds the whole padded streaming neighbourhood. ColumnCacheTest pins the
    // fresh-block count per chunk.
    struct SurfaceBlock {
        int32_t surfaceY[1024];      // index = x*32 + z (ColumnSample order)
        float   channelDepth[1024];
        int8_t  riverOrder[1024];
        uint8_t carved[1024];        // M2b-2: carved-river class (the river span rule)
        float   riverStage[1024];    // 51.14 (merge): the carved river's level stage, -1e30 where none (ColumnSample::riverStage)
        float   groundHeight[1024];  // WaterCore §60 (merge): the 1/8 m terrain's ground (graded ? gradedHeight : bedHeight)
    };
    std::shared_ptr<const SurfaceBlock> surfaceBlockForChunk(const glm::ivec2& colChunk);
    // ~1024 samples/entry (~64-80 KB); FIFO eviction.
    //
    // ⚑SIZED BY THE WATER BLOCK'S PADDED AREA, NOT BY FEEL. waterSpansForBlock pads a request by
    // kWaterExtentSteps on every side and then resolves that whole area THROUGH this cache; if one
    // padded area does not fit, FIFO evicts entries the same scan is about to ask for again and the
    // amortization the design leans on collapses into constant recomputation.
    //
    // 128 was correct at margin 48 (a chunk padded to 128x128 spans 5x5 = 25 chunk columns). The
    // 48->256 correctness fix (kWaterExtentSteps, WorldGenerator.cpp) grew that to 544x544 = 18x18
    // = 324 columns WITHOUT resizing this, so every water block thrashed a 128-entry cache. 512
    // holds a padded area with headroom (~40 MB). A static_assert in waterSpansForBlock now fails
    // the build if the extent is raised past what this can hold, so it cannot break silently twice.
    static constexpr size_t kColumnCacheMax = 512;    // LRU since 2026-10-20 (was FIFO)
    using ColumnCacheEntry = std::pair<std::shared_ptr<const std::vector<ColumnSample>>, std::list<uint64_t>::iterator>;
    // (the map and its LRU list live in m_lru below - a cache is NOT copied with the generator)
    // The compact surface LRU: 2048 blocks x ~9 KB = ~18 MB per generator instance, enough for the
    // 17x17 streamed columns padded by kWaterExtentSteps (33x33 = 1089 blocks) with headroom.
    static constexpr size_t kSurfaceCacheMax = 2048;
    using SurfaceCacheEntry = std::pair<std::shared_ptr<const SurfaceBlock>, std::list<uint64_t>::iterator>;
    // The two LRU caches. Each map entry holds an ITERATOR into its list, so a member-wise copy would carry
    // iterators into the SOURCE generator's lists: the streaming workers' generators are copies of the live one
    // (ChunkManager's snapshot), and a worker touching a copied entry spliced the live generator's list from
    // another thread (the Release editor's access violation of 2026-11-10, crashes/crash_20261110_103834.txt:
    // list::splice <- surfaceBlockForChunk <- generateChunk <- genWorkerLoop). A cache is not state: a COPY starts
    // with EMPTY caches; a move keeps them (list nodes and map values move with their owners).
    struct LruCaches {
        std::unordered_map<uint64_t, ColumnCacheEntry> columnCache;
        std::list<uint64_t> columnLru;                // front = most recently used
        std::unordered_map<uint64_t, SurfaceCacheEntry> surfaceCache;
        std::list<uint64_t> surfaceLru;
        LruCaches() = default;
        LruCaches(const LruCaches&) {}
        LruCaches& operator=(const LruCaches& o) {
            if (this != &o) { columnCache.clear(); columnLru.clear(); surfaceCache.clear(); surfaceLru.clear(); }
            return *this;
        }
        LruCaches(LruCaches&&) = default;
        LruCaches& operator=(LruCaches&&) = default;
    };
    LruCaches m_lru;
    std::unordered_map<uint64_t, std::shared_ptr<const ChunkColumnSpans>> m_waterSpanCache;
    std::vector<uint64_t> m_waterSpanCacheOrder;
    // Layer-1 ridged mountain relief at a column. `continentalness` is passed in (the caller already
    // sampled the coarse model) so we don't re-sample it here — the slope pass calls this per-neighbor.
    float surfaceVariationFor(int worldX, int worldZ, float continentalness);
    void initDefaultBiomes();
    std::string materialForColumn(int worldY, const ColumnSample& col) const;

    // Flora placement candidate grid (world columns per cell). Plants are decided per-cell by
    // an order-independent local-maxima test so a single chunk and a whole region agree.
    static constexpr int kFloraGrid = 3;
    // Plan one plant for a candidate cell in a given flora layer (0 = the biome's flat flora
    // fields; 1+ index into Biome::extraFloraLayers). Each layer places independently.
    bool floraCellLayer(int cellX, int cellZ, int layerIdx, FloraPlacement& out);
    // forge-v2 planning (docs/TreeSystemPlan.md §3.5, defined in voxfound/FloraPlan.cpp): species pick, stand age and
    // the SYMMETRIC age-dependent spacing; the same physical gates as pool (floraSiteGated).
    bool floraCellLayerForge(int cellX, int cellZ, int layerIdx, FloraPlacement& out);
    // The physical surface gates shared by both planners: true = no plant on this column (sea / lake bed, Stone cliff,
    // alpine Snow, carved river bed, WorldForge road + shoulder).
    bool floraSiteGated(int jx, int jz, const ColumnSample& col);
    void makeFloraRecipe(WorldRecipe& r) const;          // voxfound/FloraPlan.cpp
    void applyFloraRecipe(const WorldRecipe& r);
    bool m_floraForgeV2 = false;
    bool m_floraRegrowth = true;
    double m_floraG = 0.0;   // §3.4 growth counter (setFloraGrowthG)
    std::shared_ptr<const Core::VoxFound::FloraRecordIndex> m_floraRecords;   // §3.3 (setFloraRecords)
    bool m_floraWaterDirect = false;   // 2d.4 (setFloraWaterDirect)
    bool m_floraOff = false;
    bool m_floraVersionMismatch = false;
    bool m_floraApplied = false;      // applyFloraRecipe ran: makeRecipe mirrors THIS world's flora pin, never the files
    std::shared_ptr<const WorldRecipe> m_floraAppliedRecipe; // its flora fields (generator, regrowth, growth, snapshots, version)
    // forge-v2 ground footprint gate: river / road / water / seabed (the stem column's full gate is floraSiteGated)
    bool floraFootprintGated(int x, int z);
    std::function<PlannedWaterColumn(int, int)> m_plannedWaterTest;
    PlannedWaterColumn plannedWaterAt(int x, int z);   // the planning window's block (memo), else a one-column block
    std::shared_ptr<const Core::VoxFound::FloraSpeciesTable> m_floraTable;   // forge-v2 (the recipe's snapshot)
    std::shared_ptr<const FloraSpeciesMapData> m_floraMap;              // forge-v2 template -> species map
    std::string m_floraResourceDir = "resources";   // where loadBiomes found biomes.json (tree_growth.json beside it)

    // Plan one fauna herd anchor for a candidate cell (fauna-salted local-maxima test on the
    // shared kFloraGrid, using the biome's faunaSpacing/faunaDensity/fauna pool).
    bool faunaCell(int cellX, int cellZ, FaunaPlacement& out);

    // Material selection based on world position and terrain context (City/Random fallback)
    std::string getMaterialForPosition(const glm::ivec3& worldPos, float surfaceHeight) const;
    
    // Noise functions
    float perlinNoise3D(float x, float y, float z, int octaves, float persistence, float lacunarity);
    float noise3D(float x, float y, float z);
    float fade(float t);
    float lerp(float a, float b, float t);
    float grad(int hash, float x, float y, float z);
    
    // Utility functions
    int hash(int x, int y, int z);
};

} // namespace Phyxel
