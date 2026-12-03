#pragma once
// M6-9a (docs/evidence/worldforge_v2/m3c_chains/pm_chain785.txt): the lazy realizer's HOST for a game that is not
// the editor. Owns the main-thread job queue and the realizer; answers the four test-API commands with the editor's
// shapes; loads and saves the world's placed objects and locations. No window, no device: a standalone's runtime owns
// one, and a headless test can.
#include <functional>
#include <memory>
#include <string>

#include <nlohmann/json.hpp>
#include <glm/glm.hpp>

#include "core/MainThreadJobs.h"
#include "core/SettlementBuildService.h"
#include "core/WorldForgeBuildService.h"

namespace Phyxel {
class ChunkManager;
class WorldGenerator;
class ObjectTemplateManager;
namespace Core {
class PlacedObjectManager;
class LocationRegistry;

class WorldForgeRuntimeHost {
public:
    struct Parts {
        ChunkManager* chunkManager = nullptr;
        ObjectTemplateManager* templates = nullptr;
        PlacedObjectManager* placedObjects = nullptr;
        LocationRegistry* locations = nullptr;
        /// the generator carrying the applied plan; null = chunkManager->getStreamingGenerator() (asked each time -
        /// a world switch recreates it)
        std::function<WorldGenerator*()> generator;
        /// whatever else the game can give a settlement build (npcs, lights, item props); the four above are set by the host
        SettlementBuildService::Deps extras;
        /// the light store's removal (the pair of extras.addPointLight): a refused lazy site's point lights are handed
        /// back through it. Null = the game has no light store in reach; a refused site that made lights then says so
        /// loudly ("lights_not_removed", the realizer's warning). The 33rd audit: this host used to set none at all.
        std::function<bool(int lightId)> removePointLight;
    };
    explicit WorldForgeRuntimeHost(Parts parts);
    ~WorldForgeRuntimeHost();
    WorldForgeRuntimeHost(const WorldForgeRuntimeHost&) = delete;
    WorldForgeRuntimeHost& operator=(const WorldForgeRuntimeHost&) = delete;

    /// placed objects from the world's database and locations from its meta (the editor's load path). False = no storage.
    bool loadWorldRecords();
    bool saveWorldRecords();

    /// {"enabled": bool, "margin_u"?, "sample_stride"?} - the editor's handler: enabled again = the SAME realizer
    nlohmann::json setLazy(const nlohmann::json& params);
    void resetLazy();            ///< before any world swap, and first at teardown
    bool lazyOn() const { return m_lazy != nullptr; }
    int lazyBuilds() const { return m_lazyBuilds; }   ///< how many realizers this host has made (a world swap makes another)
    void tick();                 ///< once per frame, main thread: the job queue, then the realizer

    /// "worldforge_lazy" | "worldforge_focus" | "worldforge_status" | "list_placed_objects". False = not one of mine.
    bool handle(const std::string& action, const nlohmann::json& params, nlohmann::json& r);

    MainThreadJobs& jobs() { return m_jobs; }

    /// pm_chain789.txt, ported in the rehearsal merge: an order-free sum over every SOLID 1/8 m voxel of the cubes in
    /// [min, max] (world CUBES, inclusive) - the voxel's world coordinates and its material name - with the count
    /// ("voxels") and how much of the box is resident. The same code answers in the editor and in a game, so two
    /// builds of one site can be compared by their VOXELS. (The keys cubes / subcubes / microcubes are gone.)
    /// REHEARSAL-DIAG: `diag` (optional, the request's own params) adds, when it carries "by_material": true, a
    /// "by_material" object {name: {"count", "sum"}} and, when it carries "cells": {"limit": N, "material": name?},
    /// the first N solid voxels of the box as [x, y, z, name] ("cells") with the number matched ("cells_matched").
    static nlohmann::json voxelSum(ChunkManager& cm, const glm::ivec3& mn, const glm::ivec3& mx, const nlohmann::json& diag = nlohmann::json());

private:
    WorldGenerator* generator() const;
    Parts m_parts;
    MainThreadJobs m_jobs;
    std::unique_ptr<WorldForgeLazyRealizer> m_lazy;   // declared after the queue: destroyed before it
    WorldGenerator* m_lazyGenerator = nullptr;        // pm_chain797: the generator m_lazy was built on
    int m_lazyBuilds = 0;
    nlohmann::json m_lazyParams;                      // ... and the settings it was switched on with
};

}  // namespace Core
}  // namespace Phyxel
