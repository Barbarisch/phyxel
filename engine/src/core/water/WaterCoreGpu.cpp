// WaterCoreGpu — docs/WaterCore.md §15.11, slice 3 (fills, device-local, one submission per call); §26.6 P2a (bricks).
#include "core/water/WaterCoreGpu.h"
#include "core/water/WaterSurfaceMesh.h"   // SurfaceColumn (the surface buffer layout)
#include "solver_shared.h"                  // 31: the pressure windows' budgets (DebrisShared)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <thread>

namespace Phyxel { namespace Core { namespace Water {

namespace {
constexpr int32_t kFrozenBit = 0x40000000;   // 26.31: water_core.glsl WC_FROZEN_BIT

const char* kKernelFiles[WaterCoreGpu::KernelCount] = {
    "wc_fill_advect.comp.spv", "wc_vel_advect.comp.spv", "wc_vel_advect.comp.spv", "wc_vel_advect.comp.spv",
    "wc_face_ops.comp.spv", "wc_face_ops.comp.spv", "wc_face_ops.comp.spv",
    "wc_column_ops.comp.spv", "wc_classify.comp.spv", "wc_rbgs.comp.spv",
    "wc_extrap.comp.spv", "wc_extrap.comp.spv", "wc_extrap.comp.spv", "wc_reduce.comp.spv", "wc_sources.comp.spv", "wc_surface.comp.spv", "wc_surface_readback.comp.spv",
    "wc_bricks.comp.spv", "wc_momentum.comp.spv", "wc_tall.comp.spv", "wc_rbgs_line.comp.spv", "wc_surface_mesh.comp.spv", "wc_body_pressure.comp.spv", "wc_mg.comp.spv", "wc_boundary.comp.spv"};
// every kernel ends with the Bricks buffer (26.6: water_core.glsl's WC_BRICKS_BINDING); FillAdvect 8 -> 9 with it
// (26.5's outflow scratch at 7); Surface = f, occ, surf, u, w, solid (+ bricks); 20 (M1): + solid on FillAdvect, FaceOps,
// ColumnOps, Classify, Surface
const uint32_t kKernelBindings[WaterCoreGpu::KernelCount] = {10, 5, 5, 5, 10, 10, 10, 13, 14, 7, 10, 10, 10, 12, 5, 13, 4, 6, 7, 7, 6, 13, 9, 14, 10};   // 66 L11: SurfaceMesh binding 12 is the per-column rest top; 66 L8: FaceOps / Classify read the seed-floor barrier; 66 L6: ColumnOps + levelDelta + fPrev + exact seed surface; Surface + changed-frozen list
constexpr int kOutSlots = 8;   // vec4 slots: 0 cells (ke, maxDeltaF, mass), 1-3 max speed per lattice, 4 residual max, 5 residue sum
constexpr int kB = 8;          // 26.6: cells per brick edge along x and z (26.17: the height is the volume's, Volume::by)
constexpr int kGround = 1;     // 26.18: the GROUND sentinel slot (slot 0 is the absent brick: dry air)
constexpr int kFirstSlot = 2;  // 26.18: the first slot a real brick can take
constexpr int kCounters = 6;   // Bricks[counterOff + k]: 0 flux into absent, 1 sentinel dirty, 2-5 the over-full carry (26.32); = water_core.glsl WC_COUNTERS
int floorMod(int v, int n) { return ((v % n) + n) % n; }
int32_t packedTallHeight(const WaterCoreGpu::Volume& vol, size_t c) {
    const int H = vol.tallH[c];
    float frac = 0.0f;
    if (H > 1 && vol.seedFloor.mapped) {
        const float floor = static_cast<const float*>(vol.seedFloor.mapped)[c];
        const float base = static_cast<float>(vol.spec.origin.y + vol.tallY - H + 1) * vol.spec.h;
        if (floor != 0.0f) frac = std::clamp((floor - base) / vol.spec.h, 0.0f, 1.0f);
    }
    const uint32_t q = static_cast<uint32_t>(std::lround(frac * 65535.0f));
    return static_cast<int32_t>((q << 16) | (static_cast<uint32_t>(H) & 0xffffu));
}
// 39.10: [0, n) split into `threads` contiguous ranges, f(lo, hi) on each, joined before returning. Callers pass work whose
// ranges write disjoint slots, so the result is the same for any count.
template <class F> void forRanges(int n, int threads, F&& f) {
    const int workers = std::max(1, std::min(threads, n));
    if (workers == 1) { if (n > 0) f(0, n); return; }
    std::vector<std::thread> pool;
    for (int i = 1; i < workers; ++i) pool.emplace_back([&f, n, i, workers] { f(n * i / workers, n * (i + 1) / workers); });
    f(0, n / workers);
    for (auto& t : pool) t.join();
}
} // namespace

WaterCoreGpu::~WaterCoreGpu() { shutdown(); }

bool WaterCoreGpu::init(VkDevice device, VkPhysicalDevice physical, VkQueue queue, uint32_t queueFamily,
                        const std::string& shaderDir, std::string* err) {
    return initAsync(device, physical, queue, queueFamily, queueFamily, VK_NULL_HANDLE, shaderDir, err);
}

bool WaterCoreGpu::initAsync(VkDevice device, VkPhysicalDevice physical, VkQueue queue, uint32_t queueFamily,
                             uint32_t graphicsQueueFamily, VkSemaphore graphicsTimeline,
                             const std::string& shaderDir, std::string* err) {
    m_device = device; m_physical = physical; m_queue = queue; m_queueFamily = queueFamily;
    m_graphicsQueueFamily = graphicsQueueFamily; m_graphicsTimeline = graphicsTimeline; m_shaderDir = shaderDir;
    m_getCalibratedTimestamps = reinterpret_cast<PFN_vkGetCalibratedTimestampsEXT>(
        vkGetDeviceProcAddr(device, "vkGetCalibratedTimestampsEXT"));
    VkCommandPoolCreateInfo pci{}; pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.queueFamilyIndex = queueFamily; pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    if (vkCreateCommandPool(device, &pci, nullptr, &m_pool) != VK_SUCCESS) { if (err) *err = "vkCreateCommandPool failed"; m_pool = VK_NULL_HANDLE; return false; }
    VkFenceCreateInfo fci{}; fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(device, &fci, nullptr, &m_fence) != VK_SUCCESS) { if (err) *err = "vkCreateFence failed"; return false; }
    if (graphicsTimeline != VK_NULL_HANDLE && graphicsQueueFamily != queueFamily) {
        VkSemaphoreTypeCreateInfo ti{}; ti.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
        ti.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE; ti.initialValue = 0;
        VkSemaphoreCreateInfo si{}; si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO; si.pNext = &ti;
        if (vkCreateSemaphore(device, &si, nullptr, &m_waterTimeline) != VK_SUCCESS) {
            if (err) *err = "vkCreateSemaphore failed for water timeline";
            return false;
        }
    }
    return true;
}

void WaterCoreGpu::shutdown() {
    if (m_device == VK_NULL_HANDLE) return;
    flushPending();   // 58.3
    vkDeviceWaitIdle(m_device);
    for (Volume* v : std::vector<Volume*>(m_volumes)) destroyVolume(v);
    for (auto& [h, set] : m_kept) for (Buffer& b : set.bufs) destroyBuffer(b);   // L3 (41)
    m_kept.clear();
    for (auto& [h, p] : m_keptPending) {   // device idle above: pending clear commands are now reclaimable
        if (p.clearCmd) vkFreeCommandBuffers(m_device, m_pool, 1, &p.clearCmd);
        if (p.clearFence) vkDestroyFence(m_device, p.clearFence, nullptr);
        for (Buffer& b : p.set.bufs) destroyBuffer(b);
    }   // 58.3
    m_keptPending.clear();
    pumpRelease(-1.0);
    for (auto& spare : m_pipeSpare) { for (auto& p : spare) p->cleanup(); spare.clear(); }   // 39
    for (Buffer& b : m_pwTest) destroyBuffer(b);   // 31 TEST
    if (m_waterTimeline) vkDestroySemaphore(m_device, m_waterTimeline, nullptr);
    if (m_fence) vkDestroyFence(m_device, m_fence, nullptr);
    if (m_pool) vkDestroyCommandPool(m_device, m_pool, nullptr);
    m_waterTimeline = VK_NULL_HANDLE; m_fence = VK_NULL_HANDLE; m_pool = VK_NULL_HANDLE; m_device = VK_NULL_HANDLE;
}

uint32_t WaterCoreGpu::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(m_physical, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((typeFilter & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) return i;
    return UINT32_MAX;
}

bool WaterCoreGpu::createBuffer(Buffer& b, VkDeviceSize bytes, bool hostVisible, std::string* err, bool clearHost) {
    if (m_adopting) {   // L3 (41): the smallest kept buffer of the same kind that holds the size asked
        const VkDeviceSize want = std::max<VkDeviceSize>(bytes, 16);
        auto& kb = m_adopting->bufs;
        size_t best = kb.size();
        for (size_t i = 0; i < kb.size(); ++i)
            if ((kb[i].mapped != nullptr) == hostVisible && kb[i].made >= want && (best == kb.size() || kb[i].made < kb[best].made)) best = i;
        if (best < kb.size()) {
            b = kb[best]; kb.erase(kb.begin() + static_cast<long>(best));
            b.bytes = want;   // every binding, fill and copy sees the size asked, as on a new buffer of that size
            const bool alreadyZero = b.zeroed >= b.bytes;
            // cleared as a new one is: host memory zeroed here (as below), device memory by createVolume's zero fill
            // 58 item 1: the part pumpKeptClear has not cleared yet, only
            if (b.mapped) { if (b.zeroed < b.bytes) std::memset(static_cast<char*>(b.mapped) + b.zeroed, 0, static_cast<size_t>(b.bytes - b.zeroed)); }
            else m_adoptedDevice.push_back(&b);
            // A cold pending set clears both kinds over its preparation frames.  A set kept
            // from an old volume deliberately has zeroed == 0 and is still cleared here/create.
            b.zeroed = (b.mapped || alreadyZero) ? b.bytes : 0;
            ++m_keptStats.buffersAdopted;
            return true;
        }
    }
    ++m_keptStats.buffersAllocated;
    b.bytes = std::max<VkDeviceSize>(bytes, 16);
    VkBufferCreateInfo bi{}; bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = b.bytes; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;   // 29 S1: + indirect (the mesh's draw args)
    const uint32_t families[2] = {m_queueFamily, m_graphicsQueueFamily};
    if (m_waterTimeline != VK_NULL_HANDLE && m_queueFamily != m_graphicsQueueFamily) {
        bi.sharingMode = VK_SHARING_MODE_CONCURRENT;
        bi.queueFamilyIndexCount = 2;
        bi.pQueueFamilyIndices = families;
    } else bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &bi, nullptr, &b.buf) != VK_SUCCESS) { if (err) *err = "vkCreateBuffer failed for " + std::to_string(b.bytes) + " bytes"; return false; }
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(m_device, b.buf, &mr);
    VkMemoryAllocateInfo ai{}; ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = mr.size;
    const VkMemoryPropertyFlags want = hostVisible ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    // 26.12: host memory the CPU READS back (staging: surface, births, stats, downloads) is CACHED when the device offers it -
    // reading uncached (write-combined) memory cost 5 ms for the creek's surface list and most of a 257 ms download
    ai.memoryTypeIndex = hostVisible ? findMemoryType(mr.memoryTypeBits, want | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) : UINT32_MAX;
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = findMemoryType(mr.memoryTypeBits, want);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(m_device, &ai, nullptr, &b.mem) != VK_SUCCESS) {
        // the §15.11 refusal: the byte count is in the message, the failure never reaches a dispatch
        if (err) *err = "cannot allocate " + std::to_string(mr.size) + " bytes of " + (hostVisible ? "host-visible" : "device-local") + " memory for a WaterCore GPU volume";
        vkDestroyBuffer(m_device, b.buf, nullptr); b.buf = VK_NULL_HANDLE; return false;
    }
    vkBindBufferMemory(m_device, b.buf, b.mem, 0);
    b.made = b.bytes; b.held = mr.size;
    if (hostVisible) { vkMapMemory(m_device, b.mem, 0, b.bytes, 0, &b.mapped); if (clearHost) std::memset(b.mapped, 0, static_cast<size_t>(b.bytes)); b.zeroed = clearHost ? b.made : 0; }
    return true;
}

void WaterCoreGpu::destroyBuffer(Buffer& b) {
    if (b.mapped) vkUnmapMemory(m_device, b.mem);
    if (b.buf) vkDestroyBuffer(m_device, b.buf, nullptr);
    if (b.mem) vkFreeMemory(m_device, b.mem, nullptr);
    b = Buffer{};
}

bool WaterCoreGpu::createPipelines(Volume& vol, std::string* err) {
    for (int k = 0; k < KernelCount; ++k) {
        if (!m_pipeSpare[k].empty()) {   // 39: a destroyed volume's - bindPipelines below rewrites every binding
            vol.pipes[k] = std::move(m_pipeSpare[k].back()); m_pipeSpare[k].pop_back(); ++m_pipesReused;
            continue;
        }
        ++m_pipesBuilt;
        auto pipe = std::make_unique<Vulkan::ComputePipeline>();
        const uint32_t sets = (k >= ExtrapU && k <= ExtrapW) ? 4u : (k == BodyPressure ? static_cast<uint32_t>(WaterFrameSync::kFrameSlots) : 1u);
        if (!pipe->create(m_device, m_shaderDir + "/" + kKernelFiles[k], kKernelBindings[k], sizeof(WcPush), sets)) {
            if (err) *err = std::string("failed to create pipeline ") + kKernelFiles[k] + " from " + m_shaderDir; return false;
        }
        vol.pipes[k] = std::move(pipe);
    }
    bindPipelines(vol);
    return true;
}

void WaterCoreGpu::setPressureWindowTargets(uint32_t frameSlot, VkBuffer wins, VkDeviceSize winsBytes,
                                            VkBuffer data, VkDeviceSize dataBytes, VkBuffer of, VkDeviceSize ofBytes) {
    const size_t slot = frameSlot % WaterFrameSync::kFrameSlots;
    m_pwWins[slot] = Buffer{}; m_pwWins[slot].buf = wins; m_pwWins[slot].bytes = winsBytes;
    m_pwData[slot] = Buffer{}; m_pwData[slot].buf = data; m_pwData[slot].bytes = dataBytes;
    m_pwOf[slot] = Buffer{};   m_pwOf[slot].buf = of;     m_pwOf[slot].bytes = ofBytes;
    for (Volume* v : m_volumes) { settle(*v); bindPipelines(*v); }   // nothing in flight reads the old descriptors
}

bool WaterCoreGpu::makePressureTargetsForTest(std::string* err) {
    const VkDeviceSize b[3] = {static_cast<VkDeviceSize>(DebrisShared::MAX_PRESSURE_WINDOWS) * 48, static_cast<VkDeviceSize>(DebrisShared::PRESSURE_WINDOW_FLOATS) * 4, 65536 * 4};
    for (int i = 0; i < 3; ++i) if (!m_pwTest[i].buf && !createBuffer(m_pwTest[i], b[i], true, err)) return false;
    for (uint32_t slot = 0; slot < WaterFrameSync::kFrameSlots; ++slot)
        setPressureWindowTargets(slot, m_pwTest[0].buf, b[0], m_pwTest[1].buf, b[1], m_pwTest[2].buf, b[2]);
    return true;
}

bool WaterCoreGpu::readPressureWindowForTest(uint32_t k, int32_t origin[4], int32_t dims[4], float meta[4], std::vector<float>& map) const {
    if (!m_pwTest[0].mapped || k >= DebrisShared::MAX_PRESSURE_WINDOWS) return false;
    vkDeviceWaitIdle(m_device);
    const char* w = static_cast<const char*>(m_pwTest[0].mapped) + k * 48;
    std::memcpy(origin, w, 16); std::memcpy(dims, w + 16, 16); std::memcpy(meta, w + 32, 16);
    const size_t n = static_cast<size_t>(dims[0]) * dims[1] * dims[2];
    if (n == 0 || static_cast<size_t>(dims[3]) + n > DebrisShared::PRESSURE_WINDOW_FLOATS) return false;
    map.resize(n);
    std::memcpy(map.data(), static_cast<const float*>(m_pwTest[1].mapped) + dims[3], n * 4);
    return true;
}

void WaterCoreGpu::bindPipelines(Volume& vol) {
    auto bindAll = [](Vulkan::ComputePipeline& p, std::initializer_list<const Buffer*> bufs) {
        uint32_t i = 0; for (const Buffer* b : bufs) { p.bindBuffer(i++, b->buf, b->bytes); } p.updateDescriptors();
    };
    const Buffer* br = &vol.bricks;
    if (!vol.discBuf.buf) { std::string e; if (createBuffer(vol.discBuf, (1 + kMaxDisturbances) * 16, true, &e)) std::memset(vol.discBuf.mapped, 0, vol.discBuf.bytes); }   // 51 S1
    bindAll(*vol.pipes[FillAdvect], {&vol.f, &vol.fOrig, &vol.u, &vol.v, &vol.w, &vol.occ, &vol.solid, &vol.res, br, &vol.fLo});   // res: 26.5's scratch (the projection rewrites it later in the substep)
    bindAll(*vol.pipes[VelAdvectU], {&vol.uOld, &vol.vOld, &vol.wOld, &vol.u, br});
    bindAll(*vol.pipes[VelAdvectV], {&vol.uOld, &vol.vOld, &vol.wOld, &vol.v, br});
    bindAll(*vol.pipes[VelAdvectW], {&vol.uOld, &vol.vOld, &vol.wOld, &vol.w, br});
    bindAll(*vol.pipes[FaceOpsU],   {&vol.f, &vol.occ, &vol.u, &vol.p, &vol.liq, &vol.solid, br, &vol.pg, &vol.discBuf, &vol.seedFloor});   // 50.6d: + pg; 51 S1: + disturbance centres; 66 L8: seed floor
    bindAll(*vol.pipes[FaceOpsV],   {&vol.f, &vol.occ, &vol.v, &vol.p, &vol.liq, &vol.solid, br, &vol.pg, &vol.discBuf, &vol.seedFloor});
    bindAll(*vol.pipes[FaceOpsW],   {&vol.f, &vol.occ, &vol.w, &vol.p, &vol.liq, &vol.solid, br, &vol.pg, &vol.discBuf, &vol.seedFloor});
    bindAll(*vol.pipes[ColumnOps],  {&vol.f, &vol.occ, &vol.u, &vol.v, &vol.w, &vol.dropped, &vol.solid, &vol.births, br, &vol.fLo,
                                     vol.levelDelta.buf ? &vol.levelDelta : &vol.dropped, &vol.fPrev, &vol.seedFloor});   // 21: + births; 26.10: + fLo; 51.11: - deposit; 66 L6: level delta, rest baseline, exact seeded bottom
    bindAll(*vol.pipes[Surface],    {&vol.f, &vol.occ, &vol.surf, &vol.u, &vol.w, &vol.solid, br, &vol.births, &vol.birthsPacked, &vol.lists, &vol.surfDense, &vol.solidTopD,
                                     vol.levelDelta.buf ? &vol.levelDelta : &vol.dropped});   // Phase F (+ u, w: E2; + solid: 20; 26.11: packed lists; 29 S1: dense field; 66: moved frozen columns)
    bindAll(*vol.pipes[SurfaceReadback], {&vol.surf, &vol.birthsPacked, &vol.lists, &vol.staging});   // counted sparse lists -> host staging
    // 29 S1: bindings 6 / 7 are the test expansion's (expandSurfaceForTest rebinds them); otherwise placeholders
    bindSurfaceOutput(vol);
    bindAll(*vol.pipes[Classify],   {&vol.f, &vol.occ, &vol.u, &vol.v, &vol.w, &vol.src, &vol.liq, &vol.diag, &vol.rhs, &vol.p, &vol.solid, br, &vol.pg, &vol.seedFloor});   // 50.6d: + pg; 66 L8: recorded partial bottom is supported water, not a buried void
    {   // 31: the debris solver's window buffers (placeholders - this volume's own request buffer - until they are set; nothing dispatches then)
        Vulkan::ComputePipeline& p = *vol.pipes[BodyPressure];
        const Buffer* common[] = {&vol.p, br, &vol.surfDense, &vol.winReq};
        for (uint32_t set = 0; set < WaterFrameSync::kFrameSlots; ++set) {
            for (uint32_t i = 0; i < 4; ++i) p.bindBufferInSet(set, i, common[i]->buf, common[i]->bytes);
            const bool t = m_pwWins[set].buf != VK_NULL_HANDLE;
            const Buffer* out[] = {t ? &m_pwWins[set] : &vol.winReq, t ? &m_pwData[set] : &vol.winReq,
                                   t ? &m_pwOf[set] : &vol.winReq, &vol.solid, &vol.occ};
            for (uint32_t i = 0; i < 5; ++i) p.bindBufferInSet(set, 4 + i, out[i]->buf, out[i]->bytes);
        }
        p.updateDescriptors();
    }
    bindAll(*vol.pipes[Rbgs],       {&vol.liq, &vol.diag, &vol.rhs, &vol.p, &vol.res, br, &vol.pg});   // 50.6d: + pg (mode 3 writes p = pg + d)
    {   // 26.11: four descriptor sets per lattice instead of 33 buffer copies a substep - the layers ping-pong between A and B by set,
        // the masks read the lattice itself, and the finish writes the lattice in place (each thread reads its own orig = lattice
        // entry before writing it; orig and valOut alias one buffer, so the compiler keeps that order). Results are bit-identical.
        const Buffer* lat[3] = {&vol.u, &vol.v, &vol.w};
        for (int L = 0; L < 3; ++L) {
            Vulkan::ComputePipeline& p = *vol.pipes[ExtrapU + L];
            //                      val          known         valOut       knownOut
            const Buffer* sets[4][4] = {{lat[L],      &vol.knownA, &vol.valB,  &vol.knownB},    // 0 masks: lattice -> B
                                        {&vol.valB,   &vol.knownB, &vol.valA,  &vol.knownA},    // 1 a layer B -> A
                                        {&vol.valA,   &vol.knownA, &vol.valB,  &vol.knownB},    // 2 a layer A -> B
                                        {&vol.valA,   &vol.knownA, lat[L],     &vol.knownB}};   // 3 finish: A -> the lattice
            for (uint32_t s = 0; s < 4; ++s) {
                const Buffer* b[10] = {&vol.f, &vol.occ, sets[s][0], sets[s][1], sets[s][2], sets[s][3], &vol.first, &vol.keep, lat[L], br};
                for (uint32_t i = 0; i < 10; ++i) p.bindBufferInSet(s, i, b[i]->buf, b[i]->bytes);
            }
            p.updateDescriptors();
        }
    }
    bindAll(*vol.pipes[Reduce],  {&vol.f, &vol.fPrev, &vol.u, &vol.v, &vol.w, &vol.part, &vol.out, &vol.part2, &vol.res, &vol.dropped, br, vol.unitMap.buf ? &vol.unitMap : &vol.part2});   // 27.23 W1e: + the kept unit map (dense: unused, part2 stands in)
    bindAll(*vol.pipes[Sources], {&vol.f, &vol.occ, &vol.src, &vol.sources, br});
    // 54.2: the prescribed-surface columns (a placeholder - the sources buffer - until setBoundaries makes the list; nothing dispatches then)
    bindAll(*vol.pipes[Boundary], {&vol.f, &vol.occ, &vol.u, &vol.v, &vol.w, &vol.fLo, vol.bnd.buf ? &vol.bnd : &vol.sources, br, &vol.liq, &vol.src});
    bindAll(*vol.pipes[Momentum], {&vol.f, &vol.occ, &vol.u, &vol.v, &vol.w, br, &vol.momentum});   // 26.26
    bindAll(*vol.pipes[Bricks],  {&vol.f, &vol.u, &vol.v, &vol.w, &vol.p, br});
    bindAll(*vol.pipes[Tall],    {&vol.f, &vol.fLo, &vol.u, &vol.v, &vol.w, br, &vol.fPrev});   // 27.22 (27.22f: + fPrev)
    bindAll(*vol.pipes[RbgsLine], {&vol.liq, &vol.diag, &vol.rhs, &vol.p, &vol.res, br});   // 28
    {   // 50.7: MGPCG - r z s q are scratch idle during the projection (valA / valB the extrapolation's, uOld / vOld the velocity
        // advection's); the coarse buffers once ensureMg made them
        const bool mg = vol.mgCoef.buf != VK_NULL_HANDLE;
        bindAll(*vol.pipes[Mg], {&vol.liq, &vol.diag, &vol.rhs, &vol.p, &vol.valA, &vol.valB, &vol.uOld, &vol.vOld,
                                 mg ? &vol.mgCoef : &vol.res, mg ? &vol.mgX : &vol.res, mg ? &vol.mgB : &vol.res, mg ? &vol.mgInfo : &vol.res, mg ? &vol.mgScal : &vol.res, br});
    }
}

void WaterCoreGpu::bindSurfaceOutput(Volume& vol) {
    const int slot = std::clamp(vol.surfaceWriteSlot, 0, Volume::kSurfaceOutputSlots - 1);
    Vulkan::ComputePipeline& p = *vol.pipes[SurfaceMesh];
    const Buffer* bufs[] = {&vol.surfDense, &vol.meshCorners[slot], &vol.meshMeta[slot], &vol.meshList[slot], &vol.meshArgs[slot], &vol.bricks,
                            &vol.meshList[slot], &vol.meshArgs[slot], &vol.solidTopD, &vol.colAgg, &vol.motionRef, &vol.motionOut, &vol.surfaceRestTop};
    for (uint32_t i = 0; i < static_cast<uint32_t>(std::size(bufs)); ++i) p.bindBuffer(i, bufs[i]->buf, bufs[i]->bytes);
    p.updateDescriptors();
}

WaterCoreGpu::Volume* WaterCoreGpu::createVolume(const WaterGrid& g, std::string* err, const BrickOptions& bricks) {
    Volume* vol = createVolume(g.spec(), err, bricks);
    if (!vol) return nullptr;
    upload(*vol, g);
    if (vol->unstoredM3 > 0.0) {   // 26.6: a capacity smaller than the water itself is refused, never a silent drop
        if (err) *err = "the brick capacity (" + std::to_string(vol->capacity - 1) + ") cannot hold this water: "
                        + std::to_string(vol->unstoredM3) + " m^3 would not be stored";
        destroyVolume(vol);
        return nullptr;
    }
    return vol;
}

// 58.3: createVolume's layout (the brick box, capacity, table and staging offsets) - shared with beginKeptAlloc, so a kept set built
// ahead holds exactly the buffers a volume of that spec asks for
bool WaterCoreGpu::layoutVolume(Volume* vol, const GridSpec& spec, const BrickOptions& opts, std::string* err) const {
    vol->spec = spec;
    const size_t nx = static_cast<size_t>(spec.dims.x), ny = static_cast<size_t>(spec.dims.y), nz = static_cast<size_t>(spec.dims.z);
    vol->dCells = nx * ny * nz; vol->dNu = (nx + 1) * ny * nz; vol->dNv = nx * (ny + 1) * nz; vol->dNw = nx * ny * (nz + 1);
    vol->dColumns = nx * nz;
    vol->bricked = true;   // 26.6: every volume is bricked (the dense layout served only the FLIP kernels, removed 58.13)
    if (vol->bricked) {
        vol->sparse = opts.sparse; vol->freezeForTest = opts.freezeForTest;
        vol->groundOn = opts.sparse && (opts.ground < 0 ? s_groundBricks : opts.ground != 0); vol->groundAsAir = opts.groundAsAirForTest;
        // 26.17: bricks 8 x by x 8 - a flat brick follows shallow water (and the bed under it) closer than a cube
        const int height = opts.height > 0 ? opts.height : s_brickHeight;
        if (height != 2 && height != 4 && height != 8) { if (err) *err = "brick height " + std::to_string(height) + " is not 2, 4 or 8 (26.17)"; return false; }
        vol->by = height; vol->bly = height == 2 ? 1 : (height == 4 ? 2 : 3); vol->bc = static_cast<size_t>(64 * height);
        vol->o = glm::ivec3(floorMod(spec.origin.x, kB), floorMod(spec.origin.y, vol->by), floorMod(spec.origin.z, kB));
        // the brick box covers every cell: q = local + o in [0, n + o). A box's upper wall faces (lattice index n) lie in the
        // next brick when n + o is a multiple of 8 - absent, so they read 0, which a wall face always is (the dense grid
        // forced them to 0 every substep). An extra layer of bricks to hold them stepped 27 bricks for a 16^3 box (13,824
        // cells for 4,096) - measured 2026-10-13.
        vol->bn = (spec.dims + vol->o + vol->bs() - glm::ivec3(1)) / vol->bs();
        vol->nuy = static_cast<size_t>((spec.dims.y + (vol->o.y & 1) + 1) / 2);   // the reductions' unit map (x 8, y 2, z 8)
        vol->mapCount = static_cast<size_t>(vol->bn.x) * vol->bn.y * vol->bn.z;
        if (vol->mapCount > kMaxMapEntries || vol->bn.x > 1023 || vol->bn.y > 1023 || vol->bn.z > 1023) {
            // the 15.11 refusal shape: the reason AND the byte count (the brick map alone, and every brick of the box stored)
            const unsigned long long mapBytes = static_cast<unsigned long long>(vol->mapCount) * 4ull;
            const unsigned long long fullBytes = static_cast<unsigned long long>(vol->mapCount) * vol->bc * 100ull;   // ~25 floats a cell
            if (err) *err = "a bricked WaterCore volume's brick box holds at most " + std::to_string(kMaxMapEntries) + " bricks and 1023 a side ("
                            + std::to_string(vol->bn.x) + " x " + std::to_string(vol->bn.y) + " x " + std::to_string(vol->bn.z) + " requested: a "
                            + std::to_string(mapBytes) + " bytes map, " + std::to_string(fullBytes) + " bytes with every brick stored; world scale is 26.3 P5)";
            return false;
        }
        // slot 0 = the absent brick, slot 1 = ground (26.18). 27.23 W1d.1: a sparse volume with no fixed capacity starts with kInitialSlots
        // and grows with its water (it reserved a slot for every brick of its box: ~123 B of GPU memory per cell of the box, measured)
        vol->growable = opts.sparse && opts.capacity == 0;
        // L3 (41): initialSlots starts a growable volume larger (a kept set's size), the count it would have grown to
        const size_t first = vol->growable && opts.initialSlots > kFirstSlot ? opts.initialSlots - kFirstSlot : kInitialSlots;
        vol->capacity = kFirstSlot + (opts.capacity > 0 ? std::min(opts.capacity, vol->mapCount) : (vol->growable ? std::min(first, vol->mapCount) : vol->mapCount));
        vol->colCap = static_cast<size_t>(vol->bn.x) * vol->bn.z;
        vol->cells = vol->capacity * vol->bc; vol->nu = vol->nv = vol->nw = vol->cells;
        vol->columns = vol->colCap * 64;
        vol->slotTableOff = vol->mapCount; vol->colTableOff = vol->slotTableOff + vol->capacity;
        vol->counterOff = vol->colTableOff + vol->colCap; vol->infoOff = vol->counterOff + kCounters;
        vol->brickInts = vol->infoOff + 2 * vol->capacity;   // two water records per slot (any water, liquid)
        vol->tallOff = vol->brickInts; vol->brickInts += vol->dColumns;   // 27.22: one tall height per dense column (0 / 1 = an ordinary cell)
        vol->brickInts += vol->colCap;   // 50.6f: the settle flags, one per brick column, right after the heights (water_core.glsl settleAt)
        vol->map.assign(vol->mapCount, 0); vol->slotBrick.assign(vol->capacity, -1); vol->colEntries.clear();
    } else {
        vol->cells = vol->dCells; vol->nu = vol->dNu; vol->nv = vol->dNv; vol->nw = vol->dNw; vol->columns = vol->dColumns;
        vol->brickInts = 4;
    }
    vol->latticeMax = std::max({vol->nu, vol->nv, vol->nw});
    // partials: two per 256-wide group (26.17: mode 0 folds per 128-cell unit), and the bricked unit map they are gathered into
    vol->groups = std::max(2 * ((std::max({vol->cells, vol->latticeMax, vol->columns}) + 255) / 256),
                           static_cast<size_t>(vol->bn.x) * vol->nuy * static_cast<size_t>(vol->bn.z)) + 1;
    const VkDeviceSize F4 = sizeof(float);
    // staging: [f | u | v | w | occ | src | out | p | sources | surf | solid | births | bricks] (51.11: - deposit)
    vol->offU = vol->cells * F4; vol->offV = vol->offU + vol->nu * F4; vol->offW = vol->offV + vol->nv * F4;
    vol->offOcc = vol->offW + vol->nw * F4; vol->offSrc = vol->offOcc + vol->cells * 4; vol->offOut = vol->offSrc + vol->cells * F4;
    vol->offP = vol->offOut + kOutSlots * 16; vol->offSources = vol->offP + vol->cells * F4;
    vol->offSurf = vol->offSources + kMaxSources * sizeof(GpuSource);
    vol->offSolid = vol->offSurf + 64 + vol->columns * (32 + sizeof(Core::Water::SurfaceColumn));   // 26.11: [counts | pad | one-run | multi-run]
    vol->offBirths = vol->offSolid + vol->cells * 16;
    vol->offBricks = vol->offBirths + vol->columns * 32;
    vol->stagingEnd = vol->offBricks + vol->brickInts * 4;
    vol->meshListCap = vol->bricked ? static_cast<uint32_t>(vol->dColumns * 4) : 0u;
    return true;
}

// 58.3: every buffer a volume of this layout asks for, in createVolume's order (beginKeptAlloc builds the same list ahead)
std::vector<WaterCoreGpu::BufSpec> WaterCoreGpu::bufferSpecs(Volume* vol) const {
    const VkDeviceSize F4 = sizeof(float);
    std::vector<BufSpec> s;
    s.push_back({&vol->f, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->fLo, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->fOrig, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->fPrev, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->u, static_cast<VkDeviceSize>(vol->nu * F4), false});
    s.push_back({&vol->v, static_cast<VkDeviceSize>(vol->nv * F4), false});
    s.push_back({&vol->w, static_cast<VkDeviceSize>(vol->nw * F4), false});
    s.push_back({&vol->uOld, static_cast<VkDeviceSize>(vol->nu * F4), false});
    s.push_back({&vol->vOld, static_cast<VkDeviceSize>(vol->nv * F4), false});
    s.push_back({&vol->wOld, static_cast<VkDeviceSize>(vol->nw * F4), false});
    s.push_back({&vol->occ, static_cast<VkDeviceSize>(vol->cells * 4), false});
    s.push_back({&vol->src, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->liq, static_cast<VkDeviceSize>(vol->cells * 4), false});
    s.push_back({&vol->diag, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->rhs, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->p, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->pg, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->res, static_cast<VkDeviceSize>(vol->cells * F4), false});
    s.push_back({&vol->valA, static_cast<VkDeviceSize>(vol->latticeMax * F4), false});
    s.push_back({&vol->valB, static_cast<VkDeviceSize>(vol->latticeMax * F4), false});
    s.push_back({&vol->knownA, static_cast<VkDeviceSize>(vol->latticeMax * 4), false});
    s.push_back({&vol->knownB, static_cast<VkDeviceSize>(vol->latticeMax * 4), false});
    s.push_back({&vol->first, static_cast<VkDeviceSize>(vol->latticeMax * 4), false});
    s.push_back({&vol->keep, static_cast<VkDeviceSize>(vol->latticeMax * 4), false});
    s.push_back({&vol->dropped, static_cast<VkDeviceSize>(vol->columns * F4), false});
    s.push_back({&vol->part, static_cast<VkDeviceSize>(vol->groups * 16), false});
    s.push_back({&vol->part2, static_cast<VkDeviceSize>(vol->groups * 16), false});
    s.push_back({&vol->out, static_cast<VkDeviceSize>(kOutSlots * 16), false});
    s.push_back({&vol->sources, static_cast<VkDeviceSize>(kMaxSources * sizeof(GpuSource)), false});
    s.push_back({&vol->surf, static_cast<VkDeviceSize>(vol->columns * (32 + sizeof(Core::Water::SurfaceColumn))), false});
    s.push_back({&vol->solid, static_cast<VkDeviceSize>(vol->cells * 16), false});
    s.push_back({&vol->births, static_cast<VkDeviceSize>(vol->columns * 32), false});
    s.push_back({&vol->birthsPacked, static_cast<VkDeviceSize>(vol->columns * 32), false});
    s.push_back({&vol->lists, static_cast<VkDeviceSize>(16), false});
    s.push_back({&vol->bricks, static_cast<VkDeviceSize>(vol->brickInts * 4), false});
    s.push_back({&vol->momentum, static_cast<VkDeviceSize>(kMaxMomentum * 32), true});
    if (vol->bricked) s.push_back({&vol->unitMap, static_cast<VkDeviceSize>(std::max<size_t>(1, static_cast<size_t>(vol->bn.x) * vol->nuy * static_cast<size_t>(vol->bn.z)) * 16), false});
    if (vol->bricked) s.push_back({&vol->levelDelta, static_cast<VkDeviceSize>(std::max<size_t>(1, vol->dColumns) * sizeof(float)), true});
    s.push_back({&vol->seedFloor, static_cast<VkDeviceSize>(std::max<size_t>(1, vol->dColumns) * sizeof(float)), true});
    s.push_back({&vol->surfDense, static_cast<VkDeviceSize>(vol->dColumns * sizeof(Core::Water::SurfaceColumn)), false});
    s.push_back({&vol->solidTopD, static_cast<VkDeviceSize>(vol->dColumns * 4), false});
    s.push_back({&vol->surfaceRestTop, static_cast<VkDeviceSize>(std::max<size_t>(1, vol->dColumns) * sizeof(float)), true});
    for (int slot = 0; slot < Volume::kSurfaceOutputSlots; ++slot) {
        s.push_back({&vol->surfDraw[slot], static_cast<VkDeviceSize>(vol->dColumns * sizeof(Core::Water::SurfaceColumn)), false});
        s.push_back({&vol->meshCorners[slot], static_cast<VkDeviceSize>((vol->bricked ? vol->dColumns : 1) * 64), false});
        s.push_back({&vol->meshMeta[slot], static_cast<VkDeviceSize>((vol->bricked ? vol->dColumns : 1) * 4), false});
        s.push_back({&vol->meshList[slot], static_cast<VkDeviceSize>((vol->bricked ? vol->dColumns * 4 : 1) * 4), false});
        s.push_back({&vol->meshArgs[slot], static_cast<VkDeviceSize>(32), false});
    }
    s.push_back({&vol->meshArgsHost, static_cast<VkDeviceSize>(32), true});
    s.push_back({&vol->colAgg, static_cast<VkDeviceSize>((vol->bricked ? static_cast<size_t>(vol->bn.x) * vol->bn.z : 1) * 8), false});
    s.push_back({&vol->motionRef, static_cast<VkDeviceSize>((vol->bricked ? vol->dColumns : 1) * 4), false});
    s.push_back({&vol->motionOut, static_cast<VkDeviceSize>(64), false});
    s.push_back({&vol->motionOutHost, static_cast<VkDeviceSize>(64), true});
    s.push_back({&vol->winReq, static_cast<VkDeviceSize>(static_cast<VkDeviceSize>(DebrisShared::MAX_PRESSURE_WINDOWS) * sizeof(PressureWindowReq)), true});
    if (vol->bricked) s.push_back({&vol->surfUp, static_cast<VkDeviceSize>(vol->dColumns * (sizeof(Core::Water::SurfaceColumn) + 4)), true});
    s.push_back({&vol->staging, static_cast<VkDeviceSize>(vol->stagingEnd), true});
    (void)F4;
    return s;
}

WaterCoreGpu::Volume* WaterCoreGpu::createVolume(const GridSpec& spec, std::string* err, const BrickOptions& opts) {
    if (!ready()) { if (err) *err = "WaterCoreGpu not initialised"; return nullptr; }
    auto vol = std::make_unique<Volume>();
    if (!layoutVolume(vol.get(), spec, opts, err)) return nullptr;
    using CClock = std::chrono::steady_clock;   // 39: the parts' times (m_lastCreateSplit)
    auto cms = [](CClock::time_point a, CClock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto ct0 = CClock::now();
    m_adoptedDevice.clear();
    if (opts.adoptKept) {   // L3 (41): the buffers below come from the kept set where one fits
        auto it = m_kept.find(opts.adoptKept);
        if (it != m_kept.end()) { m_adopting = &it->second; ++m_keptStats.adopted; }
    }
    bool ok = true;
    for (const BufSpec& b : bufferSpecs(vol.get())) { ok = createBuffer(*b.buf, b.bytes, b.host, err); if (!ok) break; }
    { static uint64_t s_serial = 0; vol->serial = ++s_serial; }
    if (m_adopting) {   // L3 (41): what the volume did not take is given up (freed by pumpRelease); the set is gone
        for (Buffer& b : m_adopting->bufs) m_releaseQueue.push_back(b);
        m_adopting = nullptr;
        m_kept.erase(opts.adoptKept);
    }
    const auto ct1 = CClock::now();
    const long reused0 = m_pipesReused;
    if (!ok || !createPipelines(*vol, err)) { Volume* raw = vol.release(); destroyVolume(raw); return nullptr; }
    const auto ct2 = CClock::now();
    {   // every buffer starts all zero: no body, every rule exactly as before; 26.6: the absent brick (slot 0) reads as dry
        // air in EVERY buffer, scratch included (the extrapolation reads its neighbours' known flags there)
        // L3 (41): + part, part2, out, sources, motionOut - a new buffer's contents are undefined in Vulkan and a kept one holds its last
        // life's, so every device buffer starts zero (WaterKeptMemory pins a kept wake equal to a fresh one)
        auto adopted = [&](const Buffer* b) { return std::find(m_adoptedDevice.begin(), m_adoptedDevice.end(), b) != m_adoptedDevice.end(); };
        std::vector<Buffer*> initial = {&vol->f, &vol->fOrig, &vol->fPrev, &vol->u, &vol->v, &vol->w, &vol->uOld, &vol->vOld, &vol->wOld, &vol->occ, &vol->src, &vol->liq,
                                        &vol->diag, &vol->rhs, &vol->p, &vol->pg, &vol->res, &vol->valA, &vol->valB, &vol->knownA, &vol->knownB, &vol->first, &vol->keep,
                                        &vol->dropped, &vol->surf, &vol->solid, &vol->births, &vol->bricks, &vol->fLo, &vol->birthsPacked, &vol->lists, &vol->unitMap, &vol->levelDelta, &vol->seedFloor,
                                        &vol->surfDense, &vol->solidTopD, &vol->surfaceRestTop, &vol->colAgg,
                                        &vol->part, &vol->part2, &vol->out, &vol->sources, &vol->motionOut};
        for (int slot = 0; slot < Volume::kSurfaceOutputSlots; ++slot) {
            initial.push_back(&vol->surfDraw[slot]); initial.push_back(&vol->meshCorners[slot]); initial.push_back(&vol->meshMeta[slot]);
            initial.push_back(&vol->meshList[slot]); initial.push_back(&vol->meshArgs[slot]);
        }
        const bool needsSubmit = std::any_of(initial.begin(), initial.end(), [&](Buffer* b) {
            return b->buf && b->zeroed < b->bytes && !(s_keptSkipsClearForTest && adopted(b));
        });
        if (needsSubmit) {
            VkCommandBuffer cmd = beginCommands();
            for (Buffer* b : initial)
                if (b->buf && b->zeroed < b->bytes && !(s_keptSkipsClearForTest && adopted(b))) vkCmdFillBuffer(cmd, b->buf, 0, b->bytes, 0);
            {   // 29 S1: the extras draw - vertexCount 6, instanceCount (counted each call), firstVertex 0, firstInstance 1 (the vertex shader's
                // "this is the list" mark). uploadSubmit repeats this for a pre-cleared create that skips this submission.
                const uint32_t args[4] = {6u, 0u, 0u, 1u};
                VkMemoryBarrier mb{}; mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER; mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
                for (Buffer& a : vol->meshArgs) vkCmdUpdateBuffer(cmd, a.buf, 0, sizeof(args), args);
                if (vol->motionRef.buf) vkCmdFillBuffer(cmd, vol->motionRef.buf, 0, vol->motionRef.bytes, 0x7FC00000u);   // 29 S2: no reference (NaN)
            }
            if (vol->bricked && !vol->groundAsAir) vkCmdFillBuffer(cmd, vol->occ.buf, kGround * vol->bc * 4, vol->bc * 4, 1u);   // 26.18: the ground sentinel: Solid
            submitAndWait(cmd);
        }
        m_adoptedDevice.clear();
    }
    const auto ct3 = CClock::now();
    if (vol->bricked && !vol->sparse) {   // dense: every brick of the box is kept from the start
        std::vector<char> all(vol->mapCount, 1);
        applyResidency(*vol, all);
        writeTablesToStaging(*vol);
        VkCommandBuffer cmd = beginCommands();
        copy(cmd, vol->staging, vol->bricks, vol->counterOff * 4, vol->offBricks);
        submitAndWait(cmd);
        vol->lastAllocated = 0;
    }
    {   int pipes = 0; for (const auto& pp : vol->pipes) if (pp) ++pipes;
        m_lastCreateSplit = {cms(ct0, ct1), cms(ct1, ct2), cms(ct2, ct3), cms(ct3, CClock::now()), pipes, static_cast<int>(m_pipesReused - reused0)}; }
    Volume* raw = vol.release();
    m_volumes.push_back(raw);
    return raw;
}

void WaterCoreGpu::destroyVolume(Volume* vol, bool paced) {
    if (!vol) return;
    flushPending();   // 58.3
    using DClock = std::chrono::steady_clock;   // 57.8 step 0: the destroy split by part (destroy.* host laps)
    auto dms = [](DClock::time_point a, DClock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto d0 = DClock::now();
    settle(*vol);   // 26.16: its call in flight collected (and its command buffer freed)
    const auto d1 = DClock::now();
    vkDeviceWaitIdle(m_device);
    uploadSubmitReady(*vol);   // an asynchronously prepared patch may be cancelled before adoption
    const auto d2 = DClock::now();
    for (size_t k = 0; k < vol->pipes.size(); ++k) {   // 39: kept for the next volume (the device is idle: no set is in use)
        auto& p = vol->pipes[k];
        if (!p) continue;
        if (m_pipeSpare[k].size() < kPipeSpareSets) m_pipeSpare[k].push_back(std::move(p));
        else { p->cleanup(); p.reset(); }
    }
    if (vol->tsPool) vkDestroyQueryPool(m_device, vol->tsPool, nullptr);
    if (vol->callTs) vkDestroyQueryPool(m_device, vol->callTs, nullptr);
    if (vol->callFence) vkDestroyFence(m_device, vol->callFence, nullptr);
    const auto d3 = DClock::now();
    for (Buffer* b : {&vol->mgCoef, &vol->mgX, &vol->mgB, &vol->mgInfo, &vol->mgScal, &vol->discBuf, &vol->bnd}) {   // 50.7 / 51 / 54.2 (not in allBuffers: never kept)
        if (paced && b->buf) { m_releaseQueue.push_back(*b); *b = Buffer{}; } else destroyBuffer(*b); }
    for (Buffer* b : allBuffers(*vol)) { if (paced && b->buf) { m_releaseQueue.push_back(*b); *b = Buffer{}; } else destroyBuffer(*b); }
    const auto d4 = DClock::now();
    m_volumes.erase(std::remove(m_volumes.begin(), m_volumes.end(), vol), m_volumes.end());
    delete vol;
    WaterHostProfile::add("destroy.0 settle", dms(d0, d1)); WaterHostProfile::add("destroy.1 device idle", dms(d1, d2));
    WaterHostProfile::add("destroy.2 pipes + pools", dms(d2, d3)); WaterHostProfile::add("destroy.3 buffer frees", dms(d3, d4));
}

int WaterCoreGpu::keepVolume(Volume* vol) {
    if (!vol) return 0;
    flushPending();   // 58.3
    if (vol->bnd.buf) { settle(*vol); destroyBuffer(vol->bnd); }   // 54.2: a kept volume keeps no boundary list
    vol->boundaryCount = 0; vol->hostBoundaries.clear(); vol->boundaryCells.clear();
    if (!vol->sparse || !vol->growable) { destroyVolume(vol); return 0; }
    settle(*vol);   // as destroyVolume: the call in flight collected, then the device idle - no kept buffer is in use
    vkDeviceWaitIdle(m_device);
    uploadSubmitReady(*vol);
    for (size_t k = 0; k < vol->pipes.size(); ++k) {
        auto& p = vol->pipes[k];
        if (!p) continue;
        if (m_pipeSpare[k].size() < kPipeSpareSets) m_pipeSpare[k].push_back(std::move(p));
        else { p->cleanup(); p.reset(); }
    }
    if (vol->tsPool) vkDestroyQueryPool(m_device, vol->tsPool, nullptr);
    if (vol->callTs) vkDestroyQueryPool(m_device, vol->callTs, nullptr);
    if (vol->callFence) vkDestroyFence(m_device, vol->callFence, nullptr);
    for (Buffer* b : {&vol->mgCoef, &vol->mgX, &vol->mgB, &vol->mgInfo, &vol->mgScal, &vol->discBuf}) {   // 50.7 / 51: rebuilt on demand, never kept
        if (b->buf) { m_releaseQueue.push_back(*b); *b = Buffer{}; } }   // 58 item 1: queued for pumpRelease (the device is idle above)
    KeptSet set; set.slots = vol->capacity;
    for (Buffer* b : allBuffers(*vol)) if (b->buf) { b->zeroed = 0; set.bufs.push_back(*b); *b = Buffer{}; }   // 58: stale until cleared
    m_volumes.erase(std::remove(m_volumes.begin(), m_volumes.end(), vol), m_volumes.end());
    delete vol;
    const int h = m_nextKept++;
    m_kept.emplace(h, std::move(set));
    ++m_keptStats.kept;
    return h;
}

int WaterCoreGpu::beginKeptAlloc(const GridSpec& spec, const BrickOptions& opts, std::string* err) {
    if (!ready()) { if (err) *err = "WaterCoreGpu not initialised"; return 0; }
    Volume tmp;   // the layout only (no device object): the sizes createVolume would ask for
    if (!layoutVolume(&tmp, spec, opts, err)) return 0;
    PendingKept p;
    p.set.slots = tmp.capacity;
    for (const BufSpec& b : bufferSpecs(&tmp)) p.todo.push_back({b.bytes, b.host});
    std::reverse(p.todo.begin(), p.todo.end());   // taken from the back, in createVolume's order
    const int h = m_nextKept++;
    m_keptPending.emplace(h, std::move(p));
    return h;
}

int WaterCoreGpu::stepKeptAlloc(int handle, double budgetMs, std::string* err) {
    auto it = m_keptPending.find(handle);
    if (it == m_keptPending.end()) return m_kept.count(handle) ? 0 : -1;
    using AClock = std::chrono::steady_clock;
    const auto t0 = AClock::now();
    auto spent = [&]() { return std::chrono::duration<double, std::milli>(AClock::now() - t0).count(); };
    PendingKept& p = it->second;
    // A device clear is queued behind rendering and polled here. Waiting for this
    // fence made a nominal 0.2 ms clear block the live RiverCarve frame for 34 ms.
    if (p.clearFence) {
        const VkResult status = vkGetFenceStatus(m_device, p.clearFence);
        if (status == VK_SUCCESS) {
            vkFreeCommandBuffers(m_device, m_pool, 1, &p.clearCmd);
            vkDestroyFence(m_device, p.clearFence, nullptr);
            p.clearCmd = VK_NULL_HANDLE; p.clearFence = VK_NULL_HANDLE;
        } else if (status != VK_NOT_READY) {
            if (err) *err = "pending water-buffer clear fence failed: " + std::to_string(static_cast<int>(status));
            return -1;
        }
    }
    bool any = false;
    while (!p.todo.empty() && (!any || spent() < budgetMs)) {
        Buffer b;
        if (!createBuffer(b, p.todo.back().first, p.todo.back().second, err, false)) {   // host memory: cleared below, paced
            if (p.clearFence) {
                vkWaitForFences(m_device, 1, &p.clearFence, VK_TRUE, UINT64_MAX);
                vkFreeCommandBuffers(m_device, m_pool, 1, &p.clearCmd);
                vkDestroyFence(m_device, p.clearFence, nullptr);
            }
            for (Buffer& x : p.set.bufs) m_releaseQueue.push_back(x);
            m_keptPending.erase(it);
            return -1;
        }
        p.set.bufs.push_back(b); p.todo.pop_back(); any = true;
    }
    // Both memory kinds are cleared ahead.  Before device clearing was paced here,
    // createVolume adopted all of the buffers but issued one whole-set fill and waited
    // 30+ ms just before a RiverCarve impact.  One bounded device batch per call keeps
    // that same initialization inside the falling body's preparation lead.
    const VkDeviceSize kSlice = 8u << 20;
    size_t dirty = 0;
    for (Buffer& b : p.set.bufs) {
        while (b.mapped && b.zeroed < b.made && spent() < budgetMs) {
            const VkDeviceSize len = std::min(kSlice, b.made - b.zeroed);
            std::memset(static_cast<char*>(b.mapped) + b.zeroed, 0, static_cast<size_t>(len));
            b.zeroed += len;
        }
    }
    if (!p.clearFence && !m_pendingCmd && spent() < budgetMs) {
        // The production generated-lake set is about 1.2 GB. 512 MB lets its clears
        // overlap the pipeline/occupancy frames and leaves at most a few clear-only
        // frames, so the tile seeds still fit in the measured 30-frame fall.
        constexpr VkDeviceSize kDeviceBatch = 512u << 20;
        VkDeviceSize left = kDeviceBatch;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        std::vector<std::pair<Buffer*, VkDeviceSize>> advanced;
        for (Buffer& b : p.set.bufs) {
            if (b.mapped || b.zeroed >= b.made || left == 0) continue;
            const VkDeviceSize len = std::min(left, b.made - b.zeroed);
            if (!cmd) cmd = beginCommands();
            vkCmdFillBuffer(cmd, b.buf, b.zeroed, len, 0);
            advanced.push_back({&b, len}); left -= len;
        }
        if (cmd) {
            vkEndCommandBuffer(cmd);
            VkFenceCreateInfo fi{}; fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            if (vkCreateFence(m_device, &fi, nullptr, &p.clearFence) != VK_SUCCESS) {
                vkFreeCommandBuffers(m_device, m_pool, 1, &cmd);
                if (err) *err = "vkCreateFence failed for pending water-buffer clear";
                return -1;
            }
            VkSubmitInfo si{}; si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
            const VkResult sub = vkQueueSubmit(m_queue, 1, &si, p.clearFence);
            if (sub != VK_SUCCESS) {
                vkDestroyFence(m_device, p.clearFence, nullptr); p.clearFence = VK_NULL_HANDLE;
                vkFreeCommandBuffers(m_device, m_pool, 1, &cmd);
                if (err) *err = "vkQueueSubmit failed for pending water-buffer clear: " + std::to_string(static_cast<int>(sub));
                return -1;
            }
            p.clearCmd = cmd;
            for (const auto& [b, len] : advanced) b->zeroed += len;   // scheduled; readiness also waits for clearFence
        }
    }
    for (const Buffer& b : p.set.bufs) if (b.zeroed < b.made) ++dirty;
    const int left = static_cast<int>(p.todo.size() + dirty + (p.clearFence ? 1 : 0));
    if (left == 0) { m_kept.emplace(handle, std::move(p.set)); m_keptPending.erase(it); ++m_keptStats.kept; }
    return left;
}

int WaterCoreGpu::warmPipelineStep(std::string* err) {
    int missing = 0;
    bool built = false;
    for (int k = 0; k < KernelCount; ++k) {
        if (!m_pipeSpare[k].empty()) continue;
        if (built) { ++missing; continue; }
        auto pipe = std::make_unique<Vulkan::ComputePipeline>();
        const uint32_t sets = (k >= ExtrapU && k <= ExtrapW) ? 4u : (k == BodyPressure ? static_cast<uint32_t>(WaterFrameSync::kFrameSlots) : 1u);
        if (!pipe->create(m_device, m_shaderDir + "/" + kKernelFiles[k], kKernelBindings[k], sizeof(WcPush), sets)) {
            if (err) *err = std::string("failed to create pipeline ") + kKernelFiles[k]; return -1;
        }
        ++m_pipesBuilt;
        m_pipeSpare[k].push_back(std::move(pipe));
        built = true;
    }
    return missing;
}

unsigned long long WaterCoreGpu::keptHeldBytes(int handle) const {
    auto it = m_kept.find(handle);
    if (it == m_kept.end()) return 0;
    unsigned long long n = 0;
    for (const Buffer& b : it->second.bufs) n += static_cast<unsigned long long>(b.held);
    return n;
}

size_t WaterCoreGpu::keptSlots(int handle) const {
    auto it = m_kept.find(handle);
    return it == m_kept.end() ? 0 : it->second.slots;
}

void WaterCoreGpu::releaseKept(int handle) {
    if (auto pit = m_keptPending.find(handle); pit != m_keptPending.end()) {   // 58.3: a set still being built - its buffers given back
        if (pit->second.clearFence) {
            vkWaitForFences(m_device, 1, &pit->second.clearFence, VK_TRUE, UINT64_MAX);
            vkFreeCommandBuffers(m_device, m_pool, 1, &pit->second.clearCmd);
            vkDestroyFence(m_device, pit->second.clearFence, nullptr);
        }
        for (Buffer& b : pit->second.set.bufs) m_releaseQueue.push_back(b);
        m_keptPending.erase(pit);
        return;
    }
    auto it = m_kept.find(handle);
    if (it == m_kept.end()) return;
    for (Buffer& b : it->second.bufs) m_releaseQueue.push_back(b);
    m_kept.erase(it);
    ++m_keptStats.released;
}

size_t WaterCoreGpu::pumpRelease(double budgetMs) {
    if (m_releaseQueue.empty()) return 0;
    using RClock = std::chrono::steady_clock;
    const auto t0 = RClock::now();
    size_t n = 0;
    // 41.4 item 3: a few buffers a frame - the pit's whole set freed at once is 8-9 ms in a frame with no water event
    while (!m_releaseQueue.empty()) {
        destroyBuffer(m_releaseQueue.back()); m_releaseQueue.pop_back(); ++n;
        if (budgetMs >= 0.0 && std::chrono::duration<double, std::milli>(RClock::now() - t0).count() >= budgetMs) break;
    }
    m_keptStats.freed += static_cast<long>(n);
    m_keptStats.lastFreeMs = std::chrono::duration<double, std::milli>(RClock::now() - t0).count();
    m_keptStats.maxFreeMs = std::max(m_keptStats.maxFreeMs, m_keptStats.lastFreeMs);
    return n;
}

size_t WaterCoreGpu::pumpKeptClear(double budgetMs) {
    using ZClock = std::chrono::steady_clock;
    const auto t0 = ZClock::now();
    const VkDeviceSize kSlice = 8u << 20;
    size_t n = 0;
    for (auto& [h, set] : m_kept) for (Buffer& b : set.bufs) {
        if (!b.mapped) continue;
        while (b.zeroed < b.made) {
            const VkDeviceSize len = std::min(kSlice, b.made - b.zeroed);
            std::memset(static_cast<char*>(b.mapped) + b.zeroed, 0, static_cast<size_t>(len));
            b.zeroed += len; n += static_cast<size_t>(len);
            if (std::chrono::duration<double, std::milli>(ZClock::now() - t0).count() >= budgetMs) return n;
        }
    }
    return n;
}

WaterCoreGpu::KeptStats WaterCoreGpu::keptStats() const {
    KeptStats s = m_keptStats;
    s.sets = m_kept.size(); s.queuedBuffers = m_releaseQueue.size(); s.heldBytes = 0; s.queuedBytes = 0;
    for (const auto& [h, set] : m_kept) for (const Buffer& b : set.bufs) s.heldBytes += static_cast<unsigned long long>(b.held);
    for (const Buffer& b : m_releaseQueue) s.queuedBytes += static_cast<unsigned long long>(b.held);
    return s;
}

std::vector<WaterCoreGpu::Buffer*> WaterCoreGpu::allBuffers(Volume& vol) {
    Volume* v = &vol;
    std::vector<Buffer*> out = {&v->f, &v->fOrig, &v->fPrev, &v->u, &v->v, &v->w, &v->uOld, &v->vOld, &v->wOld, &v->occ, &v->src, &v->liq,
            &v->diag, &v->rhs, &v->p, &v->pg, &v->res, &v->valA, &v->valB, &v->knownA, &v->knownB, &v->first, &v->keep, &v->dropped, &v->part, &v->part2, &v->out, &v->sources, &v->surf, &v->solid, &v->births, &v->bricks, &v->stageCap, &v->stagePointCap, &v->unitCap, &v->scratch, &v->fLo, &v->birthsPacked, &v->lists, &v->staging, &v->momentum, &v->unitMap, &v->levelDelta, &v->seedFloor,
            &v->surfDense, &v->solidTopD, &v->surfaceRestTop, &v->meshArgsHost, &v->surfUp, &v->colAgg,
            &v->motionRef, &v->motionOut, &v->motionOutHost, &v->winReq};
    for (int slot = 0; slot < Volume::kSurfaceOutputSlots; ++slot) {
        out.push_back(&v->surfDraw[slot]); out.push_back(&v->meshCorners[slot]); out.push_back(&v->meshMeta[slot]);
        out.push_back(&v->meshList[slot]); out.push_back(&v->meshArgs[slot]);
    }
    return out;
}

WaterCoreGpu::VolumeBytes WaterCoreGpu::volumeBytes(Volume& vol) const {
    VolumeBytes out;
    for (Buffer* b : allBuffers(vol)) {
        if (!b->buf) continue;
        ++out.buffers;
        (b->mapped ? out.host : out.device) += static_cast<unsigned long long>(b->bytes);
    }
    return out;
}

VkCommandBuffer WaterCoreGpu::beginCommands() const {
    VkCommandBufferAllocateInfo cai{}; cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cai.commandPool = m_pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
    VkCommandBuffer cmd; vkAllocateCommandBuffers(m_device, &cai, &cmd);
    VkCommandBufferBeginInfo bi{}; bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

void WaterCoreGpu::submitAndWait(VkCommandBuffer cmd) const {
    // 58.3: a deferred seed's commands go first, in the same submission (queue order: whatever this reads or writes sees the seed)
    VkCommandBuffer cmds[2]; uint32_t n = 0;
    if (m_pendingCmd && m_pendingCmd != cmd) { vkEndCommandBuffer(m_pendingCmd); cmds[n++] = m_pendingCmd; }
    if (m_pendingCmd == cmd) m_pendingCmd = VK_NULL_HANDLE;
    vkEndCommandBuffer(cmd); cmds[n++] = cmd;
    VkSubmitInfo si{}; si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount = n; si.pCommandBuffers = cmds;
    vkResetFences(m_device, 1, &m_fence);
    const VkResult sub = vkQueueSubmit(m_queue, 1, &si, m_fence);
    const VkResult wait = vkWaitForFences(m_device, 1, &m_fence, VK_TRUE, UINT64_MAX);
    if (sub != VK_SUCCESS || wait != VK_SUCCESS) std::fprintf(stderr, "[WaterCoreGpu] submit %d wait %d (VK_ERROR_DEVICE_LOST = -4)\n", static_cast<int>(sub), static_cast<int>(wait));
    vkFreeCommandBuffers(m_device, m_pool, n, cmds);
    if (n == 2) m_pendingCmd = VK_NULL_HANDLE;
}

void WaterCoreGpu::flushPending() {
    if (!m_pendingCmd) return;
    VkCommandBuffer cmd = beginCommands();   // empty: submitAndWait sends the pending one first
    submitAndWait(cmd);
}

void WaterCoreGpu::copy(VkCommandBuffer cmd, const Buffer& from, const Buffer& to, VkDeviceSize bytes, VkDeviceSize srcOff, VkDeviceSize dstOff) const {
    if (bytes == 0) return;
    VkBufferCopy region{}; region.srcOffset = srcOff; region.dstOffset = dstOff; region.size = bytes;
    vkCmdCopyBuffer(cmd, from.buf, to.buf, 1, &region);
}

// ── 26.6 P2a: bricks on the host ─────────────────────────────────────────────────────────────────────────────────────

long WaterCoreGpu::storageIndex(const Volume& vol, int x, int y, int z) const {
    if (!vol.bricked) return static_cast<long>(x + vol.spec.dims.x * (y + vol.spec.dims.y * z));
    const glm::ivec3 q = glm::ivec3(x, y, z) + vol.o;
    if (q.x < 0 || q.y < 0 || q.z < 0) return -1;
    const glm::ivec3 b = q / vol.bs();
    if (b.x >= vol.bn.x || b.y >= vol.bn.y || b.z >= vol.bn.z) return -1;
    const int slot = vol.map[static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z)];
    if (slot == 0) return -1;
    return static_cast<long>(slot) * static_cast<long>(vol.bc) + (q.x & 7) + 8 * (q.z & 7) + 64 * (q.y & (vol.by - 1));   // y slowest (26.17)
}

long WaterCoreGpu::columnStorage(const Volume& vol, int x, int z) const {
    if (!vol.bricked) return static_cast<long>(x + vol.spec.dims.x * z);
    const int qx = x + vol.o.x, qz = z + vol.o.z;
    if (qx < 0 || qz < 0) return -1;
    const int bx = qx / kB, bz = qz / kB;
    if (bx >= vol.bn.x || bz >= vol.bn.z) return -1;
    const int packed = bx | (bz << 10);
    // the column table is sorted by (bz, bx): binary search
    const auto it = std::lower_bound(vol.colEntries.begin(), vol.colEntries.end(), packed, [](int a, int b) {
        const int az = a >> 10, bz2 = b >> 10; return az != bz2 ? az < bz2 : (a & 1023) < (b & 1023); });
    if (it == vol.colEntries.end() || *it != packed) return -1;
    return static_cast<long>(it - vol.colEntries.begin()) * 64 + (qx & 7) + 8 * (qz & 7);
}

void WaterCoreGpu::fillPushBricks(const Volume& vol, WcPush& push) const {
    push.bricked = vol.bricked ? 1 : 0;
    push.slotsUsed = vol.slotsUsed;
    push.ox = vol.o.x; push.oy = vol.o.y; push.oz = vol.o.z;
    push.bnx = vol.bn.x; push.bny = vol.bn.y; push.bnz = vol.bn.z; push.bly = vol.bly;
    push.slotTableOff = static_cast<int32_t>(vol.slotTableOff); push.colTableOff = static_cast<int32_t>(vol.colTableOff);
    push.counterOff = static_cast<int32_t>(vol.counterOff); push.colCount = vol.colCount;
    push.setFrozenOn(vol.anyFrozen ? (s_partialWakeOpenInterfaceForTest ? 2 : 1) : 0);   // 26.31 (2: skipped, not a wall - the test's red control)
    push.setCarryMeasure(vol.bricked && s_carryMeasure);   // 26.32
    push.tallY = (vol.bricked && vol.tallActive) ? vol.tallY : -1;   // 27.22
    push.tallOff = static_cast<int32_t>(vol.tallOff);
    push.worldOy = vol.spec.origin.y;
}

// A brick is needed when water lies within `reach` cells of it: for each neighbour offset d, the gap along
// an axis is 0 (d = 0) or the water's distance to that face + 1 + size (|d| - 1) (size: 8 along x and z, the brick height along
// y - 26.17); the neighbour is needed when every axis's gap
// is <= reach (Chebyshev). The per-face distances are minima over the brick's water taken separately per face, so the test
// is conservative: it may keep a brick it did not need, never drop one it did.
void WaterCoreGpu::markNeed(const Volume& vol, std::vector<char>& need, const glm::ivec3& b, const int dist[6], int reach) const {
    // per axis, the offsets whose gap is within reach (0 always; -k / +k while face + 1 + 8 (k - 1) <= reach and in the box)
    int lo[3], hi[3];
    const int bmax[3] = {vol.bn.x - 1, vol.bn.y - 1, vol.bn.z - 1}, bc[3] = {b.x, b.y, b.z}, size[3] = {kB, vol.by, kB};
    for (int a = 0; a < 3; ++a) {
        lo[a] = 0; hi[a] = 0;
        // 26.17: as many rings as the reach needs ALONG THIS AXIS - a 2-tall brick needs three up and down for a reach of 6
        // (one ring count for all axes left the dam break's halo short by 42 bricks: FlatBricksEqualCubic's red run)
        for (int k = 1; dist[2 * a] + 1 + (k - 1) * size[a] <= reach && bc[a] - k >= 0; ++k) lo[a] = -k;
        for (int k = 1; dist[2 * a + 1] + 1 + (k - 1) * size[a] <= reach && bc[a] + k <= bmax[a]; ++k) hi[a] = k;
    }
    // Chebyshev: a neighbour is needed when EVERY axis's gap is within reach - the box of per-axis ranges
    const size_t sx = static_cast<size_t>(vol.bn.x), sxy = sx * static_cast<size_t>(vol.bn.y);
    for (int dz = lo[2]; dz <= hi[2]; ++dz) for (int dy = lo[1]; dy <= hi[1]; ++dy) {
        const size_t row = static_cast<size_t>(b.x) + sx * static_cast<size_t>(b.y + dy) + sxy * static_cast<size_t>(b.z + dz);
        for (int dx = lo[0]; dx <= hi[0]; ++dx) { char& n = need[row + dx]; if (n < 1) n = 1; }
    }
}

// The bricks of a list of dense cells (pumps), each as a point of water: stored, and their halo.
static void cellToRecord(const glm::ivec3& o, const glm::ivec3& bs, int x, int y, int z, glm::ivec3& b, int dist[6]) {
    const glm::ivec3 q = glm::ivec3(x, y, z) + o, l = q % bs;
    b = q / bs;
    dist[0] = l.x; dist[1] = bs.x - 1 - l.x; dist[2] = l.y; dist[3] = bs.y - 1 - l.y; dist[4] = l.z; dist[5] = bs.z - 1 - l.z;
}

void WaterCoreGpu::needFromDenseFill(const Volume& vol, const std::vector<float>& f, std::vector<char>& need, int reach) const {
    const glm::ivec3 n = vol.spec.dims;
    std::vector<int> rec(vol.mapCount * 7, -1);   // per map entry: wet flag + 6 distances (-1 = dry)
    for (int z = 0; z < n.z; ++z) for (int y = 0; y < n.y; ++y) for (int x = 0; x < n.x; ++x) {
        const size_t i = static_cast<size_t>(x) + static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z);
        if (i >= f.size() || f[i] == 0.0f) continue;
        const glm::ivec3 q = glm::ivec3(x, y, z) + vol.o, b = q / vol.bs(), l = q % vol.bs();
        int* r = &rec[(static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z)) * 7];
        if (r[0] < 0) { r[0] = 1; for (int k = 1; k < 7; ++k) r[k] = 7; }
        const int dd[6] = {l.x, 7 - l.x, l.y, vol.by - 1 - l.y, l.z, 7 - l.z};
        for (int k = 0; k < 6; ++k) r[1 + k] = std::min(r[1 + k], dd[k]);
    }
    for (size_t m = 0; m < vol.mapCount; ++m) {
        const int* r = &rec[m * 7];
        if (r[0] < 0) continue;
        need[m] = 2;   // holds water: stored first
        const glm::ivec3 b(static_cast<int>(m % vol.bn.x), static_cast<int>((m / vol.bn.x) % vol.bn.y), static_cast<int>(m / (static_cast<size_t>(vol.bn.x) * vol.bn.y)));
        markNeed(vol, need, b, r + 1, reach);
    }
}

// After a call: every brick within 4 cells of water (the extrapolation's three layers + a face beside an absent cell) must
// be stored. Faces between a stored cell and an absent brick belong to the absent brick, carry no velocity, and so never
// trip the transport's count - a too-thin halo shows here instead (WaterBrickTest's control).
namespace {
// The halo a cell's water needs (26.6): LIQUID cells (f >= thr) - the extrapolation's three layers + a face beside an absent
// cell = 4 cells; any other water (films, residue) - the rules that read round it reach one cell (settle, compaction, the
// thin-film slope, the transport) + a face = 2 cells. Measured: one reach for both stored a whole brick layer above a
// resting creek for 2.7e-6 of film and churned it every tick (2026-10-13).
constexpr int kReachLiquid = 4, kReachFilm = 2;
}

long WaterCoreGpu::haloShortAfterCall(const Volume& vol) const {
    std::vector<char> need(vol.mapCount, 0);
    const int32_t* info = vol.hostInfo.data();   // staging is uncached: read once into hostInfo after the fence
    for (size_t s = 1; s < static_cast<size_t>(vol.slotsUsed); ++s) {
        const int packed = vol.slotBrick[s];
        if (packed < 0) continue;
        const glm::ivec3 b(packed & 1023, (packed >> 10) & 1023, (packed >> 20) & 1023);
        for (int r = 0; r < 2; ++r) {
            const int rec = info[2 * s + r];
            if (!(rec & 1)) continue;
            int dist[6]; for (int k = 0; k < 6; ++k) dist[k] = (rec >> (1 + 3 * k)) & 7;
            markNeed(vol, need, b, dist, r == 0 ? kReachFilm : kReachLiquid);
        }
    }
    long shortBy = 0;
    for (size_t m = 0; m < vol.mapCount; ++m) if (need[m] && vol.map[m] == 0) ++shortBy;
    if (shortBy > 0) {   // 26.23 diagnostic: which record needed each short brick
        std::vector<char> nOld(vol.mapCount, 0), nNew(vol.mapCount, 0), nFilm(vol.mapCount, 0);
        for (size_t s = 1; s < static_cast<size_t>(vol.slotsUsed); ++s) {
            const int packed = vol.slotBrick[s];
            if (packed < 0) continue;
            const glm::ivec3 b(packed & 1023, (packed >> 10) & 1023, (packed >> 20) & 1023);
            const bool wasLiquid = std::find(vol.liquidAtStartForTest.begin(), vol.liquidAtStartForTest.end(), packed) != vol.liquidAtStartForTest.end();
            for (int r = 0; r < 2; ++r) {
                const int rec = info[2 * s + r];
                if (!(rec & 1)) continue;
                int dist[6]; for (int k = 0; k < 6; ++k) dist[k] = (rec >> (1 + 3 * k)) & 7;
                markNeed(vol, r == 0 ? nFilm : (wasLiquid ? nOld : nNew), b, dist, r == 0 ? kReachFilm : kReachLiquid);
                if (r == 0) {   // which unstored bricks this film record alone needs, with its distances
                    std::vector<char> one(vol.mapCount, 0);
                    markNeed(vol, one, b, dist, kReachFilm);
                    for (size_t m = 0; m < vol.mapCount; ++m) if (one[m] && vol.map[m] == 0) {
                        const int mx = static_cast<int>(m % vol.bn.x), my = static_cast<int>((m / vol.bn.x) % vol.bn.y), mz = static_cast<int>(m / (static_cast<size_t>(vol.bn.x) * vol.bn.y));
                        char buf[200];
                        std::snprintf(buf, sizeof buf, "[film brick (%d,%d,%d) -> short (%+d,%+d,%+d); face dist -x%d +x%d -y%d +y%d -z%d +z%d; travel %d] ",
                                      b.x, b.y, b.z, mx - b.x, my - b.y, mz - b.z, dist[0], dist[1], dist[2], dist[3], dist[4], dist[5], vol.lastTravelForTest);
                        s_haloShortDetailForTest += buf;
                    }
                }
            }
        }
        for (size_t m = 0; m < vol.mapCount; ++m) if (need[m] && vol.map[m] == 0) {
            if (nOld[m]) ++s_haloShortLiquidOldForTest; else if (nNew[m]) ++s_haloShortLiquidNewForTest; else if (nFilm[m]) ++s_haloShortFilmForTest;
        }
    }
    return shortBy;
}

std::vector<int> WaterCoreGpu::applyResidency(Volume& vol, const std::vector<char>& need) {
    std::vector<int> fresh;
    int freed = 0; long held = 0;
    // 26.18: a brick wanted only for the halo (need 1) that is all ground at the last upload reads the GROUND sentinel; a brick
    // holding water, or that a pump or a deposit needs (need 2), is always stored for real
    const bool ground = vol.groundOn && vol.allSolid.size() == vol.mapCount;
    const std::vector<char>* needRef = &need;   // 27.22: re-pointed at the expand's wants below
    auto wantGround = [&](size_t m) { return ground && (*needRef)[m] == 1 && vol.allSolid[m]; };
    // §27 W1b: a RECORDED column's bricks are never stored - each reads the ground sentinel (a wall), whatever the halo asks
    const size_t ncol = static_cast<size_t>(vol.bn.x) * vol.bn.z;
    const bool anyRec = vol.anyRecorded && vol.colRecorded.size() == ncol;
    auto recorded = [&](size_t m) {
        if (!anyRec || s_recordedOpenForTest) return false;   // the red control: the halo stores them as air
        const size_t bx = m % static_cast<size_t>(vol.bn.x), bz = m / (static_cast<size_t>(vol.bn.x) * vol.bn.y);
        return vol.colRecorded[bx + static_cast<size_t>(vol.bn.x) * bz] != 0;
    };
    // 27.22: with tall cells, every brick under the tall layer's brick reads the ground sentinel (its water is in the tall cells);
    // while EXPANDING (tallPending 2) those bricks are wanted again - stored for real (water) or ground (all solid)
    const int tallBrick = (vol.tallY >= 0) ? (vol.tallY + vol.o.y) / vol.by : -1;
    auto underTall = [&](size_t m) { return vol.tallActive && vol.tallPending != 2 && tallBrick > 0 && static_cast<int>((m / static_cast<size_t>(vol.bn.x)) % vol.bn.y) < tallBrick; };
    std::vector<char> needX;
    const std::vector<char>* needP = &need;
    std::vector<char> expandWant;   // 49 item 4: the bricks the expand must store (counted if held)
    if (vol.tallPending == 2 && tallBrick > 0) {
        needX = need;
        expandWant.assign(vol.mapCount, 0);
        // only under a STORED tall-layer brick - the water's columns; dry land under the floor stays absent / ground (the first build
        // wanted every brick under the floor in the box, ran the pool short in a wider box and the held columns' water was lost, 49.1)
        for (size_t m = 0; m < vol.mapCount; ++m) {
            const int by = static_cast<int>((m / static_cast<size_t>(vol.bn.x)) % vol.bn.y);
            if (by >= tallBrick) continue;
            const size_t mt = m + static_cast<size_t>(tallBrick - by) * static_cast<size_t>(vol.bn.x);
            if (vol.map[mt] < kFirstSlot) continue;
            const bool g = ground && vol.allSolid[m];
            needX[m] = std::max<char>(needX[m], g ? 1 : 2);
            expandWant[m] = g ? 0 : 1;
        }
        needP = &needX;
    }
    const std::vector<char>& needT = *needP;
    needRef = &needT;
    bool groundChanged = false;
    for (size_t m = 0; m < vol.mapCount; ++m) {
        if (underTall(m)) {
            if (vol.map[m] >= kFirstSlot) { vol.slotBrick[static_cast<size_t>(vol.map[m])] = -1; vol.map[m] = 0; ++freed; }
            if (vol.map[m] != kGround) { vol.map[m] = kGround; groundChanged = true; }
            continue;
        }
        if (recorded(m)) {
            if (vol.map[m] >= kFirstSlot) { vol.slotBrick[static_cast<size_t>(vol.map[m])] = -1; vol.map[m] = 0; ++freed; }
            if (vol.map[m] != kGround) { vol.map[m] = kGround; groundChanged = true; }
            continue;
        }
        if (vol.map[m] >= kFirstSlot && (!needT[m] || wantGround(m))) { vol.slotBrick[static_cast<size_t>(vol.map[m])] = -1; vol.map[m] = 0; ++freed; }
        else if (vol.map[m] == kGround && !wantGround(m)) { vol.map[m] = 0; groundChanged = true; }
        if (vol.map[m] == 0 && wantGround(m)) { vol.map[m] = kGround; groundChanged = true; }
    }
    vol.groundCount = 0;
    if (ground) for (size_t m = 0; m < vol.mapCount; ++m) vol.groundCount += vol.map[m] == kGround ? 1 : 0;
    if (groundChanged) vol.tablesDirty = true;
    size_t next = kFirstSlot;
    for (char pass : {char(2), char(1)}) {   // bricks holding water first, then the halo (a capacity refusal never strands water)
        for (size_t m = 0; m < vol.mapCount; ++m) {
            if (needT[m] != pass || vol.map[m] != 0 || recorded(m)) continue;
            while (next < vol.capacity && vol.slotBrick[next] >= 0) ++next;
            if (next >= vol.capacity) { ++held; if (!expandWant.empty() && expandWant[m]) ++vol.tallExpandHeld; continue; }   // 26.6 capacity: the brick stays absent, its faces closed (counted)
            const int bx = static_cast<int>(m % vol.bn.x), by = static_cast<int>((m / vol.bn.x) % vol.bn.y), bz = static_cast<int>(m / (static_cast<size_t>(vol.bn.x) * vol.bn.y));
            vol.map[m] = static_cast<int>(next);
            vol.slotBrick[next] = bx | (by << 10) | (bz << 20);
            fresh.push_back(static_cast<int>(next));
        }
    }
    vol.lastAllocated = static_cast<int>(fresh.size()); vol.lastFreed = freed; vol.lastHeld = held;
    if (held > 0 && vol.growable) vol.growWant = vol.storedCount + static_cast<size_t>(fresh.size()) + static_cast<size_t>(held) + static_cast<size_t>(held) / 4;   // 27.23 W1d.1
    vol.storedCount += static_cast<int>(fresh.size()) - freed;
    if (fresh.empty() && freed == 0 && !vol.colEntries.empty()) return fresh;   // the steady state: tables, range and columns unchanged
    int top = 0;
    for (size_t s = kFirstSlot; s < vol.capacity; ++s) if (vol.slotBrick[s] >= 0) top = static_cast<int>(s);
    vol.slotsUsed = std::max(top + 1, kFirstSlot);   // slots 0 and 1 always addressed (the sentinels' check)
    vol.colEntries.clear();
    for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
        bool any = false;   // a REAL brick (26.18: ground alone holds no water - its column has nothing to do)
        for (int by = 0; by < vol.bn.y && !any; ++by) any = vol.map[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (by + static_cast<size_t>(vol.bn.y) * bz)] >= kFirstSlot;
        if (any) vol.colEntries.push_back(bx | (bz << 10));
    }
    vol.colCount = static_cast<int>(vol.colEntries.size());
    if (!fresh.empty() || freed > 0) vol.tablesDirty = true;
    return fresh;
}

void WaterCoreGpu::ensureCapacity(Volume& vol, const std::vector<char>& need) {
    if (!vol.growable || need.size() != vol.mapCount) return;
    const bool ground = vol.groundOn && vol.allSolid.size() == vol.mapCount;
    // 51.3: only what applyResidency would store - a RECORDED column's bricks never are (they read the ground sentinel), nor the bricks
    // under the tall layer. Counting them grew a patch's pool from 512 to its whole box (28,352 slots, 665 MB) for its first tile,
    // whose seed marks every ground-mapped brick need 1 (DiagPatchWakeStall)
    const size_t ncol = static_cast<size_t>(vol.bn.x) * vol.bn.z;
    const bool anyRec = vol.anyRecorded && vol.colRecorded.size() == ncol && !s_recordedOpenForTest;
    const int tallBrick = (vol.tallY >= 0) ? (vol.tallY + vol.o.y) / vol.by : -1;
    const bool tallCut = vol.tallActive && vol.tallPending != 2 && tallBrick > 0;
    size_t want = 0;
    for (size_t m = 0; m < vol.mapCount; ++m) {
        if (need[m] < 1 || (ground && need[m] == 1 && vol.allSolid[m])) continue;
        if (anyRec && vol.colRecorded[m % static_cast<size_t>(vol.bn.x) + static_cast<size_t>(vol.bn.x) * (m / (static_cast<size_t>(vol.bn.x) * vol.bn.y))]) continue;
        if (tallCut && static_cast<int>((m / static_cast<size_t>(vol.bn.x)) % vol.bn.y) < tallBrick) continue;
        ++want;
    }
    if (want + kFirstSlot > vol.capacity) growPool(vol, want + want / 4);
}

bool WaterCoreGpu::growPool(Volume& vol, size_t slots) {
    vol.unitsFullNext = true;   // 27.23 W1e: this writes stored cells, frozen ones included - the next reduction computes every unit
    if (!vol.growable || !vol.bricked) return false;
    size_t newCap = std::max<size_t>(vol.capacity, kFirstSlot + 1);
    while (newCap < slots + kFirstSlot) newCap *= 2;
    newCap = std::min(newCap, vol.mapCount + kFirstSlot);
    if (newCap <= vol.capacity) return false;
    settle(vol);
    using GClock = std::chrono::steady_clock;   // L3 (41): the grow's parts (m_lastGrowSplit)
    auto gms = [](GClock::time_point a, GClock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto g0 = GClock::now();
    const size_t oldCap = vol.capacity, oldInfoOff = vol.infoOff, oldTallOff = vol.tallOff;
    // the capacity-dependent buffers: the new ones replace them, the old kept until their contents are copied
    Buffer* const keep[] = {&vol.f, &vol.fOrig, &vol.fPrev, &vol.u, &vol.v, &vol.w, &vol.uOld, &vol.vOld, &vol.wOld, &vol.occ, &vol.src, &vol.fLo,
                            &vol.solid, &vol.p, &vol.bricks};
    Buffer* const scratchB[] = {&vol.liq, &vol.diag, &vol.rhs, &vol.pg, &vol.res, &vol.valA, &vol.valB, &vol.knownA, &vol.knownB, &vol.first, &vol.keep,
                                &vol.part, &vol.part2, &vol.staging, &vol.stageCap, &vol.stagePointCap};
    std::vector<Buffer> oldKeep, oldScratch;
    for (Buffer* b : keep) { oldKeep.push_back(*b); *b = Buffer{}; }
    for (Buffer* b : scratchB) { oldScratch.push_back(*b); *b = Buffer{}; }
    // createVolume's layout at the new capacity
    vol.capacity = newCap;
    vol.cells = vol.capacity * vol.bc; vol.nu = vol.nv = vol.nw = vol.cells;
    vol.colTableOff = vol.slotTableOff + vol.capacity; vol.counterOff = vol.colTableOff + vol.colCap; vol.infoOff = vol.counterOff + kCounters;
    vol.brickInts = vol.infoOff + 2 * vol.capacity;
    vol.tallOff = vol.brickInts; vol.brickInts += vol.dColumns; vol.brickInts += vol.colCap;   // 50.6f: + the settle flags
    vol.latticeMax = std::max({vol.nu, vol.nv, vol.nw});
    vol.groups = std::max(2 * ((std::max({vol.cells, vol.latticeMax, vol.columns}) + 255) / 256), static_cast<size_t>(vol.bn.x) * vol.nuy * static_cast<size_t>(vol.bn.z)) + 1;
    const VkDeviceSize F4 = sizeof(float);
    std::string err;
    bool ok = createBuffer(vol.f, vol.cells * F4, false, &err) && createBuffer(vol.fLo, vol.cells * F4, false, &err) && createBuffer(vol.fOrig, vol.cells * F4, false, &err) && createBuffer(vol.fPrev, vol.cells * F4, false, &err)
           && createBuffer(vol.u, vol.nu * F4, false, &err) && createBuffer(vol.v, vol.nv * F4, false, &err) && createBuffer(vol.w, vol.nw * F4, false, &err)
           && createBuffer(vol.uOld, vol.nu * F4, false, &err) && createBuffer(vol.vOld, vol.nv * F4, false, &err) && createBuffer(vol.wOld, vol.nw * F4, false, &err)
           && createBuffer(vol.occ, vol.cells * 4, false, &err) && createBuffer(vol.src, vol.cells * F4, false, &err) && createBuffer(vol.liq, vol.cells * 4, false, &err)
           && createBuffer(vol.diag, vol.cells * F4, false, &err) && createBuffer(vol.rhs, vol.cells * F4, false, &err) && createBuffer(vol.p, vol.cells * F4, false, &err) && createBuffer(vol.pg, vol.cells * F4, false, &err) && createBuffer(vol.res, vol.cells * F4, false, &err)
           && createBuffer(vol.valA, vol.latticeMax * F4, false, &err) && createBuffer(vol.valB, vol.latticeMax * F4, false, &err)
           && createBuffer(vol.knownA, vol.latticeMax * 4, false, &err) && createBuffer(vol.knownB, vol.latticeMax * 4, false, &err)
           && createBuffer(vol.first, vol.latticeMax * 4, false, &err) && createBuffer(vol.keep, vol.latticeMax * 4, false, &err)
           && createBuffer(vol.part, vol.groups * 16, false, &err) && createBuffer(vol.part2, vol.groups * 16, false, &err)
           && createBuffer(vol.solid, vol.cells * 16, false, &err)
           && createBuffer(vol.bricks, vol.brickInts * 4, false, &err);
    vol.offU = vol.cells * F4; vol.offV = vol.offU + vol.nu * F4; vol.offW = vol.offV + vol.nv * F4;
    vol.offOcc = vol.offW + vol.nw * F4; vol.offSrc = vol.offOcc + vol.cells * 4; vol.offOut = vol.offSrc + vol.cells * F4;
    vol.offP = vol.offOut + kOutSlots * 16; vol.offSources = vol.offP + vol.cells * F4;
    vol.offSurf = vol.offSources + kMaxSources * sizeof(GpuSource);
    vol.offSolid = vol.offSurf + 64 + vol.columns * (32 + sizeof(Core::Water::SurfaceColumn));
    vol.offBirths = vol.offSolid + vol.cells * 16;
    vol.offBricks = vol.offBirths + vol.columns * 32;
    vol.stagingEnd = vol.offBricks + vol.brickInts * 4;
    ok = ok && createBuffer(vol.staging, vol.stagingEnd, true, &err);
    if (!ok) {   // out of device memory: keep the old pool (the residency's capacity backstop holds the water), loudly
        std::fprintf(stderr, "[WaterCoreGpu] pool grow to %zu slots failed: %s - kept %zu\n", newCap, err.c_str(), oldCap);
        for (Buffer* b : keep) destroyBuffer(*b);
        for (Buffer* b : scratchB) destroyBuffer(*b);
        for (size_t i = 0; i < std::size(keep); ++i) *keep[i] = oldKeep[i];
        for (size_t i = 0; i < std::size(scratchB); ++i) *scratchB[i] = oldScratch[i];
        vol.capacity = oldCap; vol.cells = oldCap * vol.bc; vol.nu = vol.nv = vol.nw = vol.cells;
        vol.colTableOff = vol.slotTableOff + vol.capacity; vol.counterOff = vol.colTableOff + vol.colCap; vol.infoOff = vol.counterOff + kCounters;
        vol.brickInts = vol.infoOff + 2 * vol.capacity; vol.tallOff = vol.brickInts; vol.brickInts += vol.dColumns; vol.brickInts += vol.colCap;   // 50.6f
        vol.latticeMax = vol.cells;
        vol.groups = std::max(2 * ((std::max({vol.cells, vol.latticeMax, vol.columns}) + 255) / 256), static_cast<size_t>(vol.bn.x) * vol.nuy * static_cast<size_t>(vol.bn.z)) + 1;
        vol.offU = vol.cells * F4; vol.offV = vol.offU + vol.nu * F4; vol.offW = vol.offV + vol.nv * F4;
        vol.offOcc = vol.offW + vol.nw * F4; vol.offSrc = vol.offOcc + vol.cells * 4; vol.offOut = vol.offSrc + vol.cells * F4;
        vol.offP = vol.offOut + kOutSlots * 16; vol.offSources = vol.offP + vol.cells * F4;
        vol.offSurf = vol.offSources + kMaxSources * sizeof(GpuSource);
        vol.offSolid = vol.offSurf + 64 + vol.columns * (32 + sizeof(Core::Water::SurfaceColumn));
        vol.offBirths = vol.offSolid + vol.cells * 16; vol.offBricks = vol.offBirths + vol.columns * 32;
        vol.stagingEnd = vol.offBricks + vol.brickInts * 4;
        return false;
    }
    const auto g1 = GClock::now();
    VkCommandBuffer cmd = beginCommands();
    for (Buffer* b : keep) vkCmdFillBuffer(cmd, b->buf, 0, b->bytes, 0);
    for (Buffer* b : scratchB) if (b->buf && b != &vol.staging) vkCmdFillBuffer(cmd, b->buf, 0, b->bytes, 0);
    barrier(cmd);
    // every per-cell field keeps its slots (slot numbers unchanged: the old pool is the new one's prefix)
    for (size_t i = 0; i + 1 < std::size(keep); ++i) copy(cmd, oldKeep[i], *keep[i], oldKeep[i].bytes);
    // the Bricks buffer: the map and the slot table keep their offsets; the water records and the tall heights move
    const Buffer& ob = oldKeep.back();
    copy(cmd, ob, vol.bricks, (vol.slotTableOff + oldCap) * 4);
    copy(cmd, ob, vol.bricks, 2 * oldCap * 4, oldInfoOff * 4, vol.infoOff * 4);
    copy(cmd, ob, vol.bricks, vol.dColumns * 4, oldTallOff * 4, vol.tallOff * 4);
    submitAndWait(cmd);
    const auto g2 = GClock::now();
    for (Buffer& b : oldKeep) destroyBuffer(b);
    for (Buffer& b : oldScratch) destroyBuffer(b);
    const auto g3 = GClock::now();
    vol.slotBrick.resize(vol.capacity, -1);
    vol.hostInfo.resize(2 * vol.capacity, 0);
    writeTablesToStaging(vol);   // the column table and the counters move with the capacity
    vol.settleDirty = true;      // 50.6f: the settle flags moved with the heights - uploaded again at the next call
    cmd = beginCommands();
    copy(cmd, vol.staging, vol.bricks, vol.counterOff * 4, vol.offBricks);
    submitAndWait(cmd);
    const auto g4 = GClock::now();
    bindPipelines(vol);
    vol.listsSized = false;
    ++vol.poolGrows;
    {   const VolumeBytes vb = volumeBytes(vol);
        m_lastGrowSplit = {gms(g0, g1), gms(g1, g2), gms(g2, g3), gms(g3, g4), gms(g4, GClock::now()), vb.device + vb.host, m_lastGrowSplit.grows + 1};
    }
    return true;
}

void WaterCoreGpu::writeTablesToStaging(Volume& vol) const {
    auto* st = reinterpret_cast<int32_t*>(static_cast<char*>(vol.staging.mapped) + vol.offBricks);
    std::memcpy(st, vol.map.data(), vol.mapCount * 4);
    std::memcpy(st + vol.slotTableOff, vol.slotBrick.data(), vol.capacity * 4);
    std::fill(st + vol.colTableOff, st + vol.colTableOff + vol.colCap, 0);
    if (!vol.colEntries.empty()) std::memcpy(st + vol.colTableOff, vol.colEntries.data(), vol.colEntries.size() * 4);
    if (vol.anyFrozen && vol.colFrozen.size() == static_cast<size_t>(vol.bn.x) * vol.bn.z) {   // 26.31: the frozen bit (bit 30; water_core.glsl)
        auto frozen = [&](int bx, int bz) { return bx >= 0 && bz >= 0 && bx < vol.bn.x && bz < vol.bn.z && vol.colFrozen[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz]; };
        for (size_t s = 2; s < vol.capacity; ++s) {
            const int packed = vol.slotBrick[s];
            if (packed >= 0 && frozen(packed & 1023, (packed >> 20) & 1023)) st[vol.slotTableOff + s] = packed | kFrozenBit;
        }
        for (size_t e = 0; e < vol.colEntries.size(); ++e) {
            const int packed = vol.colEntries[e];
            if (frozen(packed & 1023, (packed >> 10) & 1023)) st[vol.colTableOff + e] = packed | kFrozenBit;
        }
    }
}

void WaterCoreGpu::setPartialWake(Volume& vol, bool on) {
    vol.partialWake = on && vol.bricked && vol.sparse;
    wakeAll(vol);
}

void WaterCoreGpu::wakeAll(Volume& vol) {
    ++vol.wakeAllCount;   // §27 W1b diagnostic: a whole-volume wake (every column moving -> every recorded tile in the margin wakes)
    vol.asleep = false; vol.quietTicks = 0; vol.quietRef = 0.0;
    vol.wakeAllPending = true;
}

void WaterCoreGpu::wakeBox(Volume& vol, const glm::ivec3& lo, const glm::ivec3& hi) {
    vol.asleep = false; vol.quietTicks = 0; vol.quietRef = 0.0;
    if (!vol.partialWake) return;
    const size_t nc = static_cast<size_t>(vol.bn.x) * vol.bn.z;
    if (vol.colWake.size() != nc) vol.colWake.assign(nc, 0);
    const int bx0 = std::max(0, (lo.x + vol.o.x) >> 3), bx1 = std::min(vol.bn.x - 1, (hi.x + vol.o.x) >> 3);
    const int bz0 = std::max(0, (lo.z + vol.o.z) >> 3), bz1 = std::min(vol.bn.z - 1, (hi.z + vol.o.z) >> 3);
    for (int bz = bz0; bz <= bz1; ++bz) for (int bx = bx0; bx <= bx1; ++bx) {
        const size_t c = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
        vol.colWake[c] = 1;
    }
}

// §27 W1b: a tile's cells read back - only the bricks of its columns cross (a whole-volume download sent 1.9 M cells for a 46 x 28 m
// pond: 105 ms at a sleep, 27.8). The fills of stored bricks; ground and absent bricks hold none. Occupancy from the host copy.
bool WaterCoreGpu::readColumns(Volume& vol, const glm::ivec2& bLo, const glm::ivec2& bHi, WaterGrid& out) {
    std::vector<WaterGrid> outs;
    if (!readColumnsMulti(vol, {{bLo, bHi}}, outs) || outs.empty()) return false;
    out = std::move(outs.front());
    return true;
}

// 58.3: several brick rectangles in ONE settle and ONE submission (a patch's sleep reads only its tiles still in cells); each
// rectangle's grid as readColumns makes it. False (nothing read) if any rectangle is outside the volume
bool WaterCoreGpu::readColumnsMulti(Volume& vol, const std::vector<std::pair<glm::ivec2, glm::ivec2>>& rects, std::vector<WaterGrid>& outs) {
    outs.clear();
    if (!vol.bricked || rects.empty()) return false;
    const auto tr0 = std::chrono::steady_clock::now();
    settle(vol);
    s_tileGpuMs.readSettle = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr0).count();
    const glm::ivec3 n = vol.spec.dims;
    struct R { glm::ivec2 lo, hi; int x0, x1, z0, z1; };
    std::vector<R> rs;
    std::vector<int> slots;
    for (const auto& [bLo, bHi] : rects) {
        R r; r.lo = glm::max(bLo, glm::ivec2(0)); r.hi = glm::min(bHi, glm::ivec2(vol.bn.x - 1, vol.bn.z - 1));
        if (r.hi.x < r.lo.x || r.hi.y < r.lo.y) return false;
        r.x0 = std::max(0, r.lo.x * kB - vol.o.x); r.x1 = std::min(n.x - 1, r.hi.x * kB + kB - 1 - vol.o.x);
        r.z0 = std::max(0, r.lo.y * kB - vol.o.z); r.z1 = std::min(n.z - 1, r.hi.y * kB + kB - 1 - vol.o.z);
        if (r.x1 < r.x0 || r.z1 < r.z0) return false;
        rs.push_back(r);
        for (int bz = r.lo.y; bz <= r.hi.y; ++bz) for (int by = 0; by < vol.bn.y; ++by) for (int bx = r.lo.x; bx <= r.hi.x; ++bx) {
            const int s = vol.map[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (by + static_cast<size_t>(vol.bn.y) * bz)];
            if (s >= kFirstSlot) slots.push_back(s);
        }
    }
    std::sort(slots.begin(), slots.end());
    slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    if (!slots.empty()) {
        VkCommandBuffer cmd = beginCommands();
        for (size_t a = 0; a < slots.size();) {
            size_t e = a + 1;
            while (e < slots.size() && slots[e] == slots[e - 1] + 1) ++e;
            const VkDeviceSize first = static_cast<VkDeviceSize>(slots[a]) * vol.bc * 4, bytes = static_cast<VkDeviceSize>(e - a) * vol.bc * 4;
            copy(cmd, vol.f, vol.staging, bytes, first, first);
            a = e;
        }
        const auto ts = std::chrono::steady_clock::now();
        submitAndWait(cmd);
        s_tileGpuMs.readSubmit = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts).count();
    }
    const auto th = std::chrono::steady_clock::now();
    const float* sf = reinterpret_cast<const float*>(vol.staging.mapped);
    for (const R& r : rs) {
    const int x0 = r.x0, x1 = r.x1, z0 = r.z0, z1 = r.z1;
    outs.emplace_back(GridSpec{vol.spec.origin + glm::ivec3(x0, 0, z0), glm::ivec3(x1 - x0 + 1, n.y, z1 - z0 + 1), vol.spec.h});
    WaterGrid& out = outs.back();
    // 58.3: by rows - storageIndex's rule (outside the brick box or slot 0 -> 0; the ground sentinel, slot 1 -> 0) with the y / z
    // brick and the dense row once a row and the slot once a brick (a per-cell storageIndex was 2.5 ms a tile of a patch's sleep)
    const size_t occN = vol.hostOcc.size();
    for (int z = z0; z <= z1; ++z) for (int y = 0; y < n.y; ++y) {
        const int qy = y + vol.o.y, qz = z + vol.o.z;   // >= 0: the cells are inside the volume, its offset >= 0
        const int byq = qy / vol.by, bzq = qz >> 3;
        const bool rowOut = byq >= vol.bn.y || bzq >= vol.bn.z;
        const size_t rowMap = rowOut ? 0 : static_cast<size_t>(vol.bn.x) * (byq + static_cast<size_t>(vol.bn.y) * bzq);
        const long inBrick = 8 * (qz & 7) + 64 * (qy & (vol.by - 1));
        const size_t rowD = static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z);
        int lastB = -1, lastSlot = 0;
        for (int x = x0; x <= x1; ++x) {
            const int qx = x + vol.o.x, bx = qx >> 3;
            if (!rowOut && bx < vol.bn.x && bx != lastB) { lastB = bx; lastSlot = vol.map[static_cast<size_t>(bx) + rowMap]; }
            const bool stored = !rowOut && bx < vol.bn.x && lastSlot >= static_cast<int>(kFirstSlot);
            out.f(x - x0, y, z - z0) = stored ? sf[static_cast<long>(lastSlot) * static_cast<long>(vol.bc) + (qx & 7) + inBrick] : 0.0f;
            const size_t d = static_cast<size_t>(x) + rowD;
            out.occ(x - x0, y, z - z0) = d < occN ? static_cast<Occ>(vol.hostOcc[d]) : Occ::Solid;
        }
    }
    // 27.22 TC4: a tall cell is its column's water from the bed up - spread back into cells for the record (as download does)
    if (vol.tallActive && vol.tallH.size() == vol.dColumns && vol.tallY >= 0 && vol.tallY < n.y) {
        const int T = vol.tallY;
        for (int z = z0; z <= z1; ++z) for (int x = x0; x <= x1; ++x) {
            const int Hc = vol.tallH[static_cast<size_t>(x) + static_cast<size_t>(n.x) * z];
            if (Hc <= 1) continue;
            const float share = out.f(x - x0, T, z - z0) / static_cast<float>(Hc);
            for (int y = std::max(0, T - Hc + 1); y <= T; ++y) out.f(x - x0, y, z - z0) = share;
        }
    }
    }
    s_tileGpuMs.readHost = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - th).count();
    return true;
}

// §27 W1b measurement: the GROUND sentinel (slot 1) must never be written - every ground and recorded brick reads it. Its largest
// |f|, |u|, |v|, |w|, read back (a settle + one small copy). Debug only.
glm::vec4 WaterCoreGpu::sentinelMaxAbs(Volume& vol) {
    if (!vol.bricked) return glm::vec4(0.0f);
    settle(vol);
    const VkDeviceSize off = static_cast<VkDeviceSize>(kGround) * vol.bc * 4, bytes = vol.bc * 4;
    VkCommandBuffer cmd = beginCommands();
    const Buffer* bufs[4] = {&vol.f, &vol.u, &vol.v, &vol.w};
    for (int k = 0; k < 4; ++k) copy(cmd, *bufs[k], vol.staging, bytes, off, static_cast<VkDeviceSize>(k) * bytes);
    submitAndWait(cmd);
    glm::vec4 m(0.0f);
    const float* s = reinterpret_cast<const float*>(vol.staging.mapped);
    for (int k = 0; k < 4; ++k) for (size_t i = 0; i < vol.bc; ++i) m[k] = std::max(m[k], std::abs(s[static_cast<size_t>(k) * vol.bc + i]));
    return m;
}

void WaterCoreGpu::setColumnsRecorded(Volume& vol, const glm::ivec2& bLo, const glm::ivec2& bHi) {
    setColumnsRecorded(vol, std::vector<std::pair<glm::ivec2, glm::ivec2>>{{bLo, bHi}});
}

void WaterCoreGpu::setColumnsRecorded(Volume& vol, const std::vector<std::pair<glm::ivec2, glm::ivec2>>& rects, bool defer) {
    const size_t nc = static_cast<size_t>(vol.bn.x) * vol.bn.z;
    if (!vol.bricked || nc == 0 || rects.empty()) return;
    settle(vol);
    if (vol.colRecorded.size() != nc) vol.colRecorded.assign(nc, 0);
    for (const auto& [bLo, bHi] : rects)
        for (int bz = std::max(0, bLo.y); bz <= std::min(vol.bn.z - 1, bHi.y); ++bz)
            for (int bx = std::max(0, bLo.x); bx <= std::min(vol.bn.x - 1, bHi.x); ++bx) vol.colRecorded[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz] = 1;
    vol.anyRecorded = true;
    // freed NOW, not at the next call: a body whose every column is frozen is asleep and runs no residency - its recorded bricks
    // would keep their water (counted twice, drawn twice) until something woke it. Every other brick keeps its residency.
    std::vector<char> need(vol.mapCount, 0);
    for (size_t m = 0; m < vol.mapCount; ++m) need[m] = vol.map[m] >= kFirstSlot ? 2 : (vol.map[m] == kGround ? 1 : 0);
    applyResidency(vol, need);
    if (vol.tablesDirty) {
        VkCommandBuffer cmd = (defer && m_pendingCmd) ? m_pendingCmd : beginCommands();
        if (defer) m_pendingCmd = cmd;
        writeTablesToStaging(vol);
        copy(cmd, vol.staging, vol.bricks, vol.counterOff * 4, vol.offBricks);
        if (defer) barrier(cmd); else submitAndWait(cmd);
        vol.tablesDirty = false;
    }
}

// The tile's water goes into fresh bricks NOW (one small submission), not at the next call: the manager clears the record in the
// same breath, so the water is in exactly one place at every moment (deferred, it was in neither for a call - the books missed
// 192 m^3 for three tiles). The seeded columns are QUIET (still water at rest): they freeze unless the moving water's margin
// reaches them - a seed counted as motion woke its neighbours, which woke theirs (one push woke all 8 tiles).
void WaterCoreGpu::seedNeedWalk(const Volume& vol, const WaterGrid& cells, SeedNeed& out, int redSkipBx) {
    out = SeedNeed{};
    const glm::ivec3 n = vol.spec.dims, off = cells.spec().origin - vol.spec.origin;
    const glm::ivec3 cLo = glm::max(off, glm::ivec3(0)), cHi = glm::min(off + glm::ivec3(cells.nx(), cells.ny(), cells.nz()) - 1, n - 1);
    out.off = off; out.vo = vol.o; out.dims = n; out.by = vol.by;
    if (!(cLo.x <= cHi.x && cLo.y <= cHi.y && cLo.z <= cHi.z)) return;
    const glm::ivec3 bLo3 = (cLo + vol.o) / vol.bs(), bHi3 = (cHi + vol.o) / vol.bs(), bn3 = bHi3 - bLo3 + 1;
    out.bLo3 = bLo3; out.bn3 = bn3;
    std::vector<int>& rec = out.rec;
    rec.assign(static_cast<size_t>(bn3.x) * bn3.y * bn3.z * 7, -1);
    // 58.10: seedColumns' tall collapse (27.22 TC4) read, not applied: a column with Hc > 1 holds its water [T-Hc+1, T] summed into T
    // (the same sum, the same order) and nothing below. The heights used are kept: the walk stands only while they are the volume's.
    const bool tall = (vol.tallActive || vol.tallPending == 1) && vol.tallH.size() == vol.dColumns && vol.tallY >= 0 && !s_seedSkipsTallCollapseForTest;
    const int T = vol.tallY - off.y;
    std::vector<float> tallSum;
    if (tall) {
        out.tall = true; out.tallY = vol.tallY;
        out.tallH.assign(static_cast<size_t>(cells.nx()) * cells.nz(), 0);
        tallSum.assign(out.tallH.size(), 0.0f);
        for (int z = 0; z < cells.nz(); ++z) for (int x = 0; x < cells.nx(); ++x) {
            const int vx = x + off.x, vz = z + off.z;
            if (vx < 0 || vz < 0 || vx >= n.x || vz >= n.z || T < 0 || T >= cells.ny()) continue;
            const int Hc = vol.tallH[static_cast<size_t>(vx) + static_cast<size_t>(n.x) * vz];
            const size_t ci = static_cast<size_t>(x) + static_cast<size_t>(cells.nx()) * z;
            out.tallH[ci] = Hc;
            if (Hc <= 1) continue;
            float sum = 0.0f;
            for (int y = std::max(0, T - Hc + 1); y <= T; ++y) sum += cells.f(x, y, z);
            tallSum[ci] = sum;
        }
    }
    auto fAt = [&](int x, int y, int z) -> float {
        if (tall) {
            const size_t ci = static_cast<size_t>(x) + static_cast<size_t>(cells.nx()) * z;
            const int Hc = out.tallH[ci];
            if (Hc > 1 && y >= std::max(0, T - Hc + 1) && y <= T) return y == T ? tallSum[ci] : 0.0f;
        }
        return cells.f(x, y, z);
    };
    // 58.3: the y / z brick and offset once a row, x by shifts (the cells are inside the volume: q >= 0) - a divide and a
    // modulo per axis per wet cell was 3.0-3.4 ms of a live wake
    for (int z = cLo.z - off.z; z <= cHi.z - off.z; ++z) for (int y = cLo.y - off.y; y <= cHi.y - off.y; ++y) {
        const int qy = off.y + y + vol.o.y, qz = off.z + z + vol.o.z;
        const int byr = qy / vol.by - bLo3.y, ly = qy % vol.by, bzr = (qz >> 3) - bLo3.z, lz = qz & 7;
        const size_t rowBase = static_cast<size_t>(bn3.x) * (byr + static_cast<size_t>(bn3.y) * bzr);
        const int dy0 = ly, dy1 = vol.by - 1 - ly, dz0 = lz, dz1 = 7 - lz;
        for (int x = cLo.x - off.x; x <= cHi.x - off.x; ++x) {
            if (fAt(x, y, z) == 0.0f) continue;
            const int qx = off.x + x + vol.o.x;
            if ((qx >> 3) == redSkipBx) continue;
            const int lx = qx & 7;
            int* r = &rec[(static_cast<size_t>((qx >> 3) - bLo3.x) + rowBase) * 7];
            if (r[0] < 0) { r[0] = 1; for (int k = 1; k < 7; ++k) r[k] = 7; }
            r[1] = std::min(r[1], lx); r[2] = std::min(r[2], 7 - lx);
            r[3] = std::min(r[3], dy0); r[4] = std::min(r[4], dy1);
            r[5] = std::min(r[5], dz0); r[6] = std::min(r[6], dz1);
        }
    }
    out.valid = true;
}

void WaterCoreGpu::seedColumns(Volume& vol, WaterGrid cells, const glm::ivec2& bLo, const glm::ivec2& bHi, bool defer, const SeedNeed* pre) {
    std::vector<WaterGrid> batch;
    batch.push_back(std::move(cells));
    seedColumnBatch(vol, std::move(batch), {{bLo, bHi}}, defer, {pre});
}

void WaterCoreGpu::seedColumnPair(Volume& vol, WaterGrid first, WaterGrid second, const glm::ivec2& bLo, const glm::ivec2& bHi, bool defer,
                                  const SeedNeed* firstNeed, const SeedNeed* secondNeed) {
    std::vector<WaterGrid> batch;
    batch.push_back(std::move(first)); batch.push_back(std::move(second));
    seedColumnBatch(vol, std::move(batch), {{bLo, bHi}}, defer, {firstNeed, secondNeed});
}

void WaterCoreGpu::seedColumnBatch(Volume& vol, std::vector<WaterGrid> grids,
                                   const std::vector<std::pair<glm::ivec2, glm::ivec2>>& rects, bool defer,
                                   const std::vector<const SeedNeed*>& pres) {
    const size_t nc = static_cast<size_t>(vol.bn.x) * vol.bn.z;
    if (!vol.bricked || vol.colRecorded.size() != nc || grids.empty()) return;
    double preparationSeedM3 = 0.0;
    if (vol.preparationHold) for (const WaterGrid& cells : grids) preparationSeedM3 += cells.totalMass();
    const auto tq0 = std::chrono::steady_clock::now();
    settle(vol);
    s_tileGpuMs.seedSettle = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tq0).count();
    const auto tq1 = std::chrono::steady_clock::now();
    auto sq = tq1;   // 58.3: the seed's need part, split
    auto sLap = [&sq](const char* n) { const auto t = std::chrono::steady_clock::now(); WaterHostProfile::add(n, std::chrono::duration<double, std::milli>(t - sq).count()); sq = t; };
    if (vol.colQuiet.size() != nc) vol.colQuiet.assign(nc, 0);
    for (const auto& rect : rects) {
        const glm::ivec2& bLo = rect.first;
        const glm::ivec2& bHi = rect.second;
        for (int bz = std::max(0, bLo.y); bz <= std::min(vol.bn.z - 1, bHi.y); ++bz)
        for (int bx = std::max(0, bLo.x); bx <= std::min(vol.bn.x - 1, bHi.x); ++bx) {
            const size_t c = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
            vol.colRecorded[c] = 0;
            vol.colQuiet[c] = 1 << 20;   // at rest (the freeze test's count, far past restTicks)
        }
    }
    vol.anyRecorded = std::find(vol.colRecorded.begin(), vol.colRecorded.end(), 1) != vol.colRecorded.end();
    sLap("seed.0a flags");
    // 66 L6: retain the physical bottom encoded by the seed's first partial cell. A stored run bottom can cross a solver cell
    // even when the centre occupancy sample is air; without this value compaction mistakes the unsampled terrain below the water
    // for a buried void. This host-visible per-column buffer is written only after settle(), so the device never races it.
    bool tallHeightsChanged = false;
    if (vol.seedFloor.mapped) {
        auto* floors = static_cast<float*>(vol.seedFloor.mapped);
        for (WaterGrid& cells : grids) {
        const glm::ivec3 vo = cells.spec().origin - vol.spec.origin;
        const float hh = cells.h();
        for (int z = 0; z < cells.nz(); ++z) for (int x = 0; x < cells.nx(); ++x) {
            const int vx = x + vo.x, vz = z + vo.z;
            if (vx < 0 || vz < 0 || vx >= vol.spec.dims.x || vz >= vol.spec.dims.z) continue;
            int start = -1, surfaceStart = -1;
            bool inRun = false;
            for (int y = 0; y < cells.ny(); ++y) {
                const bool wet = cells.occ(x, y, z) != Occ::Solid && cells.f(x, y, z) > 1e-6f;
                if (wet && !inRun) { start = y; inRun = true; }
                if (!wet && inRun) { surfaceStart = start; inRun = false; }
            }
            if (inRun) surfaceStart = start;
            float floorY = 0.0f;
            if (surfaceStart >= 0) {
                const float firstFill = std::clamp(cells.f(x, surfaceStart, z), 0.0f, 1.0f);
                floorY = (static_cast<float>(cells.spec().origin.y + surfaceStart + 1) - firstFill) * hh;
            }
            float& dst = floors[static_cast<size_t>(vx) + static_cast<size_t>(vol.spec.dims.x) * vz];
            const float oldFloor = dst;
            if (dst == 0.0f && floorY != 0.0f) ++vol.seedFloorColumns;
            else if (dst != 0.0f && floorY == 0.0f) --vol.seedFloorColumns;
            dst = floorY; vol.anySeedFloor = vol.seedFloorColumns > 0;
            if (vol.tallActive && oldFloor != floorY) tallHeightsChanged = true;
        }
        // 66 L8: a patch can have selected its tall representation while all of these tiles were still in the record. Its old
        // heights then reach the current terrain bed, including cavities the stored run had already resolved. Clamp those empty
        // recorded columns before their water is collapsed into the tall layer; the next pending collapse uploads these heights.
        if ((vol.tallActive || vol.tallPending == 1) && vol.tallH.size() == vol.dColumns && vol.tallY >= 0) {
            const glm::ivec3 vo = cells.spec().origin - vol.spec.origin;
            for (int z = 0; z < cells.nz(); ++z) for (int x = 0; x < cells.nx(); ++x) {
                const int vx = x + vo.x, vz = z + vo.z;
                if (vx < 0 || vz < 0 || vx >= vol.spec.dims.x || vz >= vol.spec.dims.z) continue;
                const size_t ci = static_cast<size_t>(vx) + static_cast<size_t>(vol.spec.dims.x) * vz;
                if (floors[ci] == 0.0f) continue;
                const int firstWet = static_cast<int>(std::floor(floors[ci] / vol.spec.h + 1e-5f)) - vol.spec.origin.y;
                const int cap = std::max(1, vol.tallY - firstWet + 1);
                if (vol.tallH[ci] > cap) { vol.tallH[ci] = cap; tallHeightsChanged = true; }
            }
            if (tallHeightsChanged) {
                vol.tallColumns = 0; for (int hgt : vol.tallH) vol.tallColumns += hgt > 1 ? 1 : 0;
            }
        }
        }
    }
    // 27.22 TC4: with tall cells, a seeded column's water under the floor goes into its tall cell (the bricks there read the ground)
    const bool tallApplies = (vol.tallActive || vol.tallPending == 1) && vol.tallH.size() == vol.dColumns && vol.tallY >= 0 && !s_seedSkipsTallCollapseForTest;   // seedNeedWalk's rule too
    if (tallApplies) {
        for (WaterGrid& cells : grids) {
        const glm::ivec3 nn = vol.spec.dims, o2 = cells.spec().origin - vol.spec.origin;
        const int T = vol.tallY - o2.y;
        for (int z = 0; z < cells.nz(); ++z) for (int x = 0; x < cells.nx(); ++x) {
            const int vx = x + o2.x, vz = z + o2.z;
            if (vx < 0 || vz < 0 || vx >= nn.x || vz >= nn.z || T < 0 || T >= cells.ny()) continue;
            const int Hc = vol.tallH[static_cast<size_t>(vx) + static_cast<size_t>(nn.x) * vz];
            if (Hc <= 1) continue;
            float sum = 0.0f;
            for (int y = std::max(0, T - Hc + 1); y <= T; ++y) { sum += cells.f(x, y, z); cells.f(x, y, z) = 0.0f; }
            cells.f(x, T, z) = sum;
        }
        }
    }
    // the seed's bricks (and a ring of halo, as an upload's) stored, then its fills written into them - over the TILE's cells only
    // (27.19: a whole-volume dense fill, allocated, zeroed and walked twice, was 9-10 ms of a wake on the 46 x 28 m bench pond)
    const glm::ivec3 n = vol.spec.dims;
    auto inVol = [&](const glm::ivec3& c) { return c.x >= 0 && c.y >= 0 && c.z >= 0 && c.x < n.x && c.y < n.y && c.z < n.z; };
    sLap("seed.0b tall collapse");
    std::vector<char> need(vol.mapCount, 0);
    for (size_t m = 0; m < vol.mapCount; ++m) need[m] = vol.map[m] >= kFirstSlot ? 2 : (vol.map[m] == kGround ? 1 : 0);   // the rest stays as it is
    sLap("seed.0c need init");
    std::vector<int> redSkipBx(grids.size(), -1);   // 51.9 TEST ONLY: s_seedNarrowShortForTest's dropped brick column
    if (!s_seedWholeMapForTest) {   // 51.9: the same rule over the bricks the seed's cells can lie in (the walk of the whole map for
        // one tile was 1.4 ms of a wake, 51.8); markNeed still reaches out over the whole map, and only raises need, so order is free
        for (size_t gi = 0; gi < grids.size(); ++gi) {
        WaterGrid& cells = grids[gi];
        const SeedNeed* pre = gi < pres.size() ? pres[gi] : nullptr;
        const glm::ivec3 off = cells.spec().origin - vol.spec.origin;
        const glm::ivec3 cLo = glm::max(off, glm::ivec3(0)), cHi = glm::min(off + glm::ivec3(cells.nx(), cells.ny(), cells.nz()) - 1, n - 1);
        if (cLo.x <= cHi.x && cLo.y <= cHi.y && cLo.z <= cHi.z) {
            if (s_seedNarrowShortForTest) redSkipBx[gi] = ((cHi + vol.o) / vol.bs()).x;
            // 58.10: the walk built ahead with the seed (off the frame) when its geometry is this volume's now; else walked here
            SeedNeed own;
            bool usePre = pre && pre->valid && !s_seedNeedPrebuiltOffForTest && redSkipBx[gi] < 0 && pre->off == off && pre->vo == vol.o
                          && pre->dims == n && pre->by == vol.by && pre->bLo3 == (cLo + vol.o) / vol.bs() && pre->tall == tallApplies;
            if (usePre && tallApplies) {   // walked with the tall heights the collapse above used, column by column
                usePre = pre->tallY == vol.tallY && pre->tallH.size() == static_cast<size_t>(cells.nx()) * cells.nz();
                for (int z = 0; z < cells.nz() && usePre; ++z) for (int x = 0; x < cells.nx() && usePre; ++x) {
                    const int vx = x + off.x, vz = z + off.z;
                    const int T = vol.tallY - off.y;
                    const int now = (vx < 0 || vz < 0 || vx >= n.x || vz >= n.z || T < 0 || T >= cells.ny()) ? 0 : vol.tallH[static_cast<size_t>(vx) + static_cast<size_t>(n.x) * vz];
                    usePre = pre->tallH[static_cast<size_t>(x) + static_cast<size_t>(cells.nx()) * z] == now;
                }
            }
            if (!usePre) { seedNeedWalk(vol, cells, own, redSkipBx[gi]); ++s_seedNeedStats.walked; } else ++s_seedNeedStats.used;
            const SeedNeed& sn = usePre ? *pre : own;
            const glm::ivec3 bLo3 = sn.bLo3, bn3 = sn.bn3;
            const std::vector<int>& rec = sn.rec;
            for (int bz = 0; bz < bn3.z; ++bz) for (int by = 0; by < bn3.y; ++by) for (int bx = 0; bx < bn3.x; ++bx) {
                const int* r = &rec[(static_cast<size_t>(bx) + static_cast<size_t>(bn3.x) * (by + static_cast<size_t>(bn3.y) * bz)) * 7];
                if (r[0] < 0) continue;
                const glm::ivec3 b = bLo3 + glm::ivec3(bx, by, bz);
                need[static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z)] = 2;
                markNeed(vol, need, b, r + 1, kB);
            }
        }
        }
        sLap("seed.0d nearest-wet walk");
    } else {   // needFromDenseFill's rule, over the seed's cells: per brick holding seed water, the nearest wet cell to each face
        std::vector<int> rec(vol.mapCount * 7, -1);
        for (WaterGrid& cells : grids) {
        const glm::ivec3 off = cells.spec().origin - vol.spec.origin;
        for (int z = 0; z < cells.nz(); ++z) for (int y = 0; y < cells.ny(); ++y) for (int x = 0; x < cells.nx(); ++x) {
            const glm::ivec3 c = off + glm::ivec3(x, y, z);
            if (cells.f(x, y, z) == 0.0f || !inVol(c)) continue;
            const glm::ivec3 q = c + vol.o, b = q / vol.bs(), l = q % vol.bs();
            int* r = &rec[(static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z)) * 7];
            if (r[0] < 0) { r[0] = 1; for (int k = 1; k < 7; ++k) r[k] = 7; }
            const int dd[6] = {l.x, 7 - l.x, l.y, vol.by - 1 - l.y, l.z, 7 - l.z};
            for (int k = 0; k < 6; ++k) r[1 + k] = std::min(r[1 + k], dd[k]);
        }
        }
        for (size_t m = 0; m < vol.mapCount; ++m) {
            const int* r = &rec[m * 7];
            if (r[0] < 0) continue;
            need[m] = 2;
            const glm::ivec3 b(static_cast<int>(m % vol.bn.x), static_cast<int>((m / vol.bn.x) % vol.bn.y), static_cast<int>(m / (static_cast<size_t>(vol.bn.x) * vol.bn.y)));
            markNeed(vol, need, b, r + 1, kB);
        }
    }
    sLap("seed.0e markNeed");
    auto tp = std::chrono::steady_clock::now();
    auto part = [&](int k) { const auto n = std::chrono::steady_clock::now(); s_tileGpuMs.seedPart[k] = std::chrono::duration<double, std::milli>(n - tp).count(); tp = n; };
    s_tileGpuMs.seedPart[0] = std::chrono::duration<double, std::milli>(tp - tq1).count();
    const size_t capBefore = vol.capacity;
    ensureCapacity(vol, need);   // 27.23 W1d.1
    if (vol.capacity != capBefore) ++s_tileGpuMs.seedGrows;   // 51.9b measurement
    const std::vector<int> fresh = applyResidency(vol, need);
    part(1);
    sq = std::chrono::steady_clock::now();   // 58.3 item 1: the fresh part (2.3 ms of a live tile wake), split
    // 58.3: deferred (a wake right before this volume's call) - recorded into the pending buffer the next submission sends first
    VkCommandBuffer cmd = (defer && m_pendingCmd) ? m_pendingCmd : beginCommands();
    if (defer) m_pendingCmd = cmd;
    if (tallHeightsChanged && vol.tallActive) {
        auto* hs = reinterpret_cast<int32_t*>(static_cast<char*>(vol.staging.mapped) + vol.offBricks) + vol.tallOff;
        for (size_t c = 0; c < vol.dColumns; ++c) hs[c] = packedTallHeight(vol, c);
        copy(cmd, vol.staging, vol.bricks, vol.dColumns * 4, vol.offBricks + vol.tallOff * 4, vol.tallOff * 4);
        barrier(cmd);
    }
    sLap("seed.2a begin commands");
    s_tileGpuMs.seedFresh = static_cast<int>(fresh.size());
    if (!fresh.empty()) { scatterSlots(vol, fresh, nullptr); sLap("seed.2b scatter occupancy + bodies"); recordSlotUploads(cmd, vol, fresh, true); sLap("seed.2c slot fills + copies"); }
    // Existing slots do not pass through recordSlotUploads. Refresh the slots containing this seed's virtual bed cell too, so
    // the pressure solve sees the recorded bed on the very first active frame regardless of whether residency was already there.
    std::vector<int> floorSlots;
    if (vol.seedFloor.mapped) {
        const auto* floors = static_cast<const float*>(vol.seedFloor.mapped);
        for (WaterGrid& cells : grids) {
        const glm::ivec3 off = cells.spec().origin - vol.spec.origin;
        for (int z = 0; z < cells.nz(); ++z) for (int x = 0; x < cells.nx(); ++x) {
            const int vx = x + off.x, vz = z + off.z;
            if (vx < 0 || vz < 0 || vx >= n.x || vz >= n.z) continue;
            const float floorY = floors[static_cast<size_t>(vx) + static_cast<size_t>(n.x) * vz];
            if (floorY == 0.0f) continue;
            const int y = static_cast<int>(std::floor(floorY / vol.spec.h + 1e-5f)) - vol.spec.origin.y - 1;
            if (y < 0 || y >= n.y) continue;
            const long i = storageIndex(vol, vx, y, vz);
            if (i >= static_cast<long>(kFirstSlot * vol.bc)) floorSlots.push_back(static_cast<int>(i / static_cast<long>(vol.bc)));
        }
        }
    }
    std::sort(floorSlots.begin(), floorSlots.end());
    floorSlots.erase(std::unique(floorSlots.begin(), floorSlots.end()), floorSlots.end());
    if (!fresh.empty() && !floorSlots.empty()) {
        // New slots already received this occupancy (including the exact seed-floor
        // override) through scatterSlots + recordSlotUploads above. Re-scattering
        // them here repeated the most expensive host pass and copied identical bytes.
        // applyResidency allocates fresh slots in ascending order.
        std::vector<int> existingFloorSlots;
        existingFloorSlots.reserve(floorSlots.size());
        std::set_difference(floorSlots.begin(), floorSlots.end(), fresh.begin(), fresh.end(),
                            std::back_inserter(existingFloorSlots));
        floorSlots = std::move(existingFloorSlots);
    }
    recordOccupancyUploads(cmd, vol, std::move(floorSlots));
    sLap("seed.2d existing floor occupancy");
    barrier(cmd);
    part(2);
    auto* sf = reinterpret_cast<float*>(static_cast<char*>(vol.staging.mapped));
    std::vector<int> touched;
    double unplaced = 0.0;
    const double h3 = static_cast<double>(vol.spec.h) * vol.spec.h * vol.spec.h;
    if (!s_seedWholeMapForTest) {   // 51.9: one walk - a slot is zeroed whole on its first touch, then written (three walks were 2.7 ms)
        std::vector<char> zeroed;
        // 58.3: storageIndex's rule with the y / z part once a row and the slot looked up once a brick (1.8-2.3 ms of a live wake)
        for (size_t gi = 0; gi < grids.size(); ++gi) {
        WaterGrid& cells = grids[gi];
        const glm::ivec3 off = cells.spec().origin - vol.spec.origin;
        for (int z = 0; z < cells.nz(); ++z) for (int y = 0; y < cells.ny(); ++y) {
            const int cy = off.y + y, cz = off.z + z;
            if (cy < 0 || cz < 0 || cy >= n.y || cz >= n.z) continue;   // !inVol
            const int qy = cy + vol.o.y, qz = cz + vol.o.z;
            const bool rowOut = qy < 0 || qz < 0 || qy / vol.by >= vol.bn.y || (qz >> 3) >= vol.bn.z;
            const size_t rowMap = rowOut ? 0 : static_cast<size_t>(vol.bn.x) * (qy / vol.by + static_cast<size_t>(vol.bn.y) * (qz >> 3));
            const long inBrick = 8 * (qz & 7) + 64 * (qy & (vol.by - 1));
            int lastB = -1, lastSlot = 0;
            for (int x = 0; x < cells.nx(); ++x) {
            const float f = cells.f(x, y, z);
            const int cx = off.x + x;
            if (f == 0.0f || cx < 0 || cx >= n.x || ((cx + vol.o.x) >> 3) == redSkipBx[gi]) continue;
            const int qx = cx + vol.o.x, bx = qx >> 3;
            if (!rowOut && qx >= 0 && bx < vol.bn.x && bx != lastB) { lastB = bx; lastSlot = vol.map[static_cast<size_t>(bx) + rowMap]; }
            if (rowOut || qx < 0 || bx >= vol.bn.x || lastSlot < static_cast<int>(kFirstSlot)) { unplaced += f * h3; continue; }   // a full capacity: counted, never silent
            const long i = static_cast<long>(lastSlot) * static_cast<long>(vol.bc) + (qx & 7) + inBrick;
            const int slot = lastSlot;
            if (static_cast<size_t>(slot) >= zeroed.size()) zeroed.resize(static_cast<size_t>(slot) + 1, 0);
            if (!zeroed[static_cast<size_t>(slot)]) {
                zeroed[static_cast<size_t>(slot)] = 1; touched.push_back(slot);
                std::memset(sf + static_cast<size_t>(slot) * vol.bc, 0, vol.bc * sizeof(float));
            }
            sf[i] = f;
            }
        }
        }
    } else {
    for (WaterGrid& cells : grids) {
    const glm::ivec3 off = cells.spec().origin - vol.spec.origin;
    for (int z = 0; z < cells.nz(); ++z) for (int y = 0; y < cells.ny(); ++y) for (int x = 0; x < cells.nx(); ++x) {
        const glm::ivec3 c = off + glm::ivec3(x, y, z);
        if (cells.f(x, y, z) == 0.0f || !inVol(c)) continue;
        const long i = storageIndex(vol, c.x, c.y, c.z);
        if (i < static_cast<long>(kFirstSlot * vol.bc)) continue;
        const int slot = static_cast<int>(i / static_cast<long>(vol.bc));
        if (touched.empty() || touched.back() != slot) touched.push_back(slot);   // 27.19: a find per wet cell was ~1-2 ms a tile
    }
    }
    std::sort(touched.begin(), touched.end());
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    for (int slot : touched) std::memset(sf + static_cast<size_t>(slot) * vol.bc, 0, vol.bc * sizeof(float));   // each touched slot written whole
    for (WaterGrid& cells : grids) {
    const glm::ivec3 off = cells.spec().origin - vol.spec.origin;
    for (int z = 0; z < cells.nz(); ++z) for (int y = 0; y < cells.ny(); ++y) for (int x = 0; x < cells.nx(); ++x) {
        const glm::ivec3 c = off + glm::ivec3(x, y, z);
        const float f = cells.f(x, y, z);
        if (f == 0.0f || !inVol(c)) continue;
        const long i = storageIndex(vol, c.x, c.y, c.z);
        if (i < static_cast<long>(kFirstSlot * vol.bc)) { unplaced += f * h3; continue; }   // a full capacity: counted, never silent
        sf[i] = f;
    }
    }
    }
    vol.seedUnplacedM3 += unplaced;
    if (vol.preparationHold) {
        // A preparation-only call intentionally skips the reduction pass. Keep the host
        // ledger exact while record tiles are transferred into the inert patch; the first
        // physical call replaces this accumulated value with the device reduction.
        vol.lastStats.totalMass += std::max(0.0, preparationSeedM3 - unplaced);
        vol.lastStats.asleep = true;
        vol.lastStats.bricks = vol.storedCount;
        vol.lastStats.capacity = static_cast<int>(vol.capacity);
        vol.haveLast = true;
    }
    s_tileGpuMs.seedTouched = static_cast<int>(touched.size());
    std::sort(touched.begin(), touched.end());
    for (size_t a = 0; a < touched.size();) {
        size_t e = a + 1;
        while (e < touched.size() && touched[e] == touched[e - 1] + 1) ++e;
        const VkDeviceSize first = static_cast<VkDeviceSize>(touched[a]) * vol.bc * 4, bytes = static_cast<VkDeviceSize>(e - a) * vol.bc * 4;
        copy(cmd, vol.staging, vol.f, bytes, first, first);
        // fPrev too: the freeze test's |f - fPrev| covers every stored brick, but fPrev is refreshed only for the STEPPED ones - a
        // seeded column is frozen, so its fPrev stayed at the allocation's 0 and it read |df| = 1 every call: moving, its margin woke
        // its neighbours, whose seeds did the same (one push woke all 24 tiles of the bench pond in under 2 s, live)
        if (!s_seedSkipsFPrevForTest) copy(cmd, vol.staging, vol.fPrev, bytes, first, first);
        a = e;
    }
    part(3);
    if (vol.tablesDirty) { writeTablesToStaging(vol); copy(cmd, vol.staging, vol.bricks, vol.counterOff * 4, vol.offBricks); vol.tablesDirty = false; }
    part(4);
    s_tileGpuMs.seedHost = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tq1).count();
    const auto tq2 = std::chrono::steady_clock::now();
    if (defer) { barrier(cmd); ++s_tileGpuMs.seedsDeferred; }   // the step (or any submission) carries it, the copies first
    else submitAndWait(cmd);
    s_tileGpuMs.seedSubmit = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tq2).count();
    {   auto& T = s_tileGpuMs; ++T.seeds;   // 51.9b measurement: the worst of each part since the last reset
        T.seedSettleMax = std::max(T.seedSettleMax, T.seedSettle); T.seedHostMax = std::max(T.seedHostMax, T.seedHost);
        T.seedSubmitMax = std::max(T.seedSubmitMax, T.seedSubmit); for (int k = 0; k < 5; ++k) T.seedPartMax[k] = std::max(T.seedPartMax[k], T.seedPart[k]); }
    vol.recordValid = false;   // the next residency keeps every stored brick (its record predates the seed)
    vol.surfaceFullNext = true;   // 27.15: the seeded columns are frozen, their surface must still be drawn
    vol.unitsFullNext = true;     // 27.23 W1e: ... and weighed
    vol.tablesDirty = true;    // the frozen bits follow at the next call
}

// 26.31 THE PARTIAL WAKE (docs/WaterCore.md 26.31). Per brick column: the volume's own sleep test on the last collected unit map
// (KE / mass < keWake and max |df| < maxDeltaFQuiet), counted in ticks; MOVING = not yet quiet for restTicks, or woken since
// the last call; AWAKE = moving grown by kPartialWakeMargin columns (Chebyshev); the rest FROZEN. A change re-uploads the tables
// (the frozen bit). No awake column: the volume is asleep (nothing steps) until a wake.
void WaterCoreGpu::updatePartialWake(Volume& vol, const SolverParams& params) {
    const size_t nc = static_cast<size_t>(vol.bn.x) * vol.bn.z;
    if (!vol.partialWake || !vol.bricked || !vol.sparse || nc == 0) {
        if (vol.anyFrozen) { std::fill(vol.colFrozen.begin(), vol.colFrozen.end(), 0); vol.anyFrozen = false; vol.tablesDirty = true; }
        if (vol.anySettle) { std::fill(vol.colSettle.begin(), vol.colSettle.end(), 0); vol.anySettle = false; vol.settleCols = 0; vol.settleDirty = true; }   // 50.6f
        vol.awakeCols = vol.movingCols = vol.colCount; vol.frozenCols = 0;
        return;
    }
    // 51.3: each sized on its own - seedColumns sizes colQuiet alone (a patch's first tile is seeded before its first step)
    if (vol.colQuiet.size() != nc) vol.colQuiet.assign(nc, 0);
    if (vol.colFrozen.size() != nc) { vol.colFrozen.assign(nc, 0); vol.anyFrozen = false; }
    if (vol.colWake.size() != nc) vol.colWake.assign(nc, 0);
    if (vol.colWokeLast.size() != nc) vol.colWokeLast.assign(nc, 0);
    if (vol.colMovingLast.size() != nc) vol.colMovingLast.assign(nc, 0);
    if (vol.colAwakeLast.size() != nc) vol.colAwakeLast.assign(nc, 0);
    if (vol.colTransitionLast.size() != nc) vol.colTransitionLast.assign(nc, 0);
    std::copy(vol.colWake.begin(), vol.colWake.end(), vol.colWokeLast.begin());
    std::fill(vol.colTransitionLast.begin(), vol.colTransitionLast.end(), 0);
    vol.wakeAllLast = vol.wakeAllPending;
    const bool levelFresh = vol.unitsFresh;   // 58.15: the level rule reads this call's unit map only
    if (vol.unitsFresh && vol.hostUnits.size() == nc * vol.nuy) {
        for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
            double m = 0.0, k = 0.0; float d = 0.0f;
            for (size_t uy = 0; uy < vol.nuy; ++uy) {
                const glm::vec4& q = vol.hostUnits[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (uy + vol.nuy * static_cast<size_t>(bz))];
                k += q.x; d = std::max(d, q.y); m += q.z;
            }
            const double qs = static_cast<double>(s_columnQuietScale);   // 26.34: the freeze test's thresholds (1 = the volume's own)
            const size_t ci = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
            const double rate = s_freezePerTickForTest ? 1.0 : static_cast<double>(vol.unitsDt) * 60.0;   // 27.26: |df| a tick at this dt
            const bool energyQuiet = m < 1e-3 || k / m < params.keWake * qs;
            const bool quiet = energyQuiet && (m < 1e-3 || d < params.maxDeltaFQuiet * qs * rate);
            if (vol.colEnergyQuiet.size() != nc) vol.colEnergyQuiet.assign(nc, 0);
            vol.colEnergyQuiet[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz] = energyQuiet ? 1 : 0;   // 50.6f
            int& qt = vol.colQuiet[ci];
            const int add = s_freezePerTickForTest ? vol.unitsTicks * kQuietUnitsPerTick
                                                   : std::max(1, static_cast<int>(std::lround(static_cast<double>(vol.unitsTicks) * vol.unitsDt * 600.0)));
            qt = quiet ? std::min(qt + add, 1 << 30) : 0;
        }
        vol.unitsFresh = false;
    }
    // §27 W1b: a RECORDED column holds no cells - it never moves by itself (a whole-volume wake does not unrecord the body); an
    // explicit wake box or the awake margin reaching it asks the manager to seed its tile from the record
    const bool anyRec = vol.anyRecorded && vol.colRecorded.size() == nc;
    auto wantSeed = [&](size_t c) { if (std::find(vol.recordedWakes.begin(), vol.recordedWakes.end(), static_cast<int>(c)) == vol.recordedWakes.end()) vol.recordedWakes.push_back(static_cast<int>(c)); };
    if (vol.wakeAllPending) { std::fill(vol.colQuiet.begin(), vol.colQuiet.end(), 0); vol.wakeAllPending = false; }
    for (size_t c = 0; c < nc; ++c) if (vol.colWake[c]) {
        vol.colQuiet[c] = 0; vol.colWake[c] = 0; if (anyRec && vol.colRecorded[c]) wantSeed(c);
        if (vol.colLevelCool.size() == nc) vol.colLevelCool[c] = 0;   // 58.16: a new disturbance re-arms the level rule here
    }
    // moving -> awake: grown along x, then along z (separable Chebyshev dilation)
    const int M = kPartialWakeMargin;
    std::vector<char> moving(nc), rowGrown(nc, 0), awake(nc, 0);
    int nMoving = 0;
    const int restTicks = (s_columnRestTicks > 0 ? s_columnRestTicks : params.restTicks);   // 27.14 (1/60 s ticks)
    const long restUnits = static_cast<long>(restTicks) * kQuietUnitsPerTick;   // 27.26: in quiet units
    for (size_t c = 0; c < nc; ++c) { moving[c] = vol.colQuiet[c] < restUnits && !(anyRec && vol.colRecorded[c]); nMoving += moving[c]; }
    if (anyRec) {   // 58.3 measurement: moving water beside a column still recorded (a wall to it) - the margin's wake came too late
        long touching = 0;
        for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
            if (!moving[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz]) continue;
            bool at = false;
            for (int z = std::max(0, bz - 1); z <= std::min(vol.bn.z - 1, bz + 1) && !at; ++z)
                for (int x = std::max(0, bx - 1); x <= std::min(vol.bn.x - 1, bx + 1); ++x)
                    if (vol.colRecorded[static_cast<size_t>(x) + static_cast<size_t>(vol.bn.x) * z]) { at = true; break; }
            touching += at;
        }
        if (touching) { ++s_movingAtRecorded.calls; s_movingAtRecorded.columns += touching; }
    }
    for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
        if (!moving[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz]) continue;
        for (int x = std::max(0, bx - M); x <= std::min(vol.bn.x - 1, bx + M); ++x) rowGrown[static_cast<size_t>(x) + static_cast<size_t>(vol.bn.x) * bz] = 1;
    }
    for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
        if (!rowGrown[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz]) continue;
        for (int z = std::max(0, bz - M); z <= std::min(vol.bn.z - 1, bz + M); ++z) awake[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * z] = 1;
    }
    // 51 S1: beyond the disturbance radius of every live centre a column is never woken (moving or by the margin): it stays frozen, a
    // wall the band's absorbed wave meets with nothing left to reflect - the simulated area is the disc, whatever the body's size.
    // Standing water only (as the band); with no live centre, nothing is capped (the whole body as before).
    // 58.15: while a level step spreads (vol.levelSpreadCalls) the disc does not cap the wake - a level difference does not decay
    if (s_disturbanceRadiusM > 0.0f && !vol.discCentres.empty() && vol.sourceCount == 0 && params.bedManning <= 0.0f && vol.levelSpreadCalls <= 0) {
        const float rCells = std::max(s_disturbanceRadiusM, s_disturbanceBandM + 2.0f) / vol.spec.h;
        for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
            const size_t ci = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
            if (!awake[ci]) continue;
            // the brick column's nearest point to each centre (a column the disc reaches at all stays eligible)
            const float x0 = bx * 8.0f - vol.o.x, z0 = bz * 8.0f - vol.o.z;
            bool inside = false;
            for (const glm::vec2& c : vol.discCentres) {
                const float dx = std::max({x0 - c.x, 0.0f, c.x - (x0 + 8.0f)}), dz = std::max({z0 - c.y, 0.0f, c.y - (z0 + 8.0f)});
                if (dx * dx + dz * dz <= rCells * rCells) { inside = true; break; }
            }
            if (!inside) awake[ci] = 0;
        }
    }
    // 58.15: a LEVEL STEP wakes the frozen side. A frozen column passes the rest test on its own water; beside an awake column that
    // has SETTLED (energy-quiet) at another level it is still a wall holding a step (the patch clip's dark line, 33.9 mm). After
    // s_levelWakeCalls calls in a row with |level difference| > s_levelWakeMm it becomes moving (not capped by the disc: a level
    // difference does not decay, it must spread; the box bounds it). Level = the topmost wet unit's base + its sum f / 64 cells, read
    // only where the unit under it is full (a CLEAN column - no ground or shore in it). Re-arms after s_levelWakeCooldown calls.
    if (s_levelWakeMm > 0.0f && levelFresh && vol.hostUnits.size() == nc * vol.nuy && vol.colEnergyQuiet.size() == nc) {
        if (vol.colStepCalls.size() != nc) vol.colStepCalls.assign(nc, 0);
        if (vol.colLevelCool.size() != nc) vol.colLevelCool.assign(nc, 0);
        std::vector<float> level(nc, -1.0f);
        for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
            const size_t ci = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
            auto unitF = [&](size_t uy) { return vol.hostUnits[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (uy + vol.nuy * static_cast<size_t>(bz))].z; };
            for (size_t uy = vol.nuy; uy-- > 0;) {
                const float f = unitF(uy);
                if (f <= 1e-4f) continue;
                if (uy > 0 && unitF(uy - 1) >= 127.5f) level[ci] = 2.0f * static_cast<float>(uy) + std::min(f, 128.0f) / 64.0f;
                break;
            }
        }
        const float thr = s_levelWakeMm * 0.001f / vol.spec.h;   // cells
        const int dx4[4] = {1, -1, 0, 0}, dz4[4] = {0, 0, 1, -1};
        bool anyStep = false;
        for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
            const size_t ci = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
            if (awake[ci] || level[ci] < 0.0f) { vol.colStepCalls[ci] = 0; continue; }
            bool step = false;
            for (int k = 0; k < 4 && !step; ++k) {
                const int nx = bx + dx4[k], nz = bz + dz4[k];
                if (nx < 0 || nz < 0 || nx >= vol.bn.x || nz >= vol.bn.z) continue;
                const size_t ni = static_cast<size_t>(nx) + static_cast<size_t>(vol.bn.x) * nz;
                step = awake[ni] && vol.colEnergyQuiet[ni] && level[ni] >= 0.0f && std::abs(level[ni] - level[ci]) > thr;
            }
            vol.colStepCalls[ci] = step ? vol.colStepCalls[ci] + 1 : 0;
            anyStep = anyStep || (step && vol.colLevelCool[ci] == 0);   // a column woken and still stepped (a misread) does not hold the disc lifted
            const bool spreading = vol.levelSpreadCalls > 0;   // once a step has been confirmed, every stepped column wakes at once
            if ((vol.colStepCalls[ci] >= s_levelWakeCalls || (spreading && step)) && vol.colLevelCool[ci] == 0) {
                vol.colQuiet[ci] = 0; vol.colStepCalls[ci] = 0; vol.colLevelCool[ci] = s_levelWakeCooldown;
                if (anyRec && vol.colRecorded[ci]) wantSeed(ci); else awake[ci] = 1;
                ++vol.levelWakes;
                vol.levelSpreadCalls = s_levelWakeHold;
            }
        }
        if (vol.levelSpreadCalls > 0 && !anyStep) {   // no frozen column at a step: the awake water still differs? (it is still evening out)
            // NEIGHBOURING settled awake columns only (a whole patch's lo / hi read a splash's settling water as a step - 58.16: no
            // patch slept). A broad gradient left when the disc returns is under thr per column: no line to draw
            for (int bz = 0; bz < vol.bn.z && !anyStep; ++bz) for (int bx = 0; bx + 1 < vol.bn.x || bz + 1 < vol.bn.z; ++bx) {
                if (bx >= vol.bn.x) break;
                const size_t ci = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
                if (!awake[ci] || level[ci] < 0.0f) continue;   // moving or not: the level is still flowing in (only after a CONFIRMED step)
                for (int k = 0; k < 2 && !anyStep; ++k) {
                    const int nx = bx + (k == 0), nz = bz + (k == 1);
                    if (nx >= vol.bn.x || nz >= vol.bn.z) continue;
                    const size_t ni = static_cast<size_t>(nx) + static_cast<size_t>(vol.bn.x) * nz;
                    anyStep = awake[ni] && level[ni] >= 0.0f && std::abs(level[ni] - level[ci]) > thr;
                }
                if (anyStep) break;
            }
        }
        if (anyStep && vol.levelSpreadCalls > 0) vol.levelSpreadCalls = s_levelWakeHold;   // still a step somewhere: keep the disc lifted
        else if (vol.levelSpreadCalls > 0) --vol.levelSpreadCalls;
    }
    // 58.3: a RECORDED column is asked for its seed when moving water is within s_recordAskMargin columns (>= the awake margin): the
    // ask runs ahead of the wall, so the tile wakes paced (s_tileWakesPerCall a call) still land before the wave does. The same
    // disturbance disc bounds it (beyond it nothing wakes)
    std::vector<char> ask;
    const int MA = std::max(M, s_recordAskMargin);
    if (anyRec && MA > M) {
        std::vector<char> grown(nc, 0);
        ask.assign(nc, 0);
        for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
            if (!moving[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz]) continue;
            for (int x = std::max(0, bx - MA); x <= std::min(vol.bn.x - 1, bx + MA); ++x) grown[static_cast<size_t>(x) + static_cast<size_t>(vol.bn.x) * bz] = 1;
        }
        for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
            if (!grown[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz]) continue;
            for (int z = std::max(0, bz - MA); z <= std::min(vol.bn.z - 1, bz + MA); ++z) ask[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * z] = 1;
        }
        if (s_disturbanceRadiusM > 0.0f && !vol.discCentres.empty() && vol.sourceCount == 0 && params.bedManning <= 0.0f && vol.levelSpreadCalls <= 0) {
            const float rCells = std::max(s_disturbanceRadiusM, s_disturbanceBandM + 2.0f) / vol.spec.h;
            for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
                const size_t ci = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
                if (!ask[ci]) continue;
                const float x0 = bx * 8.0f - vol.o.x, z0 = bz * 8.0f - vol.o.z;
                bool inside = false;
                for (const glm::vec2& c : vol.discCentres) {
                    const float dx = std::max({x0 - c.x, 0.0f, c.x - (x0 + 8.0f)}), dz = std::max({z0 - c.y, 0.0f, c.y - (z0 + 8.0f)});
                    if (dx * dx + dz * dz <= rCells * rCells) { inside = true; break; }
                }
                if (!inside) ask[ci] = 0;
            }
        }
    }
    bool changed = false; int nFrozen = 0, nAwake = 0;
    std::copy(moving.begin(), moving.end(), vol.colMovingLast.begin());
    std::copy(awake.begin(), awake.end(), vol.colAwakeLast.begin());
    for (size_t c = 0; c < nc; ++c) {
        if (anyRec && vol.colRecorded[c] && !s_recordedOpenForTest) {   // stays frozen (no cells) until its seed lands; the margin reaching it asks for one
            if (awake[c] || (!ask.empty() && ask[c])) wantSeed(c);
            if (!vol.colFrozen[c]) { vol.colFrozen[c] = 1; changed = true; }
            continue;
        }
        const char fz = awake[c] ? 0 : 1;
        if (fz != vol.colFrozen[c]) {
            vol.colTransitionLast[c] = fz ? -1 : 1;
            vol.colFrozen[c] = fz; changed = true;
            if (fz && s_freezeZeroesVelocity) vol.newlyFrozen.push_back(static_cast<int>(c));
        }
    }
    ++vol.partialWakeSerial;
    // counted over the STORED columns (the column table), not the box
    for (const int packed : vol.colEntries) {
        const size_t c = static_cast<size_t>(packed & 1023) + static_cast<size_t>(vol.bn.x) * static_cast<size_t>((packed >> 10) & 1023);
        if (c >= nc) continue;
        if (vol.colFrozen[c]) ++nFrozen; else ++nAwake;
    }
    vol.anyFrozen = nFrozen > 0;
    if (changed) vol.tablesDirty = true;
    vol.awakeCols = nAwake; vol.frozenCols = nFrozen; vol.movingCols = nMoving;
    {   // 50.6f: SETTLING = stored, awake, quiet by energy (only its level still moves)
        if (vol.colSettle.size() != nc) { vol.colSettle.assign(nc, 0); vol.settleDirty = true; }
        std::vector<char> stored(nc, 0);
        for (const int packed : vol.colEntries) {
            const size_t c = static_cast<size_t>(packed & 1023) + static_cast<size_t>(vol.bn.x) * static_cast<size_t>((packed >> 10) & 1023);
            if (c < nc) stored[c] = 1;
        }
        int nSettle = 0;
        for (size_t c = 0; c < nc; ++c) {   // a column not stored is not settling
            const char s = (s_columnSettle && stored[c] && !vol.colFrozen[c] && vol.colEnergyQuiet.size() == nc && vol.colEnergyQuiet[c]) ? 1 : 0;
            if (s != vol.colSettle[c]) { vol.colSettle[c] = s; vol.settleDirty = true; }
            nSettle += s;
        }
        vol.settleCols = nSettle; vol.anySettle = nSettle > 0;
    }
    // 66: a frozen BRICK column is a wall to the solver, but not to a resting level. Exchange only across the real 1/8 m
    // sub-columns which meet at that brick face. The old aggregate rule inferred one surface from 8x8 columns and applied its
    // delta to all 64. On an irregular lake bed that filled low caves and emptied unrelated surface runs: the brick ledger stayed
    // balanced while the visible lake acquired metre-deep troughs. The collected dense surface is the authority here.
    vol.levelExchangePending = false;
    const bool levelEligible = s_levelExchange && levelFresh && vol.levelDelta.mapped && nFrozen > 0 && nAwake > 0
                               && vol.sourceCount == 0 && params.bedManning <= 0.0f && vol.hostSurfaceDenseValid
                               && vol.hostSurfaceDense.size() == vol.dColumns;
    if (levelEligible) vol.levelExchangeElapsed += std::max(0.0, static_cast<double>(vol.unitsDt) * static_cast<double>(vol.unitsTicks));
    else vol.levelExchangeElapsed = 0.0;
    if (levelEligible && vol.levelExchangeElapsed + 1e-9 >= static_cast<double>(s_levelExchangeIntervalS)) {
        const int nx = vol.spec.dims.x, nz = vol.spec.dims.z;
        std::vector<double> level(vol.dColumns, -1.0), delta(vol.dColumns, 0.0);
        std::vector<double> roomUp(vol.dColumns, 0.0), waterDown(vol.dColumns, 0.0);
        const float* deviceRoom = vol.levelCapacityValid ? static_cast<const float*>(vol.levelDelta.mapped) : nullptr;
        std::vector<char> stored(nc, 0);
        for (const int packed : vol.colEntries) {
            const size_t ci = static_cast<size_t>(packed & 1023) + static_cast<size_t>(vol.bn.x) * static_cast<size_t>((packed >> 10) & 1023);
            if (ci < nc) stored[ci] = 1;
        }
        for (size_t c = 0; c < vol.dColumns; ++c) {
            const Core::Water::SurfaceColumn& s = vol.hostSurfaceDense[c];
            const int runs = std::min(static_cast<int>(s.runs + 0.5f), Core::Water::kSurfaceMaxRuns);
            // Maintenance is only for one connected resting free surface. Overhangs and separated pools stay with the solver.
            if (runs == 1 && s.top[0] > s.bottom[0]) {
                level[c] = static_cast<double>(s.top[0]) / vol.spec.h;
                waterDown[c] = std::max(0.0, static_cast<double>(s.top[0] - s.bottom[0]) / vol.spec.h);
                // Surface height cannot reveal sparse residency (especially over an irregular bed). The preceding fenced call
                // reports the exact contiguous room the device can fill without crossing solid or slot 0.
                roomUp[c] = deviceRoom ? std::max(0.0, static_cast<double>(deviceRoom[c])) : 0.0;
            }
        }
        const double interval = std::max(1e-3, static_cast<double>(s_levelExchangeIntervalS));
        const int passes = std::max(1, static_cast<int>(std::floor((vol.levelExchangeElapsed + 1e-9) / interval)));
        vol.levelExchangeElapsed = std::max(0.0, vol.levelExchangeElapsed - passes * interval);
        // For two isolated equal-capacity columns, each side moves ln(2)/4 of the difference per second: their difference halves
        // in 2 s. Fixed maintenance passes make a 3-tick editor call and an 18-tick test call book the same evolution.
        const double rate = std::log(2.0) / std::max(1e-3, 2.0 * static_cast<double>(s_levelExchangeHalfS));
        for (int pass = 0; pass < passes; ++pass) {
            auto face = [&](size_t a, size_t b, size_t ba, size_t bb) {
                if (level[a] < 0.0 || level[b] < 0.0 || (!vol.colFrozen[ba] && !vol.colFrozen[bb])) return;
                const Core::Water::SurfaceColumn& sa = vol.hostSurfaceDense[a];
                const Core::Water::SurfaceColumn& sb = vol.hostSurfaceDense[b];
                // No common wet height means a bed/cliff separates these surfaces; this is not a lake-level seam.
                if (std::min(sa.top[0], sb.top[0]) <= std::max(sa.bottom[0], sb.bottom[0]) + 1e-4f) return;
                const double d = level[a] - level[b];
                const double stepMm = std::abs(d) * static_cast<double>(vol.spec.h) * 1000.0;
                if (stepMm <= static_cast<double>(s_levelExchangeStopMm) || stepMm > static_cast<double>(s_levelExchangeMaxMm)) return;
                const size_t give = d > 0.0 ? a : b, take = d > 0.0 ? b : a;
                const size_t giveBrick = d > 0.0 ? ba : bb;
                // This repairs the wall held by still high water: only a frozen, independently quiet column may donate.
                // Moving water must never be drained as though its instantaneous wave profile were a resting lake level.
                if (!vol.colFrozen[giveBrick] || moving[giveBrick]) return;
                const double wanted = rate * interval * std::abs(d);
                const double q = std::min({wanted, waterDown[give], roomUp[take]});
                if (q <= 0.0) return;
                // Book only a pair the device can complete. This is deliberately sequential: two faces feeding the same fine
                // column share its remaining room instead of each independently spending it and silently losing the excess.
                level[give] -= q; level[take] += q;
                waterDown[give] -= q; roomUp[give] += q;
                roomUp[take] -= q; waterDown[take] += q;
                delta[give] -= q; delta[take] += q;
                ++vol.levelExchangeFaces; vol.levelExchangeFill += q;
                vol.levelExchangeMax = std::max(vol.levelExchangeMax, static_cast<float>(q));
            };
            auto brickAt = [&](int x, int z) {
                const int bx = (x + vol.o.x) >> 3, bz = (z + vol.o.z) >> 3;
                return static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
            };
            auto connectedPath = [&](int x, int z, int dx, int dz) {
                float lo = -1e30f, hi = 1e30f;
                for (int k = 0; k <= 8; ++k) {
                    const size_t c = static_cast<size_t>(x + k * dx) + static_cast<size_t>(nx) * (z + k * dz);
                    const Core::Water::SurfaceColumn& s = vol.hostSurfaceDense[c];
                    if (std::min(static_cast<int>(s.runs + 0.5f), Core::Water::kSurfaceMaxRuns) != 1) return false;
                    lo = std::max(lo, s.bottom[0]); hi = std::min(hi, s.top[0]);
                }
                return hi > lo + 1e-4f;
            };
            for (int z = 0; z < nz; ++z) for (int x = 0; x < nx; ++x) {
                const size_t a = static_cast<size_t>(x) + static_cast<size_t>(nx) * z, ba = brickAt(x, z);
                if (ba >= nc || !stored[ba] || (anyRec && vol.colRecorded[ba])) continue;
                if (x + 8 < nx) {
                    const size_t bb = brickAt(x + 8, z);
                    if (bb < nc && stored[bb] && !(anyRec && vol.colRecorded[bb]) && connectedPath(x, z, 1, 0)) face(a, a + 8, ba, bb);
                }
                if (z + 8 < nz) {
                    const size_t bb = brickAt(x, z + 8);
                    if (bb < nc && stored[bb] && !(anyRec && vol.colRecorded[bb]) && connectedPath(x, z, 0, 1)) face(a, a + static_cast<size_t>(8 * nx), ba, bb);
                }
            }
        }
        auto* out = static_cast<float*>(vol.levelDelta.mapped);
        bool any = false;
        for (size_t c = 0; c < vol.dColumns; ++c) {
            out[c] = static_cast<float>(delta[c]);
            any = any || out[c] != 0.0f;
            if (out[c] == 0.0f) continue;
            const int x = static_cast<int>(c % static_cast<size_t>(nx)), z = static_cast<int>(c / static_cast<size_t>(nx));
            const size_t bc = static_cast<size_t>((x + vol.o.x) >> 3) + static_cast<size_t>(vol.bn.x) * static_cast<size_t>((z + vol.o.z) >> 3);
            if (bc < vol.colFrozen.size() && vol.colFrozen[bc])
                vol.surfPending.push_back({static_cast<uint32_t>(c), vol.hostSurfaceDense[c]});   // authoritative base for Surface mode 1
        }
        vol.levelCapacityValid = false;   // levelDelta now contains requests; this call replaces them with a fresh capacity report
        vol.levelExchangePending = any;
    }
    if (nAwake == 0 && !vol.colEntries.empty()) vol.asleep = true;   // every stored column frozen: nothing to step
}

// staging <- the given slots' cells: fills and faces from `g` (when given), occupancy (out-of-box cells are Solid, as the
// dense grid's out-of-bounds), the bodies' fields. Storage indices ARE the staging offsets (regions sized by storage).
// 58.3 item 1: a brick's cells a row of 8 at a time - the y / z bounds and the dense row once a row, the bodies' 4 floats copied
// whole where in range. The per-cell walk below (its reference, scatterSlotsPerCell) was 2.9 ms of a live tile wake (~1,140 new
// slots, occupancy and bodies only). Same bytes: WaterRecordTilesTest.ScatterByRowsWritesTheSameStagingAsByCells
void WaterCoreGpu::scatterSlots(Volume& vol, const std::vector<int>& slots, const WaterGrid* g) const {
    char* st = static_cast<char*>(vol.staging.mapped);
    auto* sf = reinterpret_cast<float*>(st); auto* su = reinterpret_cast<float*>(st + vol.offU);
    auto* sv = reinterpret_cast<float*>(st + vol.offV); auto* sw = reinterpret_cast<float*>(st + vol.offW);
    auto* so = reinterpret_cast<uint32_t*>(st + vol.offOcc); auto* ss = reinterpret_cast<float*>(st + vol.offSolid);
    const glm::ivec3 n = vol.spec.dims;
    const size_t occN = vol.hostOcc.size();
    const uint32_t* ho = vol.hostOcc.data();
    const float* floors = vol.seedFloor.mapped ? static_cast<const float*>(vol.seedFloor.mapped) : nullptr;
    const glm::ivec3 solidLo = vol.hostSolidLo, solidHi = vol.hostSolidHi;
    const glm::ivec3 solidDims = solidHi - solidLo + glm::ivec3(1);
    const bool solidValid = solidHi.x >= solidLo.x && solidHi.y >= solidLo.y && solidHi.z >= solidLo.z;
    const int nx = s_scatterRowShortForTest ? 7 : 8;
    forRanges(static_cast<int>(slots.size()), slots.size() >= 64 ? m_hostThreads : 1, [&](int s0, int s1) {
    for (int si = s0; si < s1; ++si) {
        const int slot = slots[static_cast<size_t>(si)];
        const int packed = vol.slotBrick[static_cast<size_t>(slot)];
        const glm::ivec3 b(packed & 1023, (packed >> 10) & 1023, (packed >> 20) & 1023);
        const int x0 = b.x * 8 - vol.o.x;
        if (!solidValid)
            std::memset(ss + static_cast<size_t>(slot) * vol.bc * 4, 0, vol.bc * 4 * sizeof(float));
        int floorBelow[64];
        std::fill(std::begin(floorBelow), std::end(floorBelow), std::numeric_limits<int>::min());
        if (floors) for (int lz = 0; lz < 8; ++lz) {
            const int cz = b.z * 8 + lz - vol.o.z;
            if (cz < 0 || cz >= n.z) continue;
            for (int lx = 0; lx < nx; ++lx) {
                const int cx = x0 + lx;
                if (cx < 0 || cx >= n.x) continue;
                const float floorY = floors[static_cast<size_t>(cx) + static_cast<size_t>(n.x) * cz];
                if (floorY != 0.0f)
                    floorBelow[lx + 8 * lz] = static_cast<int>(std::floor(floorY / vol.spec.h + 1e-5f)) - vol.spec.origin.y - 1;
            }
        }
        for (int ly = 0; ly < vol.by; ++ly) for (int lz = 0; lz < 8; ++lz) {
            const int cy = b.y * vol.by + ly - vol.o.y, cz = b.z * 8 + lz - vol.o.z;
            const bool yzIn = cy >= 0 && cz >= 0 && cy < n.y && cz < n.z;
            const size_t rowD = yzIn ? static_cast<size_t>(n.x) * (cy + static_cast<size_t>(n.y) * cz) : 0;
            const size_t i0 = static_cast<size_t>(slot) * vol.bc + 8 * lz + 64 * ly;
            for (int lx = 0; lx < nx; ++lx) {
                const int cx = x0 + lx;
                const size_t i = i0 + lx;
                const bool in = yzIn && cx >= 0 && cx < n.x;
                const size_t d = in ? static_cast<size_t>(cx) + rowD : 0;
                so[i] = in ? (d < occN ? ho[d] : 0u) : 1u;
                if (in && floors && cy == floorBelow[lx + 8 * lz]) so[i] = static_cast<uint32_t>(Occ::Solid);
                if (solidValid) {
                    const bool solidIn = in && cx >= solidLo.x && cy >= solidLo.y && cz >= solidLo.z &&
                                         cx <= solidHi.x && cy <= solidHi.y && cz <= solidHi.z;
                    const size_t sd = solidIn ? static_cast<size_t>(cx - solidLo.x) + static_cast<size_t>(solidDims.x) *
                                                  ((cy - solidLo.y) + static_cast<size_t>(solidDims.y) * (cz - solidLo.z)) : 0;
                    if (solidIn && sd * 4 + 3 < vol.hostSolid.size()) std::memcpy(ss + i * 4, vol.hostSolid.data() + sd * 4, 4 * sizeof(float));
                    else std::memset(ss + i * 4, 0, 4 * sizeof(float));
                }
                if (g) {
                    WaterGrid& gm = const_cast<WaterGrid&>(*g);
                    sf[i] = in ? g->f(cx, cy, cz) : 0.0f;
                    const bool cyz = yzIn, cxz = cx >= 0 && cx < n.x && cz >= 0 && cz < n.z, cxy = cx >= 0 && cx < n.x && cy >= 0 && cy < n.y;
                    su[i] = (cyz && cx >= 0 && cx <= n.x) ? gm.u(cx, cy, cz) : 0.0f;
                    sv[i] = (cxz && cy >= 0 && cy <= n.y) ? gm.v(cx, cy, cz) : 0.0f;
                    sw[i] = (cxy && cz >= 0 && cz <= n.z) ? gm.w(cx, cy, cz) : 0.0f;
                }
            }
        }
    }
    });
}

bool WaterCoreGpu::scatterParityForTest(Volume& vol, const WaterGrid* g, long& differ, long& compared) {
    differ = compared = 0;
    std::vector<int> slots;
    for (size_t s = kFirstSlot; s < vol.capacity; ++s) if (vol.slotBrick[s] >= 0) slots.push_back(static_cast<int>(s));
    if (slots.empty() || !vol.staging.mapped) return false;
    const size_t cells = static_cast<size_t>(vol.spec.dims.x) * vol.spec.dims.y * vol.spec.dims.z;
    const std::vector<uint32_t> occKeep = vol.hostOcc; const std::vector<float> solKeep = vol.hostSolid;
    const glm::ivec3 solLoKeep = vol.hostSolidLo, solHiKeep = vol.hostSolidHi;
    if (vol.hostOcc.size() != cells) { vol.hostOcc.resize(cells); for (size_t i = 0; i < cells; ++i) vol.hostOcc[i] = static_cast<uint32_t>(i * 2654435761u >> 28); }
    if (vol.hostSolid.size() != cells * 4) { vol.hostSolid.resize(cells * 4); for (size_t i = 0; i < cells * 4; ++i) vol.hostSolid[i] = static_cast<float>(i % 977) * 0.001f; }
    vol.hostSolidLo = glm::ivec3(0); vol.hostSolidHi = vol.spec.dims - glm::ivec3(1);
    char* st = static_cast<char*>(vol.staging.mapped);
    // the byte ranges either walk writes over these slots: occ (4 B), solid (16 B), and with a grid f, u, v, w (4 B each)
    std::vector<std::pair<size_t, size_t>> ranges;   // (offset, bytes per cell)
    ranges.push_back({vol.offOcc, 4}); ranges.push_back({vol.offSolid, 16});
    if (g) { ranges.push_back({0, 4}); ranges.push_back({vol.offU, 4}); ranges.push_back({vol.offV, 4}); ranges.push_back({vol.offW, 4}); }
    auto snapshot = [&]() {
        std::vector<unsigned char> out;
        for (int s : slots) for (const auto& [off, per] : ranges) {
            const unsigned char* p = reinterpret_cast<const unsigned char*>(st + off + static_cast<size_t>(s) * vol.bc * per);
            out.insert(out.end(), p, p + vol.bc * per);
        }
        return out;
    };
    auto poison = [&]() { for (int s : slots) for (const auto& [off, per] : ranges) std::memset(st + off + static_cast<size_t>(s) * vol.bc * per, 0xAB, vol.bc * per); };
    poison(); scatterSlotsPerCell(vol, slots, g); const std::vector<unsigned char> ref = snapshot();
    poison(); scatterSlots(vol, slots, g);        const std::vector<unsigned char> now = snapshot();
    vol.hostOcc = occKeep; vol.hostSolid = solKeep; vol.hostSolidLo = solLoKeep; vol.hostSolidHi = solHiKeep;
    compared = static_cast<long>(ref.size());
    for (size_t i = 0; i < ref.size() && i < now.size(); ++i) differ += ref[i] != now[i];
    if (ref.size() != now.size()) differ = -1;
    return true;
}

void WaterCoreGpu::scatterSlotsPerCell(Volume& vol, const std::vector<int>& slots, const WaterGrid* g) const {
    char* st = static_cast<char*>(vol.staging.mapped);
    auto* sf = reinterpret_cast<float*>(st); auto* su = reinterpret_cast<float*>(st + vol.offU);
    auto* sv = reinterpret_cast<float*>(st + vol.offV); auto* sw = reinterpret_cast<float*>(st + vol.offW);
    auto* so = reinterpret_cast<uint32_t*>(st + vol.offOcc); auto* ss = reinterpret_cast<float*>(st + vol.offSolid);
    const glm::ivec3 n = vol.spec.dims;
    // 39.10: the slots over the workers - each slot writes only its own staging range and reads the grid (the same bytes)
    forRanges(static_cast<int>(slots.size()), slots.size() >= 64 ? m_hostThreads : 1, [&](int s0, int s1) {
    for (int si = s0; si < s1; ++si) {
        const int slot = slots[static_cast<size_t>(si)];
        const int packed = vol.slotBrick[static_cast<size_t>(slot)];
        const glm::ivec3 b(packed & 1023, (packed >> 10) & 1023, (packed >> 20) & 1023);
        for (int l = 0; l < static_cast<int>(vol.bc); ++l) {
            const glm::ivec3 c = b * vol.bs() + glm::ivec3(l & 7, l >> 6, (l >> 3) & 7) - vol.o;   // local = x + 8 z + 64 y (26.17)
            const size_t i = static_cast<size_t>(slot) * vol.bc + l;
            const bool in = c.x >= 0 && c.y >= 0 && c.z >= 0 && c.x < n.x && c.y < n.y && c.z < n.z;
            const size_t d = in ? static_cast<size_t>(c.x) + static_cast<size_t>(n.x) * (c.y + static_cast<size_t>(n.y) * c.z) : 0;
            so[i] = in ? (d < vol.hostOcc.size() ? vol.hostOcc[d] : 0u) : 1u;
            // A recorded run is authoritative until terrain in this column actually changes. Its exact bottom can lie inside
            // the first wet solver cell; make the cell immediately below it a temporary solid so classification and the pressure
            // solve see the same closed bed as transport. FaceOps keeps the sub-cell-exact face itself closed. hostOcc remains
            // the real terrain and is therefore the restoration source when the floor is released.
            if (in && vol.seedFloor.mapped) {
                const float floorY = static_cast<const float*>(vol.seedFloor.mapped)[static_cast<size_t>(c.x) + static_cast<size_t>(n.x) * c.z];
                const int below = static_cast<int>(std::floor(floorY / vol.spec.h + 1e-5f)) - vol.spec.origin.y - 1;
                if (floorY != 0.0f && c.y == below) so[i] = static_cast<uint32_t>(Occ::Solid);
            }
            size_t sd = 0;
            if (in && vol.hostSolidIndex(c, sd)) std::memcpy(ss + i * 4, vol.hostSolid.data() + sd * 4, 4 * sizeof(float));
            else std::memset(ss + i * 4, 0, 4 * sizeof(float));
            if (g) {
                WaterGrid& gm = const_cast<WaterGrid&>(*g);
                sf[i] = in ? g->f(c.x, c.y, c.z) : 0.0f;
                const bool cyz = c.y >= 0 && c.y < n.y && c.z >= 0 && c.z < n.z, cxz = c.x >= 0 && c.x < n.x && c.z >= 0 && c.z < n.z, cxy = c.x >= 0 && c.x < n.x && c.y >= 0 && c.y < n.y;
                su[i] = (cyz && c.x >= 0 && c.x <= n.x) ? gm.u(c.x, c.y, c.z) : 0.0f;
                sv[i] = (cxz && c.y >= 0 && c.y <= n.y) ? gm.v(c.x, c.y, c.z) : 0.0f;
                sw[i] = (cxy && c.z >= 0 && c.z <= n.z) ? gm.w(c.x, c.y, c.z) : 0.0f;
            }
        }
    }
    });
}

// New slots: zero every per-cell and per-face buffer over them (a brick is born as dry air), then copy their occupancy and
// bodies from staging. Contiguous slots are merged into one range per buffer.
void WaterCoreGpu::recordSlotUploads(VkCommandBuffer cmd, Volume& vol, const std::vector<int>& slots, bool zero) const {
    std::vector<int> s(slots); std::sort(s.begin(), s.end());
    for (size_t a = 0; a < s.size();) {
        size_t e = a + 1;
        while (e < s.size() && s[e] == s[e - 1] + 1) ++e;
        const VkDeviceSize first = static_cast<VkDeviceSize>(s[a]) * vol.bc, count = static_cast<VkDeviceSize>(e - a) * vol.bc;
        if (zero)
            for (Buffer* b : {&vol.f, &vol.fOrig, &vol.fPrev, &vol.u, &vol.v, &vol.w, &vol.uOld, &vol.vOld, &vol.wOld, &vol.src, &vol.liq,
                              &vol.diag, &vol.rhs, &vol.p, &vol.pg, &vol.res, &vol.valA, &vol.valB, &vol.knownA, &vol.knownB, &vol.first, &vol.keep,
                              &vol.fLo})
                vkCmdFillBuffer(cmd, b->buf, first * 4, count * 4, 0);
        copy(cmd, vol.staging, vol.occ, count * 4, vol.offOcc + first * 4, first * 4);
        copy(cmd, vol.staging, vol.solid, count * 16, vol.offSolid + first * 16, first * 16);
        a = e;
    }
}

void WaterCoreGpu::recordOccupancyUploads(VkCommandBuffer cmd, Volume& vol, std::vector<int> slots) const {
    if (slots.empty()) return;
    std::sort(slots.begin(), slots.end());
    slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    scatterSlots(vol, slots, nullptr);
    for (size_t a = 0; a < slots.size();) {
        size_t e = a + 1;
        while (e < slots.size() && slots[e] == slots[e - 1] + 1) ++e;
        const VkDeviceSize first = static_cast<VkDeviceSize>(slots[a]) * vol.bc * 4;
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(e - a) * vol.bc * 4;
        copy(cmd, vol.staging, vol.occ, bytes, vol.offOcc + first, first);
        a = e;
    }
}

// Fragmentation repair (26.6): every dispatch walks slots 1..slotsUsed-1, so bricks left in high slots after the halo shrank
// cost as if the freed ones were still there (the diagonal creek kept 1,184 addressed slots for 592 stored, 2026-10-13).
// When the addressed range exceeds the stored count by a quarter, the highest bricks move into the lowest holes: their
// persistent state (fill, faces, pressure, occupancy, bodies, source rates) is copied on the device, the map and slot table
// follow. Scratch buffers are rebuilt every substep and need no move. Cell values are untouched: storage only.
int WaterCoreGpu::compactSlots(VkCommandBuffer cmd, Volume& vol) {
    const int stored = vol.storedCount;
    if (vol.slotsUsed - 1 <= stored + stored / 4) return 0;
    int moved = 0;
    size_t hole = kFirstSlot, top = static_cast<size_t>(vol.slotsUsed) - 1;
    std::vector<VkBufferCopy> c4, c16;
    while (true) {
        while (hole < top && vol.slotBrick[hole] >= 0) ++hole;
        while (top > hole && vol.slotBrick[top] < 0) --top;
        if (hole >= top) break;
        const int packed = vol.slotBrick[top];
        const glm::ivec3 b(packed & 1023, (packed >> 10) & 1023, (packed >> 20) & 1023);
        vol.map[static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z)] = static_cast<int>(hole);
        vol.slotBrick[hole] = packed; vol.slotBrick[top] = -1;
        const VkDeviceSize bc = vol.bc;
        VkBufferCopy r{}; r.srcOffset = top * bc * 4; r.dstOffset = hole * bc * 4; r.size = bc * 4; c4.push_back(r);
        r.srcOffset = top * bc * 16; r.dstOffset = hole * bc * 16; r.size = bc * 16; c16.push_back(r);
        ++moved;
    }
    for (Buffer* bf : {&vol.f, &vol.fLo, &vol.u, &vol.v, &vol.w, &vol.p, &vol.occ, &vol.src, &vol.fPrev})
        vkCmdCopyBuffer(cmd, bf->buf, bf->buf, static_cast<uint32_t>(c4.size()), c4.data());
    vkCmdCopyBuffer(cmd, vol.solid.buf, vol.solid.buf, static_cast<uint32_t>(c16.size()), c16.data());
    // the vacated slots go back to dry air (a later allocation zeroes them again; the absent-brick check must never see them)
    for (const VkBufferCopy& r : c4) {
        const VkDeviceSize off = r.srcOffset;
        for (Buffer* bf : {&vol.f, &vol.fLo, &vol.u, &vol.v, &vol.w, &vol.p, &vol.occ, &vol.src, &vol.fPrev}) vkCmdFillBuffer(cmd, bf->buf, off, vol.bc * 4, 0);
        vkCmdFillBuffer(cmd, vol.solid.buf, off * 4, vol.bc * 16, 0);
    }
    int topUsed = 0;
    for (size_t s = kFirstSlot; s < vol.capacity; ++s) if (vol.slotBrick[s] >= 0) topUsed = static_cast<int>(s);
    vol.slotsUsed = std::max(topUsed + 1, kFirstSlot);
    vol.tablesDirty = true;
    return moved;
}

// 26.31 step 2: every awake brick into slots [kFirstSlot, kFirstSlot + A) (A = awake bricks), so the step dispatches and copies
// only those - a frozen brick then costs no thread at all. Bricks are SWAPPED through a scratch buffer (the same per-cell buffers
// compactSlots moves); a frozen brick takes the awake one's old slot. The awake column entries go first in the column table.
int WaterCoreGpu::partitionSlots(VkCommandBuffer cmd, Volume& vol) {
    vol.stepSlots = 0; vol.stepCols = 0;
    if (!vol.anyFrozen || !vol.bricked) return 0;
    const size_t nc = static_cast<size_t>(vol.bn.x) * vol.bn.z;
    if (vol.colFrozen.size() != nc) return 0;
    auto frozenPacked = [&](int packed) { return vol.colFrozen[static_cast<size_t>(packed & 1023) + static_cast<size_t>(vol.bn.x) * static_cast<size_t>((packed >> 20) & 1023)] != 0; };
    int awake = 0;
    for (size_t s = kFirstSlot; s < static_cast<size_t>(vol.slotsUsed); ++s) if (vol.slotBrick[s] >= 0 && !frozenPacked(vol.slotBrick[s])) ++awake;
    const size_t end = kFirstSlot + static_cast<size_t>(awake);
    std::vector<size_t> into, from;   // region slots needing an awake brick; awake bricks outside the region
    for (size_t s = kFirstSlot; s < end; ++s) if (vol.slotBrick[s] < 0 || frozenPacked(vol.slotBrick[s])) into.push_back(s);
    for (size_t s = end; s < static_cast<size_t>(vol.slotsUsed); ++s) if (vol.slotBrick[s] >= 0 && !frozenPacked(vol.slotBrick[s])) from.push_back(s);
    const size_t k = std::min(into.size(), from.size());   // equal by construction
    if (k > 0) {
        // 26.31 step 2: fPrev too - the step refreshes it for the awake bricks only, and the rest test reads |f - fPrev| of every
        // brick (a moved brick without its fPrev read as moving and woke its neighbours: the whole pond awake in 1 s, measured)
        Buffer* per4[9] = {&vol.f, &vol.fLo, &vol.u, &vol.v, &vol.w, &vol.p, &vol.occ, &vol.src, &vol.fPrev};
        const VkDeviceSize bc = vol.bc, brickBytes = bc * (9 * 4 + 16);
        if (vol.scratch.bytes < k * brickBytes) { destroyBuffer(vol.scratch); if (!createBuffer(vol.scratch, k * brickBytes, false, nullptr)) { vol.scratch = Buffer{}; vol.anyFrozen = false; return 0; } }
        // 58.10: the moves as RUNS - i..e-1 where the source and the destination slot both step by one - one copy region (and one
        // fill) a run, not one a brick: per-brick regions were 2.1-3.0 ms of host recording in a splash's first frames (thousands of
        // bricks x 30 lists). The same bytes move. Runs per step, in slot units: {source slot, destination slot, count}.
        struct Run { size_t s, d, n; };
        auto runsOf = [k](auto srcAt, auto dstAt, auto keep) {
            std::vector<Run> out;
            for (size_t i = 0; i < k; ++i) {
                if (!keep(i)) continue;
                const size_t s = srcAt(i), d = dstAt(i);
                if (!s_partitionPerBrickForTest && !out.empty() && out.back().s + out.back().n == s && out.back().d + out.back().n == d) ++out.back().n;
                else out.push_back({s, d, 1});
            }
            return out;
        };
        // scratch units are the brick index i (each buffer's block at its own base)
        const std::vector<Run> r1 = runsOf([&](size_t i) { return from[i]; }, [](size_t i) { return i; }, [](size_t) { return true; });
        const std::vector<Run> r2 = runsOf([&](size_t i) { return into[i]; }, [&](size_t i) { return from[i]; }, [&](size_t i) { return vol.slotBrick[into[i]] >= 0; });
        const std::vector<Run> r2z = runsOf([&](size_t i) { return from[i]; }, [&](size_t i) { return from[i]; }, [&](size_t i) { return vol.slotBrick[into[i]] < 0; });
        const std::vector<Run> r3 = runsOf([](size_t i) { return i; }, [&](size_t i) { return into[i]; }, [](size_t) { return true; });
        auto regions = [](const std::vector<Run>& rs, VkDeviceSize bytes, VkDeviceSize srcBase, VkDeviceSize dstBase) {
            std::vector<VkBufferCopy> c; c.reserve(rs.size());
            for (const Run& r : rs) { VkBufferCopy q{}; q.srcOffset = srcBase + r.s * bytes; q.dstOffset = dstBase + r.d * bytes; q.size = r.n * bytes; c.push_back(q); }
            return c;
        };
        // 1. the awake bricks outside the region -> scratch
        for (int b = 0; b < 10; ++b) {
            const Buffer& src = b < 9 ? *per4[b] : vol.solid;
            const VkDeviceSize bytes = b < 9 ? bc * 4 : bc * 16, base = b < 9 ? k * bc * 4 * b : k * bc * 36;
            const std::vector<VkBufferCopy> c = regions(r1, bytes, 0, base);
            vkCmdCopyBuffer(cmd, src.buf, vol.scratch.buf, static_cast<uint32_t>(c.size()), c.data());
        }
        barrier(cmd);
        // 2. the frozen bricks in the region -> the awake bricks' old slots (a free region slot leaves the old slot dry)
        for (int b = 0; b < 10; ++b) {
            const Buffer& bf = b < 9 ? *per4[b] : vol.solid;
            const VkDeviceSize bytes = b < 9 ? bc * 4 : bc * 16;
            for (const Run& r : r2z) vkCmdFillBuffer(cmd, bf.buf, r.d * bytes, r.n * bytes, 0);
            const std::vector<VkBufferCopy> c = regions(r2, bytes, 0, 0);
            if (!c.empty()) vkCmdCopyBuffer(cmd, bf.buf, bf.buf, static_cast<uint32_t>(c.size()), c.data());
        }
        barrier(cmd);
        // 3. scratch -> the region
        for (int b = 0; b < 10; ++b) {
            const Buffer& dst = b < 9 ? *per4[b] : vol.solid;
            const VkDeviceSize bytes = b < 9 ? bc * 4 : bc * 16, base = b < 9 ? k * bc * 4 * b : k * bc * 36;
            const std::vector<VkBufferCopy> c = regions(r3, bytes, base, 0);
            vkCmdCopyBuffer(cmd, vol.scratch.buf, dst.buf, static_cast<uint32_t>(c.size()), c.data());
        }
        barrier(cmd);
        s_partitionRegions.moves += static_cast<long>(k);
        s_partitionRegions.regions += static_cast<long>(r1.size() + r2.size() + r2z.size() + r3.size());
        // the host's map and slot table follow
        for (size_t i = 0; i < k; ++i) {
            const int a = vol.slotBrick[from[i]], z = vol.slotBrick[into[i]];
            auto mapOf = [&](int packed) -> int& { return vol.map[static_cast<size_t>(packed & 1023) + static_cast<size_t>(vol.bn.x) * (static_cast<size_t>((packed >> 10) & 1023) + static_cast<size_t>(vol.bn.y) * static_cast<size_t>((packed >> 20) & 1023))]; };
            vol.slotBrick[into[i]] = a; mapOf(a) = static_cast<int>(into[i]);
            vol.slotBrick[from[i]] = z; if (z >= 0) mapOf(z) = static_cast<int>(from[i]);
        }
        int topUsed = 0;
        for (size_t s = kFirstSlot; s < vol.capacity; ++s) if (vol.slotBrick[s] >= 0) topUsed = static_cast<int>(s);
        vol.slotsUsed = std::max(topUsed + 1, kFirstSlot);
        vol.tablesDirty = true;
    }
    // the column table: awake entries first (column data - births, residue, the surface - is rebuilt every call)
    std::stable_partition(vol.colEntries.begin(), vol.colEntries.end(), [&](int packed) {
        return vol.colFrozen[static_cast<size_t>(packed & 1023) + static_cast<size_t>(vol.bn.x) * static_cast<size_t>((packed >> 10) & 1023)] == 0; });
    int awakeCols = 0;
    for (int packed : vol.colEntries) if (!vol.colFrozen[static_cast<size_t>(packed & 1023) + static_cast<size_t>(vol.bn.x) * static_cast<size_t>((packed >> 10) & 1023)]) ++awakeCols;
    vol.tablesDirty = true;
    vol.stepSlots = static_cast<int>(end); vol.stepCols = awakeCols;
    vol.lastPartitionMoves = static_cast<int>(k);
    return static_cast<int>(k);
}

void WaterCoreGpu::uploadPrepare(Volume& vol, const WaterGrid& g, bool knownEmpty) {
    // 58.3: knownEmpty - a new grid (or the cleared spare) holds no water and no velocity: the scans of f, u, v, w are skipped (the
    // same staging; the speed is 0, no brick holds water, nothing is unstored)
    using UClock = std::chrono::steady_clock;   // 39.8: the parts' times (m_lastUploadSplit)
    const auto u0 = UClock::now();
    UClock::time_point u2, u3, u4, u5, u6;
    vol.unitsFullNext = true;   // 27.23 W1e: this writes stored cells, frozen ones included - the next reduction computes every unit
    settle(vol);   // 26.16
    // 66 L8: an upload or conservative occupancy re-read is not a physical event. Keep record-derived floor barriers; the
    // occupancy refresh releases only columns whose sampled bed actually changed after their seed.
    const auto u1 = UClock::now();
    // 27.22: the grid is ordinary cells - no tall cells from here (the heights region is zeroed with the counters below) until asked
    // again. FIRST: with the tall state still set, the residency below read every brick under the floor as ground and the grid's
    // water there was never stored - each write to a tall pond deleted one brick layer of it (27.22d, 128 m^3 in a 24 x 24 m pond)
    if (!s_uploadKeepsTallForTest) { vol.tallActive = false; vol.tallPending = 0; vol.tallY = -1; vol.tallH.clear(); vol.tallColumns = 0; }
    vol.surfaceValid = false;   // Phase F: the staging field predates this grid
    vol.haveLast = false;       // 26.16
    WaterGrid& gm = const_cast<WaterGrid&>(g);
    auto* st = static_cast<char*>(vol.staging.mapped);
    float mx = 0.0f;
    if (!knownEmpty) {   // 39.10: per range, then the largest (a max of |v| is the same in any order); 5.6 ms on an 8 m pit on one thread
        // one set of workers for all three lattices (a set per lattice cost the small pond more than it saved)
        const int parts = g.cellCount() >= 32768 ? m_hostThreads : 1;
        const std::vector<float>* lats[3] = {&gm.uData(), &gm.vData(), &gm.wData()};
        std::vector<float> part(static_cast<size_t>(parts), 0.0f);
        forRanges(parts, parts, [&](int p0, int p1) {
            for (int p = p0; p < p1; ++p) {
                float m = 0.0f;
                for (const std::vector<float>* lat : lats) {
                    const size_t n = lat->size(), a = n * p / parts, b = n * (p + 1) / parts;
                    for (size_t i = a; i < b; ++i) m = std::max(m, std::abs((*lat)[i]));
                }
                part[static_cast<size_t>(p)] = m;
            }
        });
        for (float m : part) mx = std::max(mx, m);
    }
    vol.lastMaxSpeed = mx;
    auto hp = u1; WaterHostProfile::lap("up.0 max speed", hp);   // 39.10: the host part, timed apart
    vol.hostOcc.resize(vol.dCells);
    vol.hostSolidTop.assign(vol.dColumns, -1e30f);   // 26.11: a dry column's record is rebuilt from this (wc_surface's solidTop, whole column)
    vol.solidTopDirty = true;   // 29 S1: the device's copy is re-sent
    const int ht = g.cellCount() >= 32768 ? m_hostThreads : 1;   // 39.10: z rows over the workers, each column / cell its own slot
    forRanges(g.nz(), ht, [&](int z0, int z1) {
        for (int z = z0; z < z1; ++z) for (int x = 0; x < g.nx(); ++x) for (int y = g.ny() - 1; y >= 0; --y)
            if (g.occ(x, y, z) == Occ::Solid) { vol.hostSolidTop[static_cast<size_t>(x) + static_cast<size_t>(g.nx()) * z] = (static_cast<float>(g.spec().origin.y) + static_cast<float>(y) + 1.0f) * g.spec().h; break; }
        // 51.3d: idx() is x-fastest, then y, then z - a z row range is one contiguous run (a linear copy, not idx() per cell)
        const size_t a = g.idx(0, 0, z0), b = z1 < g.nz() ? g.idx(0, 0, z1) : g.cellCount();
        const std::vector<Occ>& o = g.occData();
        for (size_t i = a; i < b; ++i) vol.hostOcc[i] = static_cast<uint32_t>(o[i]);
    });
    WaterHostProfile::lap("up.1 host occupancy + solid tops", hp);
    vol.listsSized = false;
    u2 = u3 = u4 = u5 = u6 = UClock::now();
    if (vol.bricked) {
        // residency from the grid: dense - every brick; sparse - the water and one full ring round it (the first call's reach is
        // not known yet; a ring of 8 cells is more than any one tick moves at the CFL the step will use)
        std::vector<char> need(vol.mapCount, vol.sparse ? 0 : 1);
        if (vol.sparse) {
            if (!knownEmpty) needFromDenseFill(vol, gm.fData(), need, kB);
            for (const std::vector<int>* list : {&vol.sourceCells, &vol.boundaryCells}) for (int c : *list) {   // 54.2: + the boundaries' cells
                if (c < 0 || static_cast<size_t>(c) >= vol.dCells) continue;
                glm::ivec3 b; int dist[6];
                cellToRecord(vol.o, vol.bs(), c % vol.spec.dims.x, (c / vol.spec.dims.x) % vol.spec.dims.y, c / (vol.spec.dims.x * vol.spec.dims.y), b, dist);
                need[static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z)] = 2;
                markNeed(vol, need, b, dist, kB);
            }
        }
        const auto ur1 = UClock::now();   // 39.8: the residency's parts
        // 26.18: which bricks are all ground - from THIS upload's occupancy (an upload follows every occupancy change: a dig
        // opens its brick here, before the next step reads it). Out-of-box cells count as Solid (scatterSlots writes them so).
        if (vol.groundOn) {
            vol.allSolid.assign(vol.mapCount, 1);
            const glm::ivec3 n = vol.spec.dims;
            // 39.10: split by rows of BRICKS (bz) - every cell of a brick is in one range, so no two threads write one entry
            // 51.3: brick by brick, stopping at its first open cell (an air brick costs one cell, not 512): the cell-by-cell pass cost
            // 60 ms on a patch's 3.5 M cells (DiagPatchWakeStall). The same answer - a brick is all ground iff no in-box cell is open.
            const glm::ivec3 bs = vol.bs();
            forRanges(vol.bn.z, ht, [&](int bz0, int bz1) {
                for (int bz = bz0; bz < bz1; ++bz) for (int by = 0; by < vol.bn.y; ++by) for (int bx = 0; bx < vol.bn.x; ++bx) {
                    const glm::ivec3 c0 = glm::max(glm::ivec3(bx, by, bz) * bs - vol.o, glm::ivec3(0));
                    const glm::ivec3 c1 = glm::min(glm::ivec3(bx + 1, by + 1, bz + 1) * bs - vol.o, n);
                    bool open = false;
                    for (int y = c0.y; y < c1.y && !open; ++y) for (int z = c0.z; z < c1.z && !open; ++z) for (int x = c0.x; x < c1.x; ++x)
                        if (vol.hostOcc[g.idx(x, y, z)] != static_cast<uint32_t>(Occ::Solid)) { open = true; break; }
                    if (open) vol.allSolid[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (by + static_cast<size_t>(vol.bn.y) * bz)] = 0;
                }
            });
        }
        const auto ur2 = UClock::now();
        std::fill(vol.map.begin(), vol.map.end(), 0);
        std::fill(vol.slotBrick.begin(), vol.slotBrick.end(), -1);
        vol.storedCount = 0; vol.colEntries.clear();
        ensureCapacity(vol, need);   // 27.23 W1d.1 (the command buffer above holds nothing yet)
        st = static_cast<char*>(vol.staging.mapped);   // a grow replaced the staging buffer (the pointer taken above is freed)
        const auto ur3 = UClock::now();
        applyResidency(vol, need);
        u3 = UClock::now();
        {   auto rms = [](UClock::time_point a, UClock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
            m_lastResidencySplit = {rms(u2, ur1), rms(ur1, ur2), rms(ur2, ur3), rms(ur3, u3)}; }
        vol.unstoredM3 = 0.0;   // water in a brick the capacity could not store: counted (createVolume refuses this up front)
        if (!knownEmpty) {   // 51.3d: a linear scan of the fills; a cell's coordinates only where it holds water
            const std::vector<float>& fd = g.fData();
            const size_t nx = static_cast<size_t>(g.nx()), nxy = nx * static_cast<size_t>(g.ny());
            for (size_t i = 0; i < fd.size(); ++i)
                if (fd[i] != 0.0f && storageIndex(vol, static_cast<int>(i % nx), static_cast<int>((i / nx) % g.ny()), static_cast<int>(i / nxy)) < 0)
                    vol.unstoredM3 += static_cast<double>(fd[i]) * g.cellVolume();
        }
        // 51.3b: the ADDRESSED slots only (slotsUsed, set by the residency above) - a slot past them is written whole when it is
        // allocated (recordSlotUploads zeroes it). The whole capacity was ~70 MB of memset and copy for a patch made empty with its
        // pool sized (15,311 slots): the wake's upload 26 -> 100 ms (DiagPatchWakeStall)
        const size_t used = uploadCells(vol);
        std::memset(st, 0, used * 4);
        for (VkDeviceSize off : {vol.offU, vol.offV, vol.offW, vol.offOcc}) std::memset(st + off, 0, used * 4);
        std::memset(st + vol.offSolid, 0, used * 16);
        vol.pendingWakeAges.clear();   // 44.5: this upload carries the CPU's aged wake whole - aging it again would age it twice
        if (!vol.groundAsAir) { auto* so = reinterpret_cast<uint32_t*>(st + vol.offOcc); std::fill(so + kGround * vol.bc, so + (kGround + 1) * vol.bc, 1u); }   // 26.18: the ground sentinel
        std::vector<int> all;
        for (size_t s = kFirstSlot; s < vol.capacity; ++s) if (vol.slotBrick[s] >= 0) all.push_back(static_cast<int>(s));
        u4 = UClock::now();
        scatterSlots(vol, all, &g);
        u5 = UClock::now();
        writeTablesToStaging(vol);
        u6 = UClock::now();
        vol.recordValid = false; vol.tablesDirty = false;
    } else {
        std::memcpy(st, gm.fData().data(), vol.cells * sizeof(float));
        std::memcpy(st + vol.offU, gm.uData().data(), vol.nu * sizeof(float));
        std::memcpy(st + vol.offV, gm.vData().data(), vol.nv * sizeof(float));
        std::memcpy(st + vol.offW, gm.wData().data(), vol.nw * sizeof(float));
        std::memcpy(st + vol.offOcc, vol.hostOcc.data(), vol.cells * 4);
    }
    if (!vol.bricked) u3 = u4 = u5 = u6 = UClock::now();
    m_upT[0] = u0; m_upT[1] = u1; m_upT[2] = u2; m_upT[3] = u3; m_upT[4] = u4; m_upT[5] = u5; m_upT[6] = u6;
    vol.uploadPrepared = true;
}

void WaterCoreGpu::upload(Volume& vol, const WaterGrid& g) {
    uploadPrepare(vol, g);
    uploadSubmit(vol);
}

void WaterCoreGpu::uploadSubmit(Volume& vol, bool asynchronous) {
    // L4 (42): the device half of upload - the staging uploadPrepare wrote, copied in; the fills that make a replaced state fresh
    using UClock = std::chrono::steady_clock;
    if (!vol.uploadPrepared) return;
    vol.uploadPrepared = false;
    VkCommandBuffer cmd = beginCommands();
    {   // A pre-cleared staged create intentionally skipped createVolume's otherwise redundant queue submission.
        const uint32_t args[4] = {6u, 0u, 0u, 1u};
        for (Buffer& a : vol.meshArgs) vkCmdUpdateBuffer(cmd, a.buf, 0, sizeof(args), args);
        if (vol.motionRef.buf) vkCmdFillBuffer(cmd, vol.motionRef.buf, 0, vol.motionRef.bytes, 0x7FC00000u);
    }
    if (vol.bricked) {
        for (Buffer* b : {&vol.fOrig, &vol.uOld, &vol.vOld, &vol.wOld, &vol.liq, &vol.diag, &vol.rhs, &vol.pg, &vol.res, &vol.valA, &vol.valB,
                          &vol.knownA, &vol.knownB, &vol.first, &vol.keep})
            vkCmdFillBuffer(cmd, b->buf, 0, b->bytes, 0);
        copy(cmd, vol.staging, vol.solid, uploadCells(vol) * 16, vol.offSolid);
        copy(cmd, vol.staging, vol.bricks, vol.counterOff * 4, vol.offBricks);
        vkCmdFillBuffer(cmd, vol.bricks.buf, vol.counterOff * 4, (vol.brickInts - vol.counterOff) * 4, 0);
    }
    // 51.3b: a bricked volume's addressed slots only (uploadCells); u, v, w are one value a cell there (nu = nv = nw = cells)
    const VkDeviceSize upF = uploadCells(vol) * sizeof(float);
    copy(cmd, vol.staging, vol.f, vol.bricked ? upF : vol.cells * sizeof(float));
    copy(cmd, vol.staging, vol.fPrev, vol.bricked ? upF : vol.cells * sizeof(float));
    copy(cmd, vol.staging, vol.u, vol.bricked ? upF : vol.nu * sizeof(float), vol.offU);
    copy(cmd, vol.staging, vol.v, vol.bricked ? upF : vol.nv * sizeof(float), vol.offV);
    copy(cmd, vol.staging, vol.w, vol.bricked ? upF : vol.nw * sizeof(float), vol.offW);
    copy(cmd, vol.staging, vol.occ, vol.bricked ? upF : vol.cells * 4, vol.offOcc);
    vkCmdFillBuffer(cmd, vol.src.buf, 0, vol.src.bytes, 0);
    vkCmdFillBuffer(cmd, vol.p.buf, 0, vol.p.bytes, 0);   // 26.5: a replaced state starts its solve fresh (deterministic, as a new volume)
    vkCmdFillBuffer(cmd, vol.fLo.buf, 0, vol.fLo.bytes, 0);   // 26.10: the remainders belonged to the water that was there
    const auto s0 = UClock::now();
    if (!asynchronous) {
        submitAndWait(cmd);
    } else {
        VkFenceCreateInfo fci{}; fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateFence(m_device, &fci, nullptr, &vol.uploadFence) != VK_SUCCESS) {
            std::fprintf(stderr, "[WaterCoreGpu] could not create paced-upload fence; falling back to a synchronous upload\n");
            submitAndWait(cmd);
        } else {
            VkCommandBuffer cmds[2]{}; uint32_t n = 0;
            // Preserve the same ordering guarantee as submitAndWait: a deferred seed, if any,
            // is submitted immediately before this upload and owned by the upload fence too.
            if (m_pendingCmd && m_pendingCmd != cmd) {
                vkEndCommandBuffer(m_pendingCmd);
                cmds[n++] = m_pendingCmd;
                m_pendingCmd = VK_NULL_HANDLE;
            }
            if (m_pendingCmd == cmd) m_pendingCmd = VK_NULL_HANDLE;
            vkEndCommandBuffer(cmd); cmds[n++] = cmd;
            VkSubmitInfo si{}; si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount = n; si.pCommandBuffers = cmds;
            const VkResult sub = vkQueueSubmit(m_queue, 1, &si, vol.uploadFence);
            if (sub == VK_SUCCESS) {
                vol.uploadCmdCount = n;
                for (uint32_t i = 0; i < n; ++i) vol.uploadCmds[i] = cmds[i];
            } else {
                std::fprintf(stderr, "[WaterCoreGpu] paced upload submit %d (VK_ERROR_DEVICE_LOST = -4)\n", static_cast<int>(sub));
                vkFreeCommandBuffers(m_device, m_pool, n, cmds);
                vkDestroyFence(m_device, vol.uploadFence, nullptr);
                vol.uploadFence = VK_NULL_HANDLE;
            }
        }
    }
    {   auto ms = [](UClock::time_point a, UClock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        long stored = 0; for (int sb : vol.slotBrick) if (sb >= 0) ++stored;
        const auto* u = m_upT;
        // the submit part is its own time (recording + the wait): split from the prepare, it no longer runs straight after it
        m_lastUploadSplit = {ms(u[0], u[1]), ms(u[1], u[2]), ms(u[2], u[3]), ms(u[3], u[4]), ms(u[4], u[5]), ms(u[5], u[6]), ms(s0, UClock::now()), stored}; }
    vol.tallActive = false; vol.tallPending = 0; vol.tallY = -1; vol.tallH.clear(); vol.tallColumns = 0;   // (the red control's late reset)
}

bool WaterCoreGpu::uploadSubmitReady(Volume& vol) {
    if (!vol.uploadFence) return true;
    const VkResult status = vkGetFenceStatus(m_device, vol.uploadFence);
    if (status == VK_NOT_READY) return false;
    if (status != VK_SUCCESS)
        std::fprintf(stderr, "[WaterCoreGpu] paced upload fence %d (VK_ERROR_DEVICE_LOST = -4)\n", static_cast<int>(status));
    if (vol.uploadCmdCount)
        vkFreeCommandBuffers(m_device, m_pool, vol.uploadCmdCount, vol.uploadCmds.data());
    vkDestroyFence(m_device, vol.uploadFence, nullptr);
    vol.uploadFence = VK_NULL_HANDLE;
    vol.uploadCmdCount = 0;
    vol.uploadCmds.fill(VK_NULL_HANDLE);
    return true;
}

void WaterCoreGpu::queueMomentum(Volume& vol, const glm::vec3& pos, float radius, const glm::vec3& momentum, float maxSpeed) {
    if (vol.pendingMomentum.size() / 8 >= static_cast<size_t>(kMaxMomentum)) { ++vol.momentumDropped; return; }
    noteDisturbance(vol, pos);   // 51 S1: debris giving the water momentum disturbs it
    const glm::vec3 local = pos - glm::vec3(vol.spec.origin) * vol.spec.h;   // the kernel works in metres from the grid's origin
    const float r[8] = {local.x, local.y, local.z, radius, momentum.x, momentum.y, momentum.z, maxSpeed};
    vol.pendingMomentum.insert(vol.pendingMomentum.end(), r, r + 8);
    vol.asleep = false; vol.quietTicks = 0; vol.quietRef = 0.0;   // moving water wakes, as the CPU path's re-upload did
    {   // 26.31: the sphere's columns (the margin grows round them)
        const float h = vol.spec.h;
        wakeBox(vol, glm::ivec3(glm::floor((local - glm::vec3(radius)) / h)), glm::ivec3(glm::floor((local + glm::vec3(radius)) / h)));
    }
}

void WaterCoreGpu::noteDisturbance(Volume& vol, const glm::vec3& worldPos) {
    if (s_disturbanceRadiusM <= 0.0f) return;
    const glm::vec2 c((worldPos.x / vol.spec.h) - static_cast<float>(vol.spec.origin.x), (worldPos.z / vol.spec.h) - static_cast<float>(vol.spec.origin.z));
    const float merge = 2.0f / vol.spec.h;   // within 2 m of a live centre: the same disturbance (a moving body leaves one every 2 m)
    size_t nearest = 0; float best = 1e30f;
    for (size_t i = 0; i < vol.discCentres.size(); ++i) { const float d = glm::length(vol.discCentres[i] - c); if (d < best) { best = d; nearest = i; } }
    if (best <= merge) return;
    if (static_cast<int>(vol.discCentres.size()) >= kMaxDisturbances) { vol.discCentres[nearest] = 0.5f * (vol.discCentres[nearest] + c); vol.discDirty = true; return; }
    vol.discCentres.push_back(c); vol.discDirty = true;
}

void WaterCoreGpu::queueImpulse(Volume& vol, const glm::vec3& worldPos, float radius, const glm::vec3& deltaV) {
    noteDisturbance(vol, worldPos);   // 51 S1
    if (vol.pendingMomentum.size() / 8 >= static_cast<size_t>(kMaxMomentum)) { ++vol.momentumDropped; return; }
    const glm::vec3 local = worldPos - glm::vec3(vol.spec.origin) * vol.spec.h;
    const float r[8] = {local.x, local.y, local.z, radius, deltaV.x, deltaV.y, deltaV.z, -1.0f};
    vol.pendingMomentum.insert(vol.pendingMomentum.end(), r, r + 8);
    vol.asleep = false; vol.quietTicks = 0; vol.quietRef = 0.0;
    const float h = vol.spec.h;
    wakeBox(vol, glm::ivec3(glm::floor((local - glm::vec3(radius)) / h)), glm::ivec3(glm::floor((local + glm::vec3(radius)) / h)));
}

void WaterCoreGpu::queueRadialImpulse(Volume& vol, const glm::vec3& worldCentre, float reach, float speedAtCentre, float upBias, float maxSpeed) {
    noteDisturbance(vol, worldCentre);   // 51 S1
    if (vol.pendingMomentum.size() / 8 >= static_cast<size_t>(kMaxMomentum)) { ++vol.momentumDropped; return; }
    const glm::vec3 local = worldCentre - glm::vec3(vol.spec.origin) * vol.spec.h;
    const float r[8] = {local.x, local.y, local.z, reach, speedAtCentre, upBias, maxSpeed, -2.0f};
    vol.pendingMomentum.insert(vol.pendingMomentum.end(), r, r + 8);
    vol.asleep = false; vol.quietTicks = 0; vol.quietRef = 0.0;
    const float h = vol.spec.h;
    wakeBox(vol, glm::ivec3(glm::floor((local - glm::vec3(reach)) / h)), glm::ivec3(glm::floor((local + glm::vec3(reach)) / h)));
}

int WaterCoreGpu::applyQueuedMomentumForTest(Volume& vol) {
    settle(vol);
    const size_t n = vol.pendingMomentum.size() / 8;
    if (n == 0) return 0;
    WcPush push; push.nx = vol.spec.dims.x; push.ny = vol.spec.dims.y; push.nz = vol.spec.dims.z; push.h = vol.spec.h;
    push.thr = 0.5f; push.gravity = 9.81f;
    fillPushBricks(vol, push);
    std::memcpy(vol.momentum.mapped, vol.pendingMomentum.data(), vol.pendingMomentum.size() * sizeof(float));
    VkCommandBuffer cmd = beginCommands();
    barrier(cmd);
    for (size_t i = 0; i < n; ++i) { push.iparam = static_cast<int32_t>(i); dispatch(cmd, *vol.pipes[Momentum], push, 64); }
    submitAndWait(cmd);
    vol.momentumApplied += static_cast<long>(n);
    vol.pendingMomentum.clear();
    return static_cast<int>(n);
}

bool WaterCoreGpu::setSources(Volume& vol, const std::vector<GpuSource>& sources, std::string* err) {
    settle(vol);   // 26.16
    if (sources.size() > static_cast<size_t>(kMaxSources)) { if (err) *err = "a GPU volume holds at most " + std::to_string(kMaxSources) + " sources"; return false; }
    auto* st = static_cast<char*>(vol.staging.mapped) + vol.offSources;
    std::memset(st, 0, kMaxSources * sizeof(GpuSource));
    if (!sources.empty()) std::memcpy(st, sources.data(), sources.size() * sizeof(GpuSource));
    vol.sourceCount = static_cast<int>(sources.size());
    vol.hostSources = sources;   // 26.16: readSources answers from this until a call is collected
    vol.sourceCells.clear();
    for (const GpuSource& s : sources) vol.sourceCells.push_back(s.cell);   // 26.6: a pump's brick is always stored
    if (!sources.empty()) wakeAll(vol);   // 26.13: a pump added to a sleeping (e.g. empty) volume must run it - it never woke (the creek bench)
    VkCommandBuffer cmd = beginCommands();
    copy(cmd, vol.staging, vol.sources, kMaxSources * sizeof(GpuSource), vol.offSources);
    vkCmdFillBuffer(cmd, vol.src.buf, 0, vol.src.bytes, 0);   // the projection's per-cell rates are rebuilt by the kernel
    submitAndWait(cmd);
    return true;
}

// 54.2 (W5.2): the prescribed-surface columns. A host-visible list (the exchanges come back with the call, read after its fence);
// each column's cell at its target row is kept stored (a pump's rule) so the level can always be written.
bool WaterCoreGpu::setBoundaries(Volume& vol, const std::vector<GpuBoundary>& b, std::string* err) {
    settle(vol);   // 26.16: nothing in flight writes the list while it is replaced
    if (b.size() > static_cast<size_t>(kMaxBoundaries)) { if (err) *err = "a GPU volume holds at most " + std::to_string(kMaxBoundaries) + " boundary columns"; return false; }
    const size_t bytes = std::max<size_t>(1, b.size()) * sizeof(GpuBoundary);
    if (!vol.bnd.buf || vol.bnd.bytes < bytes) {
        destroyBuffer(vol.bnd);
        if (!createBuffer(vol.bnd, std::max<size_t>(bytes, 256 * sizeof(GpuBoundary)), true, err)) return false;
        bindPipelines(vol);
    }
    if (!b.empty()) std::memcpy(vol.bnd.mapped, b.data(), b.size() * sizeof(GpuBoundary));
    vol.boundaryCount = static_cast<int>(b.size());
    vol.hostBoundaries = b;
    vol.swellBoundaries = std::any_of(b.begin(), b.end(), [](const GpuBoundary& g) { return g.swellAmp > 0.0f; });
    vol.boundaryCells.clear();
    const int nx = vol.spec.dims.x, ny = vol.spec.dims.y;
    for (const GpuBoundary& g : b) {
        const int x = g.col % nx, z = g.col / nx;
        if (g.swellAmp > 0.0f) {   // 55.4: a swell column's level swings - every row it can reach stays stored (the four components' total height)
            const float reach = 2.5f * g.swellAmp / vol.spec.h + 1.0f;
            const int y0 = std::clamp(static_cast<int>(std::floor(g.stillRows - reach)), 0, ny - 1), y1 = std::clamp(static_cast<int>(std::ceil(g.stillRows + reach)), 0, ny - 1);
            for (int y = y0; y <= y1; ++y) vol.boundaryCells.push_back(x + nx * (y + ny * z));
            continue;
        }
        const int y = std::clamp(static_cast<int>(std::floor(g.rows - 0.5f)), 0, ny - 1);
        vol.boundaryCells.push_back(x + nx * (y + ny * z));
    }
    if (!b.empty()) wakeAll(vol);   // a boundary moves water (26.13's lesson for pumps: a sleeping volume never ran them)
    return true;
}

void WaterCoreGpu::readBoundaries(Volume& vol, std::vector<GpuBoundary>& out) const {
    out = vol.hostBoundaries;
    out.resize(static_cast<size_t>(vol.boundaryCount));
}

void WaterCoreGpu::setSolids(Volume& vol, const std::vector<float>& s, const std::vector<float>& wake, const std::vector<uint8_t>& fresh, float frameSeconds) {
    settle(vol);   // 26.16
    bool any = false;
    for (size_t i = 0; i < vol.dCells && !any; ++i) any = (i < s.size() && s[i] > 0.0f) || (i < wake.size() && wake[i] > 0.0f);
    if (!any && !vol.hasSolids) return;   // nothing there and nothing was: the buffer is already zero
    vol.solidLowY = 1 << 30;   // 27.22e
    if (any) for (size_t i = 0; i < vol.dCells; ++i)
        if ((i < s.size() && s[i] > 0.0f) || (i < wake.size() && wake[i] > 0.0f)) vol.solidLowY = std::min(vol.solidLowY, static_cast<int>((i / static_cast<size_t>(vol.spec.dims.x)) % static_cast<size_t>(vol.spec.dims.y)));
    vol.hostSolid.assign(vol.dCells * 4, 0.0f);
    vol.hostSolidLo = glm::ivec3(0); vol.hostSolidHi = vol.spec.dims - glm::ivec3(1);
    for (size_t i = 0; i < vol.dCells; ++i) {
        vol.hostSolid[i * 4 + 0] = i < s.size() ? s[i] : 0.0f;
        vol.hostSolid[i * 4 + 1] = 0.0f;   // q: computed on the device from its own fill (wc_classify mode 1)
        vol.hostSolid[i * 4 + 2] = i < wake.size() ? wake[i] : 0.0f;
        vol.hostSolid[i * 4 + 3] = (i < fresh.size() && fresh[i]) ? 1.0f : 0.0f;
    }
    auto* st = reinterpret_cast<float*>(static_cast<char*>(vol.staging.mapped) + vol.offSolid);
    if (vol.bricked) {
        std::memset(st, 0, vol.cells * 16);
        std::vector<int> all;
        for (size_t sl = kFirstSlot; sl < vol.capacity; ++sl) if (vol.slotBrick[sl] >= 0) all.push_back(static_cast<int>(sl));
        // scatter the solid field only (occupancy staging is rewritten from hostOcc - unchanged)
        scatterSlots(vol, all, nullptr);
    } else {
        std::memcpy(st, vol.hostSolid.data(), vol.cells * 16);
    }
    VkCommandBuffer cmd = beginCommands();
    copy(cmd, vol.staging, vol.solid, vol.cells * 16, vol.offSolid);
    submitAndWait(cmd);
    if (!any) { vol.hostSolid.clear(); vol.hostSolidLo = glm::ivec3(0); vol.hostSolidHi = glm::ivec3(-1); }
    vol.hasSolids = any;
    vol.solidRatesPending = any;
    vol.solidFrame = std::max(frameSeconds, 1e-4f);   // T = 0 would ask for an infinite rate
    wakeAll(vol);           // a body is there (or just left): the water must move
}

void WaterCoreGpu::setSolidsBox(Volume& vol, const std::vector<float>& s, const std::vector<float>& wake, const std::vector<uint8_t>& fresh, float frameSeconds,
                                const glm::ivec3& chLo, const glm::ivec3& chHi, const glm::ivec3& lo, const glm::ivec3& hi) {
    auto hp = WaterHostProfile::Clock::now();
    // 44.2 step 1(a): no settle here - the host copies below are host memory; staging (which the call in flight may still read) is
    // written by the next step, after ITS settle (recordSolidUpload). The sync control and the dense layout keep the old path.
    const bool sync = s_solidUploadSyncForTest || !vol.bricked;
    if (sync) settle(vol);   // 26.16
    WaterHostProfile::lap("solids.4a sync settle", hp);
    const glm::ivec3 n = vol.spec.dims;
    const bool emptyBox = hi.x < lo.x || hi.y < lo.y || hi.z < lo.z;
    bool any = false;   // outside the box everything is 0 (the caller's contract), so the box decides
    if (!emptyBox) for (int z = lo.z; z <= hi.z && !any; ++z) for (int y = lo.y; y <= hi.y && !any; ++y) for (int x = lo.x; x <= hi.x && !any; ++x) {
        const size_t i = static_cast<size_t>(x) + static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z);
        any = (i < s.size() && s[i] > 0.0f) || (i < wake.size() && wake[i] > 0.0f);
    }
    WaterHostProfile::lap("solids.4b active scan", hp);
    if (!any && !vol.hasSolids) return;   // nothing there and nothing was: the buffer is already zero
    if (!vol.bricked) { setSolids(vol, s, wake, fresh, frameSeconds); return; }   // the dense (FLIP) layout: the whole upload
    vol.solidLowY = 1 << 30;   // 27.22e: the box holds every body (outside it all is 0 - the caller's contract)
    if (any) for (int y = lo.y; y <= hi.y && vol.solidLowY == (1 << 30); ++y) for (int z = lo.z; z <= hi.z; ++z) for (int x = lo.x; x <= hi.x; ++x) {
        const size_t i = static_cast<size_t>(x) + static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z);
        if ((i < s.size() && s[i] > 0.0f) || (i < wake.size() && wake[i] > 0.0f)) { vol.solidLowY = y; break; }
    }
    WaterHostProfile::lap("solids.4c low scan", hp);
    if (emptyBox) {
        vol.hostSolid.clear(); vol.hostSolidLo = glm::ivec3(0); vol.hostSolidHi = glm::ivec3(-1);
    } else {
        const glm::ivec3 d = hi - lo + glm::ivec3(1);
        const size_t cells = static_cast<size_t>(d.x) * d.y * d.z;
        vol.hostSolid.resize(cells * 4);
        vol.hostSolidLo = lo; vol.hostSolidHi = hi;
    }
    WaterHostProfile::lap("solids.4d host allocation", hp);
    if (!emptyBox) for (int z = lo.z; z <= hi.z; ++z) for (int y = lo.y; y <= hi.y; ++y) for (int x = lo.x; x <= hi.x; ++x) {
        const size_t i = static_cast<size_t>(x) + static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z);
        size_t j = 0; const bool packed = vol.hostSolidIndex(glm::ivec3(x, y, z), j); (void)packed;
        vol.hostSolid[j * 4 + 0] = i < s.size() ? s[i] : 0.0f;
        vol.hostSolid[j * 4 + 1] = 0.0f;   // q: computed on the device from its own fill (wc_classify mode 1)
        vol.hostSolid[j * 4 + 2] = i < wake.size() ? wake[i] : 0.0f;
        vol.hostSolid[j * 4 + 3] = (i < fresh.size() && fresh[i]) ? 1.0f : 0.0f;
    }
    WaterHostProfile::lap("solids.4e host box write", hp);
    // the stored bricks the box touches go up with the next step (an absent brick takes its bodies from hostSolid when it is stored);
    // several calls before one step: the union of their boxes (hostSolid holds the newest values of every cell in it - each box
    // covers every cell that was nonzero, the caller's contract). 44.5: folded, only the CHANGED box is copied and the device ages
    // the wake by this call's T (the CPU aged every nonzero cell of lo..hi by it, outside lo..hi all is 0 on both); the sync control
    // copies the whole box, CPU-aged, as before
    auto unite = [](glm::ivec3& a, glm::ivec3& b, const glm::ivec3& l, const glm::ivec3& h) {
        if (h.x < l.x || h.y < l.y || h.z < l.z) return;
        if (b.x < a.x || b.y < a.y || b.z < a.z) { a = l; b = h; } else { a = glm::min(a, l); b = glm::max(b, h); }
    };
    if (!vol.solidUpPending) { vol.solidUpLo = glm::ivec3(0); vol.solidUpHi = glm::ivec3(-1); vol.solidWakeLo = glm::ivec3(0); vol.solidWakeHi = glm::ivec3(-1); }
    if (sync) unite(vol.solidUpLo, vol.solidUpHi, lo, hi);
    else { unite(vol.solidUpLo, vol.solidUpHi, chLo, chHi); vol.pendingWakeAges.push_back(std::max(frameSeconds, 1e-4f)); }   // the CPU's T
    unite(vol.solidWakeLo, vol.solidWakeHi, lo, hi);
    vol.solidUpPending = true;
    if (any && !emptyBox) {   // 51 S1: a body is a disturbance - its box's centre, in world metres
        const glm::vec3 mid = (glm::vec3(lo + hi) * 0.5f + glm::vec3(0.5f) + glm::vec3(vol.spec.origin)) * vol.spec.h;
        noteDisturbance(vol, mid);
    }
    vol.hasSolids = any;
    vol.solidRatesPending = any;
    vol.solidFrame = std::max(frameSeconds, 1e-4f);   // T = 0 would ask for an infinite rate
    WaterHostProfile::lap("solids.4f pending state", hp);
    // a body is there (or just left): the water must move. 26.31: with the partial wake, the box's columns (it holds the bodies and
    // the cells they left - the caller's contract); a stone in the pond woke all of it every frame it moved (measured: 1,664 of
    // 1,664 columns awake for the whole 15 s of the owner's video take). Applied now (so the volume is stepped) AND again after the
    // step's settle (44.2: the collect of the call in flight came first when this function settled; it may freeze them again)
    vol.solidWakePending = true;
    applySolidWake(vol);
    WaterHostProfile::lap("solids.4g wake columns", hp);
    if (sync) flushSolidUpload(vol);
    WaterHostProfile::lap("solids.4h sync flush", hp);
}

void WaterCoreGpu::applySolidWake(Volume& vol) {
    // the bodies' whole box (every nonzero cell - as before the fold), not the copied one
    const glm::ivec3 lo = vol.solidWakeLo, hi = vol.solidWakeHi;
    const bool emptyBox = hi.x < lo.x || hi.y < lo.y || hi.z < lo.z;
    if (vol.partialWake) { if (!emptyBox) wakeBox(vol, lo, hi); else { vol.asleep = false; vol.quietTicks = 0; vol.quietRef = 0.0; } }
    else if (!vol.wakeAllPending) wakeAll(vol);
    else { vol.asleep = false; vol.quietTicks = 0; vol.quietRef = 0.0; }   // pending already: not counted twice (wakeAllCount)
}

void WaterCoreGpu::recordSolidUpload(VkCommandBuffer cmd, Volume& vol) {
    if (!vol.solidUpPending) return;
    const glm::ivec3 lo = vol.solidUpLo, hi = vol.solidUpHi;
    vol.solidUpPending = false; vol.solidUpLo = glm::ivec3(0); vol.solidUpHi = glm::ivec3(-1);
    // 44.5: the wake ages on the device first, by each pending call's T in order (wc_classify mode 3), then the changed cells are
    // overwritten with the CPU's values - every stored cell, the slots' order irrelevant (a pure per-cell map)
    if (!vol.pendingWakeAges.empty() && s_skipWakeAgeForTest) vol.pendingWakeAges.clear();   // the red
    if (!vol.pendingWakeAges.empty()) {
        WcPush ap; ap.mode = 3; ap.iparam = static_cast<int32_t>(vol.capacity * vol.bc);
        for (float T : vol.pendingWakeAges) { ap.param0 = T; dispatch(cmd, *vol.pipes[Classify], ap, vol.capacity * vol.bc); }
        vol.pendingWakeAges.clear();
    }
    if (hi.x < lo.x || hi.y < lo.y || hi.z < lo.z) return;
    std::vector<int> slots;
    const glm::ivec3 b0 = (lo + vol.o) / vol.bs(), b1 = (hi + vol.o) / vol.bs();
    for (int bz = b0.z; bz <= b1.z; ++bz) for (int by = b0.y; by <= b1.y; ++by) for (int bx = b0.x; bx <= b1.x; ++bx) {
        if (bx < 0 || by < 0 || bz < 0 || bx >= vol.bn.x || by >= vol.bn.y || bz >= vol.bn.z) continue;
        const int slot = vol.map[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (by + static_cast<size_t>(vol.bn.y) * bz)];
        if (slot >= kFirstSlot) slots.push_back(slot);   // 26.18: never the sentinels
    }
    std::sort(slots.begin(), slots.end());
    if (slots.empty()) return;
    // 44.5: the bodies' fields only - scatterSlots also rewrote every cell's occupancy, which this copy does not send (0.8 ms a frame
    // in the pond scene, measured as the fold's "residency" cost); 16 bytes a cell straight from hostSolid
    {
        char* st = static_cast<char*>(vol.staging.mapped);
        auto* ss = reinterpret_cast<float*>(st + vol.offSolid);
        const glm::ivec3 n = vol.spec.dims;
        forRanges(static_cast<int>(slots.size()), slots.size() >= 64 ? m_hostThreads : 1, [&](int s0, int s1) {
            for (int si = s0; si < s1; ++si) {
                const int slot = slots[static_cast<size_t>(si)];
                const int packed = vol.slotBrick[static_cast<size_t>(slot)];
                const glm::ivec3 base = glm::ivec3(packed & 1023, (packed >> 10) & 1023, (packed >> 20) & 1023) * vol.bs() - vol.o;
                float* dst = ss + static_cast<size_t>(slot) * vol.bc * 4;
                for (int l = 0; l < static_cast<int>(vol.bc); ++l) {
                    const glm::ivec3 c = base + glm::ivec3(l & 7, l >> 6, (l >> 3) & 7);   // local = x + 8 z + 64 y (26.17)
                    size_t sd = 0;
                    const bool in = c.x >= 0 && c.y >= 0 && c.z >= 0 && c.x < n.x && c.y < n.y && c.z < n.z && vol.hostSolidIndex(c, sd);
                    if (in) std::memcpy(dst + l * 4, &vol.hostSolid[sd * 4], 16);
                    else std::memset(dst + l * 4, 0, 16);
                }
            }
        });
    }
    for (size_t a = 0; a < slots.size();) {   // contiguous slots in one copy
        size_t e = a + 1;
        while (e < slots.size() && slots[e] == slots[e - 1] + 1) ++e;
        const VkDeviceSize first = static_cast<VkDeviceSize>(slots[a]) * vol.bc * 16, bytes = static_cast<VkDeviceSize>(e - a) * vol.bc * 16;
        copy(cmd, vol.staging, vol.solid, bytes, vol.offSolid + first, first);
        a = e;
    }
}

bool WaterCoreGpu::readSolidForTest(Volume& vol, std::vector<float>& dense) {
    if (!vol.bricked || !vol.staging.mapped) return false;
    flushSolidUpload(vol);   // anything pending first: the state the next step would read
    settle(vol);
    VkCommandBuffer cmd = beginCommands();
    copy(cmd, vol.solid, vol.staging, vol.cells * 16, 0, vol.offSolid);
    submitAndWait(cmd);
    const auto* ss = reinterpret_cast<const float*>(static_cast<const char*>(vol.staging.mapped) + vol.offSolid);
    const glm::ivec3 n = vol.spec.dims;
    dense.assign(static_cast<size_t>(n.x) * n.y * n.z * 4, 0.0f);
    for (int z = 0; z < n.z; ++z) for (int y = 0; y < n.y; ++y) for (int x = 0; x < n.x; ++x) {
        const long i = storageIndex(vol, x, y, z);
        const size_t d = (static_cast<size_t>(x) + static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z)) * 4;
        if (i < 0) { dense[d + 2] = -1.0f; continue; }   // 50.6g: a cell of a brick NOT stored reads -1 in the wake lane (it has no device copy:
                                                         // it takes the bodies' fields from hostSolid when it is stored) - never a 0 to compare
        std::memcpy(&dense[d], ss + static_cast<size_t>(i) * 4, 16);
    }
    return true;
}

void WaterCoreGpu::flushSolidUpload(Volume& vol) {
    if (!vol.solidUpPending) return;
    settle(vol);
    VkCommandBuffer cmd = beginCommands();
    recordSolidUpload(cmd, vol);
    submitAndWait(cmd);
    vol.solidWakePending = false;
}

bool WaterCoreGpu::readBirths(Volume& vol, std::vector<float>& out) const {
    if (!vol.birthsFresh || !vol.staging.mapped) return false;
    vol.birthsFresh = false;
    out.assign(vol.dColumns * 8, 0.0f);
    // 26.11: the packed list - 8 floats per column with births, its dense index in slot 7 (unused in the record: written back as 0)
    const auto* st = reinterpret_cast<const float*>(vol.hostBirths.data());   // 26.16: the collected call's copy
    for (uint32_t k = 0; k < vol.hostCount[1]; ++k) {
        uint32_t c; std::memcpy(&c, st + k * 8 + 7, 4);
        if (c < vol.dColumns) { std::memcpy(&out[static_cast<size_t>(c) * 8], st + k * 8, 28); }
    }
    return true;
}

bool WaterCoreGpu::readBirthRecords(Volume& vol, std::vector<float>& out) const {
    if (!vol.birthsFresh || !vol.staging.mapped) return false;
    vol.birthsFresh = false;
    const auto* st = reinterpret_cast<const float*>(vol.hostBirths.data());   // 26.16: the collected call's copy
    out.assign(st, st + static_cast<size_t>(vol.hostCount[1]) * 8);
    return true;
}

bool WaterCoreGpu::readUnits(const Volume& vol, std::vector<glm::vec4>& out, glm::ivec3& dims, glm::ivec3& cellOffset) const {
    if (!vol.bricked || vol.hostUnits.empty()) return false;
    out = vol.hostUnits;
    dims = glm::ivec3(vol.bn.x, static_cast<int>(vol.nuy), vol.bn.z);
    cellOffset = -vol.o;
    return true;
}

bool WaterCoreGpu::readSurface(const Volume& vol, float* out, bool keep) const {
    if (!vol.surfaceValid || !vol.staging.mapped) return false;
    auto* cols = reinterpret_cast<Core::Water::SurfaceColumn*>(out);
    auto applyRestTops = [&]() {
        const size_t n = std::min(vol.dColumns, vol.hostSurfaceRestTop.size());
        for (size_t c = 0; c < n; ++c) {
            const float rest = vol.hostSurfaceRestTop[c];
            if (cols[c].runs > 0.0f && (rest != 0.0f || std::signbit(rest))) cols[c].pad1 = rest;
        }
    };
    // 26.33: a call that covered only its awake columns updates those and keeps the rest of `out` - which must be this volume's
    // field as of the call before (the caller's last read: `keep`, and no collected call skipped)
    const bool partial = !vol.hostSurfCols.empty();
    // 66 built and patched this whole dense host field while collecting the fenced call. It is exactly the packed records plus the
    // dry columns and solid tops read below, so copying it avoids decoding every wet record and allocating/scanning a second wet mask.
    // Unlike the packed partial fallback it does not depend on `out` holding the preceding call: the unchanged columns are already here.
    if (vol.hostSurfaceDenseValid && vol.hostSurfaceDense.size() == vol.dColumns) {
        vol.surfReadAt = vol.surfCollected;
        std::memcpy(cols, vol.hostSurfaceDense.data(), vol.dColumns * sizeof(Core::Water::SurfaceColumn));
        applyRestTops();
        ++s_surfaceDenseCopiesForTest;
        return true;
    }
    if (partial && (!keep || vol.surfReadAt + 1 < vol.surfCollected)) return false;
    vol.surfReadAt = vol.surfCollected;
    // 26.11: every column starts dry - no water, ground at the host's solid top (a pure function of the grid: a bricked volume reads
    // what the dense box reads, absent bricks included) - and the packed wet columns are scattered over it
    // 26.30 step 3: one pass over the columns - each wet column is written whole and marked, then only the unmarked (dry) ones are
    // reset (it reset all, then wrote the wet ones over: twice the 4.6 MB of a 32 x 28 m pond, every step)
    auto solidTop = [&](size_t c) { return c < vol.hostSolidTop.size() ? vol.hostSolidTop[c] : -1e30f; };
    std::vector<uint8_t> wet(vol.dColumns, 0);
    const char* st = vol.hostSurf.data();   // 26.16: the collected call's copy: [one-run records | multi-run records]
    s_surfacePackedRecordsDecodedForTest += static_cast<long>(vol.hostCount[0]) + static_cast<long>(vol.hostCount[2]);
    for (uint32_t k = 0; k < vol.hostCount[0]; ++k) {   // one run: top, bottom, u, w, body, column
        float r[6]; std::memcpy(r, st + static_cast<size_t>(k) * kOneRunSurfaceRecordBytes, kOneRunSurfaceRecordBytes);
        uint32_t c; std::memcpy(&c, &r[5], 4);
        if (c >= vol.dColumns) continue;
        Core::Water::SurfaceColumn o;
        o.solidTopY = solidTop(c);
        o.top[0] = r[0]; o.bottom[0] = r[1]; o.runs = 1.0f; o.u = r[2]; o.w = r[3]; o.bodyAtSurface = r[4];
        if (c < vol.hostSurfaceRestTop.size() && (vol.hostSurfaceRestTop[c] != 0.0f || std::signbit(vol.hostSurfaceRestTop[c]))) o.pad1 = vol.hostSurfaceRestTop[c];
        cols[c] = o; wet[c] = 1;
    }
    const char* sm = st + static_cast<size_t>(vol.hostCount[0]) * kOneRunSurfaceRecordBytes;
    for (uint32_t k = 0; k < vol.hostCount[2]; ++k) {   // several runs: the full record, the column in pad2
        Core::Water::SurfaceColumn rec; std::memcpy(&rec, sm + static_cast<size_t>(k) * sizeof(rec), sizeof(rec));
        uint32_t c; std::memcpy(&c, &rec.pad2, 4);
        if (c >= vol.dColumns) continue;
        rec.pad2 = 0.0f; rec.solidTopY = solidTop(c);
        if (c < vol.hostSurfaceRestTop.size() && (vol.hostSurfaceRestTop[c] != 0.0f || std::signbit(vol.hostSurfaceRestTop[c]))) rec.pad1 = vol.hostSurfaceRestTop[c];
        cols[c] = rec; wet[c] = 1;
    }
    if (partial && !s_partialSurfaceResetAllForTest) {   // 26.33: only the covered columns that are dry now are reset; a frozen column keeps what it was
        ++s_partialSurfaceReads;
        const int nx = vol.spec.dims.x, nz = vol.spec.dims.z;
        for (int e : vol.hostSurfCols) {
            const int bx = e & 1023, bz = (e >> 10) & 1023;
            for (int lz = 0; lz < 8; ++lz) for (int lx = 0; lx < 8; ++lx) {
                const int x = bx * 8 + lx - vol.o.x, z = bz * 8 + lz - vol.o.z;
                if (x < 0 || z < 0 || x >= nx || z >= nz) continue;
                const size_t c = static_cast<size_t>(x) + static_cast<size_t>(nx) * static_cast<size_t>(z);
                if (c < vol.dColumns && !wet[c]) { cols[c] = Core::Water::SurfaceColumn{}; cols[c].solidTopY = solidTop(c); }
            }
        }
        applyRestTops();
        return true;
    }
    for (size_t c = 0; c < vol.dColumns; ++c)
        if (!wet[c]) { cols[c] = Core::Water::SurfaceColumn{}; cols[c].solidTopY = solidTop(c); }
    applyRestTops();
    return true;
}

void WaterCoreGpu::setSurfaceRestTops(Volume& vol, const std::vector<float>& tops) {
    if (!vol.bricked || tops.size() != vol.dColumns || !vol.surfaceRestTop.mapped) return;
    settle(vol);
    vol.hostSurfaceRestTop = tops;
    std::memcpy(vol.surfaceRestTop.mapped, tops.data(), tops.size() * sizeof(float));
}

void WaterCoreGpu::setSurfaceRestTopRect(Volume& vol, const Core::Water::WaterSurfaceField& field,
                                         int x0, int z0, int x1, int z1) {
    if (!vol.bricked || field.nx != vol.spec.dims.x || field.nz != vol.spec.dims.z ||
        field.cols.size() != vol.dColumns || !vol.surfaceRestTop.mapped) return;
    settle(vol);
    if (vol.hostSurfaceRestTop.size() != vol.dColumns) vol.hostSurfaceRestTop.assign(vol.dColumns, 0.0f);
    auto* dst = static_cast<float*>(vol.surfaceRestTop.mapped);
    x0 = std::max(x0, 0); z0 = std::max(z0, 0); x1 = std::min(x1, field.nx); z1 = std::min(z1, field.nz);
    vol.prepMeshX0 = std::min(vol.prepMeshX0, std::max(0, x0 - 1));
    vol.prepMeshZ0 = std::min(vol.prepMeshZ0, std::max(0, z0 - 1));
    vol.prepMeshX1 = std::max(vol.prepMeshX1, std::min(field.nx, x1 + 1));
    vol.prepMeshZ1 = std::max(vol.prepMeshZ1, std::min(field.nz, z1 + 1));
    for (int z = z0; z < z1; ++z) for (int x = x0; x < x1; ++x) {
        const size_t c = static_cast<size_t>(x) + static_cast<size_t>(field.nx) * z;
        const float rest = field.cols[c].pad1;
        if (rest == 0.0f && !std::signbit(rest)) continue;
        vol.hostSurfaceRestTop[c] = rest;
        dst[c] = rest;
    }
}

void WaterCoreGpu::queueSurfaceColumns(Volume& vol, const Core::Water::WaterSurfaceField& field, int x0, int z0, int x1, int z1) {
    if (!vol.bricked || field.nx != vol.spec.dims.x || field.nz != vol.spec.dims.z || field.cols.size() != vol.dColumns) return;
    // 58.3 item 1: with no call in flight the rectangle goes straight into the upload buffer as rows (queueSurfaceRows) - one entry a
    // column (68 B each, sorted and merged in the next call) was 5.4-5.5 ms of a patch's first calls live (gpu.08d), a woken tile
    // queuing its whole seed surface. In flight (the buffer may still be read), queued a column at a time as before
    if (vol.surfUp.mapped && !vol.inFlight && !s_surfaceWritesAsColumnsForTest) { queueSurfaceRows(vol, field, x0, z0, x1, z1); return; }
    x0 = std::max(x0, 0); z0 = std::max(z0, 0); x1 = std::min(x1, field.nx); z1 = std::min(z1, field.nz);
    for (int z = z0; z < z1; ++z) for (int x = x0; x < x1; ++x) {
        const uint32_t c = static_cast<uint32_t>(x + field.nx * z);
        vol.surfPending.push_back({c, field.cols[c]});
    }
}

void WaterCoreGpu::queueSurfaceRows(Volume& vol, const Core::Water::WaterSurfaceField& field, int x0, int z0, int x1, int z1) {
    if (!vol.bricked || field.nx != vol.spec.dims.x || field.nz != vol.spec.dims.z || field.cols.size() != vol.dColumns) return;
    if (!vol.surfUp.mapped || (s_surfaceWritesAsColumnsForTest && !vol.surfPending.empty())) {   // the 58.2 rule (the reference path)
        x0 = std::max(x0, 0); z0 = std::max(z0, 0); x1 = std::min(x1, field.nx); z1 = std::min(z1, field.nz);
        for (int z = z0; z < z1; ++z) for (int x = x0; x < x1; ++x) { const uint32_t c = static_cast<uint32_t>(x + field.nx * z); vol.surfPending.push_back({c, field.cols[c]}); }
        return;
    }
    x0 = std::max(x0, 0); z0 = std::max(z0, 0); x1 = std::min(x1, field.nx); z1 = std::min(z1, field.nz);
    if (x1 <= x0 || z1 <= z0) return;
    settle(vol);   // the upload buffer is written now: no earlier call may still be reading it
    auto* rec = static_cast<Core::Water::SurfaceColumn*>(vol.surfUp.mapped);
    // 58.3: column writes queued earlier (while a call was in flight) land first - this write is later and must win
    for (const auto& [c, r] : vol.surfPending) if (c < vol.dColumns) { rec[c] = r; vol.surfRows.push_back({c, 1u}); }
    vol.surfPending.clear();
    for (int z = z0; z < z1; ++z) {
        const uint32_t c = static_cast<uint32_t>(x0 + field.nx * z), n = static_cast<uint32_t>(x1 - x0);
        std::memcpy(rec + c, field.cols.data() + c, n * sizeof(Core::Water::SurfaceColumn));
        vol.surfRows.push_back({c, n});
    }
}

WaterCoreGpu::SurfaceView WaterCoreGpu::surfaceView(const Volume& vol) const {
    SurfaceView v;
    if (!s_gpuSurface || !vol.bricked || !vol.meshValid) return v;
    const int slot = vol.surfaceSlots.current();
    if (slot < 0) return v;
    v.surf = vol.surfDraw[slot].buf; v.surfBytes = vol.surfDraw[slot].bytes; v.corners = vol.meshCorners[slot].buf; v.cornersBytes = vol.meshCorners[slot].bytes;
    v.meta = vol.meshMeta[slot].buf; v.metaBytes = vol.meshMeta[slot].bytes; v.list = vol.meshList[slot].buf; v.listBytes = vol.meshList[slot].bytes; v.args = vol.meshArgs[slot].buf;
    v.origin = vol.spec.origin; v.nx = vol.spec.dims.x; v.nz = vol.spec.dims.z; v.h = vol.spec.h; v.serial = vol.serial; v.ok = true;
    return v;
}

bool WaterCoreGpu::expandSurfaceForTest(Volume& vol, std::vector<float>& vertices) {
    vertices.clear();
    settle(vol);
    if (!s_gpuSurface || !vol.bricked || !vol.meshValid) return false;
    const uint32_t entries = std::min(vol.lastMeshEntries, vol.meshListCap);
    const size_t quadsMax = vol.dColumns + entries + 16;
    Buffer out, count;
    if (!createBuffer(out, quadsMax * 4 * 12 * 4, true, nullptr) || !createBuffer(count, 16, true, nullptr)) { destroyBuffer(out); destroyBuffer(count); return false; }
    Vulkan::ComputePipeline& p = *vol.pipes[SurfaceMesh];
    p.bindBuffer(6, out.buf, out.bytes); p.bindBuffer(7, count.buf, count.bytes); p.updateDescriptors();
    WcPush mp{}; mp.nx = vol.spec.dims.x; mp.ny = vol.spec.dims.y; mp.nz = vol.spec.dims.z; mp.h = vol.spec.h; mp.mode = 2;
    mp.param0 = static_cast<float>(vol.spec.origin.x); mp.param1 = static_cast<float>(vol.spec.origin.z); mp.iparam = 0;   // the ripple layer + 1: none
    fillPushBricks(vol, mp);
    VkCommandBuffer cmd = beginCommands();
    dispatch(cmd, p, mp, vol.dColumns + entries);
    submitAndWait(cmd);
    const uint32_t q = std::min<uint32_t>(*static_cast<const uint32_t*>(count.mapped), static_cast<uint32_t>(quadsMax));
    const auto* v = static_cast<const float*>(out.mapped);
    vertices.assign(v, v + static_cast<size_t>(q) * 4 * 12);
    const int slot = std::max(0, vol.surfaceSlots.current());
    p.bindBuffer(6, vol.meshList[slot].buf, vol.meshList[slot].bytes); p.bindBuffer(7, vol.meshArgs[slot].buf, vol.meshArgs[slot].bytes); p.updateDescriptors();
    destroyBuffer(out); destroyBuffer(count);
    return true;
}

void WaterCoreGpu::markSurfaceGraphicsUse(uint64_t serial) {
    for (Volume* vol : m_volumes) if (vol) vol->surfaceSlots.markCurrentGraphicsUse(serial);
}

uint64_t WaterCoreGpu::graphicsWaitValue() const {
    uint64_t surfaceReady = 0;
    for (const Volume* vol : m_volumes)
        if (vol && vol->surfaceSlots.current() >= 0)
            surfaceReady = std::max(surfaceReady, vol->surfaceReadyValue);
    return m_frameSync.graphicsValueBeforeWaterRead(surfaceReady);
}

void WaterCoreGpu::readSources(Volume& vol, std::vector<GpuSource>& out) const {
    // 26.16: the call copies the sources out with its other results; the copy taken when it was collected (or the set list)
    out = vol.hostSources;
    out.resize(static_cast<size_t>(vol.sourceCount));
}

double WaterCoreGpu::sumFLoForTest(Volume& vol) {
    settle(vol);
    Buffer tmp; std::string err;
    if (!vol.fLo.buf || !createBuffer(tmp, vol.fLo.bytes, true, &err)) return 0.0;
    VkCommandBuffer cmd = beginCommands(); copy(cmd, vol.fLo, tmp, vol.fLo.bytes); submitAndWait(cmd);
    double s = 0.0;
    const float* a = static_cast<const float*>(tmp.mapped);
    for (size_t i = 0; i < vol.fLo.bytes / sizeof(float); ++i) s += a[i];   // absent / free slots hold 0 (cleared when a slot is taken)
    destroyBuffer(tmp);
    return s;
}

void WaterCoreGpu::download(Volume& vol, WaterGrid& g) const {
    const_cast<WaterCoreGpu*>(this)->settle(vol);   // 26.16
    VkCommandBuffer cmd = beginCommands();
    copy(cmd, vol.f, vol.staging, liveCells(vol) * sizeof(float));
    copy(cmd, vol.u, vol.staging, liveLattice(vol, 0) * sizeof(float), 0, vol.offU);
    copy(cmd, vol.v, vol.staging, liveLattice(vol, 1) * sizeof(float), 0, vol.offV);
    copy(cmd, vol.w, vol.staging, liveLattice(vol, 2) * sizeof(float), 0, vol.offW);
    submitAndWait(cmd);
    const auto* st = static_cast<const char*>(vol.staging.mapped);
    if (!vol.bricked) {
        std::memcpy(g.fData().data(), st, vol.cells * sizeof(float));
        std::memcpy(g.uData().data(), st + vol.offU, vol.nu * sizeof(float));
        std::memcpy(g.vData().data(), st + vol.offV, vol.nv * sizeof(float));
        std::memcpy(g.wData().data(), st + vol.offW, vol.nw * sizeof(float));
        return;
    }
    const auto* sf = reinterpret_cast<const float*>(st); const auto* su = reinterpret_cast<const float*>(st + vol.offU);
    const auto* sv = reinterpret_cast<const float*>(st + vol.offV); const auto* sw = reinterpret_cast<const float*>(st + vol.offW);
    const glm::ivec3 n = vol.spec.dims;
    // an absent brick is dry air: zero first, then every stored site
    std::fill(g.fData().begin(), g.fData().end(), 0.0f); std::fill(g.uData().begin(), g.uData().end(), 0.0f);
    std::fill(g.vData().begin(), g.vData().end(), 0.0f); std::fill(g.wData().begin(), g.wData().end(), 0.0f);
    for (size_t slot = 1; slot < static_cast<size_t>(vol.slotsUsed); ++slot) {
        const int packed = vol.slotBrick[slot];
        if (packed < 0) continue;
        const glm::ivec3 b(packed & 1023, (packed >> 10) & 1023, (packed >> 20) & 1023);
        for (int l = 0; l < static_cast<int>(vol.bc); ++l) {
            const glm::ivec3 c = b * vol.bs() + glm::ivec3(l & 7, l >> 6, (l >> 3) & 7) - vol.o;   // local = x + 8 z + 64 y (26.17)
            const size_t i = slot * vol.bc + l;
            if (c.x < 0 || c.y < 0 || c.z < 0) continue;
            if (c.x < n.x && c.y < n.y && c.z < n.z) g.f(c.x, c.y, c.z) = sf[i];
            if (c.x <= n.x && c.y < n.y && c.z < n.z) g.u(c.x, c.y, c.z) = su[i];
            if (c.x < n.x && c.y <= n.y && c.z < n.z) g.v(c.x, c.y, c.z) = sv[i];
            if (c.x < n.x && c.y < n.y && c.z <= n.z) g.w(c.x, c.y, c.z) = sw[i];
        }
    }
    // 27.22: a tall cell is its column's water from its bed up - the host's dense grid gets it back as cells (the volume spread
    // evenly, the side velocities down the open overlap, vertical velocity 0 inside): the CPU readers (write-back, census, the
    // surface fallback) see ordinary water
    if (vol.tallActive && vol.tallH.size() == vol.dColumns) {
        const int T = vol.tallY;
        for (int z = 0; z < n.z; ++z) for (int x = 0; x < n.x; ++x) {
            const int Hc = vol.tallH[static_cast<size_t>(x) + static_cast<size_t>(n.x) * z];
            if (Hc <= 1 || T < 0 || T >= n.y) continue;
            const int ox = x > 0 ? std::min(Hc, vol.tallH[static_cast<size_t>(x - 1) + static_cast<size_t>(n.x) * z]) : 1;
            const int oz = z > 0 ? std::min(Hc, vol.tallH[static_cast<size_t>(x) + static_cast<size_t>(n.x) * (z - 1)]) : 1;
            const float share = g.f(x, T, z) / static_cast<float>(Hc), uT = g.u(x, T, z), wT = g.w(x, T, z);
            for (int y = std::max(0, T - Hc + 1); y <= T; ++y) {
                g.f(x, y, z) = share;
                g.u(x, y, z) = y >= T - ox + 1 ? uT : 0.0f;
                g.w(x, y, z) = y >= T - oz + 1 ? wT : 0.0f;
                if (y < T) g.v(x, y + 1, z) = 0.0f;
            }
        }
    }
}

double WaterCoreGpu::diagLaunchCost(Volume& vol, int n, int groups, bool barriers) {
    settle(vol);
    VkQueryPool qp = VK_NULL_HANDLE;
    VkQueryPoolCreateInfo qi{}; qi.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = 2;
    if (vkCreateQueryPool(m_device, &qi, nullptr, &qp) != VK_SUCCESS) return -1.0;
    WcPush push; push.nx = vol.spec.dims.x; push.ny = vol.spec.dims.y; push.nz = vol.spec.dims.z; fillPushBricks(vol, push);
    push.slotsUsed = 0;   // every workgroup returns at once: the launch alone
    VkCommandBuffer cmd = beginCommands();
    vkCmdResetQueryPool(cmd, qp, 0, 2);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, 0);
    for (int k = 0; k < n; ++k) { dispatchNoBarrier(cmd, *vol.pipes[Bricks], push, static_cast<size_t>(groups) * 64, 64); if (barriers) barrier(cmd); }
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, 1);
    submitAndWait(cmd);
    uint64_t q[2] = {0, 0};
    double ms = -1.0;
    if (vkGetQueryPoolResults(m_device, qp, 0, 2, sizeof(q), q, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS) {
        VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(m_physical, &pp);
        ms = static_cast<double>(q[1] - q[0]) * pp.limits.timestampPeriod * 1e-6;
    }
    vkDestroyQueryPool(m_device, qp, nullptr);
    return ms;
}

double WaterCoreGpu::diagTimestampCost(int gaps, int repetitions) {
    gaps = std::clamp(gaps, 1, 255);
    repetitions = std::clamp(repetitions, 1, 31);
    const uint32_t count = static_cast<uint32_t>(gaps + 1);
    VkQueryPool qp = VK_NULL_HANDLE;
    VkQueryPoolCreateInfo qi{}; qi.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = count;
    if (vkCreateQueryPool(m_device, &qi, nullptr, &qp) != VK_SUCCESS) return -1.0;
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(m_physical, &pp);
    std::vector<double> perGap;
    std::vector<uint64_t> q(count);
    perGap.reserve(static_cast<size_t>(repetitions));
    for (int r = 0; r < repetitions; ++r) {
        VkCommandBuffer cmd = beginCommands();
        vkCmdResetQueryPool(cmd, qp, 0, count);
        for (uint32_t i = 0; i < count; ++i)
            vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, i);
        submitAndWait(cmd);
        if (vkGetQueryPoolResults(m_device, qp, 0, count, q.size() * sizeof(uint64_t), q.data(), sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS && q.back() >= q.front())
            perGap.push_back(static_cast<double>(q.back() - q.front()) * pp.limits.timestampPeriod * 1e-6 / gaps);
    }
    vkDestroyQueryPool(m_device, qp, nullptr);
    if (perGap.empty()) return -1.0;
    std::sort(perGap.begin(), perGap.end());
    return perGap[perGap.size() / 2];
}

// 49 item 4: the bricks an expand from tall layer y would store - under a stored tall-layer brick, not all-solid ground
size_t WaterCoreGpu::tallExpandBricks(const Volume& vol, int tallY) const {
    if (!vol.bricked || vol.map.size() != vol.mapCount) return 0;
    const int tb = (tallY + vol.o.y) / vol.by;
    const bool ground = vol.groundOn && vol.allSolid.size() == vol.mapCount;
    size_t n = 0;
    for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
        auto at = [&](int b) { return static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (static_cast<size_t>(b) + static_cast<size_t>(vol.bn.y) * bz); };
        if (tb < 0 || tb >= vol.bn.y || vol.map[at(tb)] < kFirstSlot) continue;
        for (int b = 0; b < tb; ++b) if (vol.map[at(b)] < kFirstSlot && !(ground && vol.allSolid[at(b)])) ++n;
    }
    return n;
}

// 49 item 5: a brick column with a stored brick under the tall layer's brick and no stored tall-layer brick - the collapse (wc_tall.comp
// mode 0 runs only where cell T is stored) would leave that water under the floor, and the residency make its bricks ground
bool WaterCoreGpu::tallStrandsWater(const Volume& vol, int tallY) const {
    if (!vol.bricked || vol.map.size() != vol.mapCount) return false;
    const int tb = (tallY + vol.o.y) / vol.by;
    if (tb <= 0 || tb >= vol.bn.y) return false;
    for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
        auto at = [&](int b) { return static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (static_cast<size_t>(b) + static_cast<size_t>(vol.bn.y) * bz); };
        if (vol.map[at(tb)] >= kFirstSlot) continue;
        for (int b = 0; b < tb; ++b) if (vol.map[at(b)] >= kFirstSlot) return true;
    }
    return false;
}

// 27.22 TALL CELLS (docs/WaterCore.md 27.22)
bool WaterCoreGpu::setTall(Volume& vol, int tallY, const std::vector<int>& heights, std::string* err) {
    auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
    if (!vol.bricked || !vol.sparse) return fail("tall cells need a sparse bricked fill volume");
    if (!vol.groundOn || vol.groundAsAir) return fail("tall cells need ground bricks (26.18): the cells under the tall layer read the ground sentinel");
    if (vol.tallActive || vol.tallPending) return fail("tall cells are active or pending - clear them first");
    if (tallY < 1 || tallY >= vol.spec.dims.y || ((tallY + vol.o.y) % vol.by) != 0) return fail("the tall layer must be the bottom cell of a brick inside the box");
    if (heights.size() != vol.dColumns) return fail("one height per column of the box");
    // 49 design-check item 2: the expand must always fit (a held brick strands its column's water) - a fixed pool cannot grow for it
    if (!vol.growable) return fail("tall cells need a growable slot pool (the expand must fit)");
    settle(vol);
    vol.tallY = tallY; vol.tallH = heights; vol.tallPending = 1;
    vol.tallColumns = 0;
    for (int hgt : heights) vol.tallColumns += hgt > 1 ? 1 : 0;
    return true;
}

void WaterCoreGpu::clearTall(Volume& vol) {
    if (!vol.tallActive && vol.tallPending != 1) return;
    settle(vol);
    if (vol.tallPending == 1) { vol.tallPending = 0; vol.tallY = -1; vol.tallH.clear(); vol.tallColumns = 0; return; }   // never collapsed
    // 49 item 4: grow the pool for the expand NOW (before the call's command buffer) - the residency grows only on the next call
    const size_t want = static_cast<size_t>(std::max(vol.storedCount, 0)) + tallExpandBricks(vol, vol.tallY);
    if (want + want / 8 + kFirstSlot > vol.capacity) growPool(vol, want + want / 4);
    vol.tallPending = 2;
}

void WaterCoreGpu::readPressure(Volume& vol, std::vector<float>& p) const { readCells(vol, "p", p); }

void WaterCoreGpu::readCells(Volume& vol, const char* which, std::vector<float>& out) const {
    const_cast<WaterCoreGpu*>(this)->settle(vol);   // 26.16
    const std::string w(which);
    const bool solidComp = w == "solid_s" || w == "solid_q" || w == "solid_wake" || w == "solid_ledger";
    const int comp = w == "solid_s" ? 0 : w == "solid_q" ? 1 : w == "solid_wake" ? 2 : 3;
    const Buffer* b = solidComp ? &vol.solid : w == "f" ? &vol.f : w == "p" ? &vol.p : w == "liq" ? &vol.liq : w == "rhs" ? &vol.rhs : w == "diag" ? &vol.diag : w == "res" ? &vol.res : &vol.occ;
    const VkDeviceSize stride = solidComp ? 16 : 4, region = solidComp ? vol.offSolid : vol.offP;
    VkCommandBuffer cmd = beginCommands();
    copy(cmd, *b, vol.staging, liveCells(vol) * stride, 0, region);
    submitAndWait(cmd);
    const char* st = static_cast<const char*>(vol.staging.mapped) + region;
    const bool asUint = w == "liq" || w == "occ";
    auto valueAt = [&](size_t i) -> float {
        if (solidComp) return reinterpret_cast<const float*>(st)[i * 4 + comp];
        if (asUint) return static_cast<float>(reinterpret_cast<const uint32_t*>(st)[i]);
        return reinterpret_cast<const float*>(st)[i];
    };
    out.assign(vol.dCells, 0.0f);
    const glm::ivec3 n = vol.spec.dims;
    for (int z = 0; z < n.z; ++z) for (int y = 0; y < n.y; ++y) for (int x = 0; x < n.x; ++x) {
        const long i = storageIndex(vol, x, y, z);
        if (i >= 0) out[static_cast<size_t>(x) + static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z)] = valueAt(static_cast<size_t>(i));
    }
}

void WaterCoreGpu::barrier(VkCommandBuffer cmd) const {
    ++m_barrierCount;
    VkMemoryBarrier mb{}; mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

void WaterCoreGpu::dispatchNoBarrier(VkCommandBuffer cmd, Vulkan::ComputePipeline& pipe, const WcPush& push, size_t threads, uint32_t local) const {
    if (threads == 0) return;
    ++m_dispatchCount;
    pipe.bind(cmd);
    pipe.pushConstants(cmd, &push, sizeof(push));
    pipe.dispatch(cmd, static_cast<uint32_t>((threads + local - 1) / local));
}
void WaterCoreGpu::beginStamp(VkCommandBuffer cmd, Volume& vol, int label) const {
    if (vol.tsCount < 0 || vol.tsSelected != label || vol.tsCount >= static_cast<int>(vol.tsLabel.size())) return;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, vol.tsPool, static_cast<uint32_t>(vol.tsCount));
    vol.tsLabel[static_cast<size_t>(vol.tsCount)] = label;
    vol.tsBegin[static_cast<size_t>(vol.tsCount++)] = 1;
}
void WaterCoreGpu::stamp(VkCommandBuffer cmd, Volume& vol, int label) const {
    if (vol.tsCount < 0 || vol.tsCount >= static_cast<int>(vol.tsLabel.size())) return;   // < 0: not armed this call
    if (vol.tsSelected > 0 && vol.tsSelected != label) return;
    // A bottom-of-pipe timestamp observes completion of the preceding commands; it is not
    // a data dependency. The solver's dispatch/copy paths already emit every required
    // memory barrier. Adding one here changes the workload and invalidates the profile.
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, vol.tsPool, static_cast<uint32_t>(vol.tsCount));
    vol.tsLabel[static_cast<size_t>(vol.tsCount)] = label;
    vol.tsBegin[static_cast<size_t>(vol.tsCount++)] = 0;
}

void WaterCoreGpu::dispatch(VkCommandBuffer cmd, Vulkan::ComputePipeline& pipe, const WcPush& push, size_t threads, uint32_t local) const {
    dispatchNoBarrier(cmd, pipe, push, threads, local);
    barrier(cmd);
}

void WaterCoreGpu::recordExtrapolate(VkCommandBuffer cmd, Volume& vol, WcPush push) {
    const Buffer* lat[3] = {&vol.u, &vol.v, &vol.w};
    const size_t n[3] = {liveLattice(vol, 0), liveLattice(vol, 1), liveLattice(vol, 2)};
    for (int L = 0; L < 3; ++L) {
        Vulkan::ComputePipeline& pipe = *vol.pipes[ExtrapU + L];
        auto run = [&](uint32_t set) {   // 26.11: the set picks the ping-pong direction (see createPipelines)
            pipe.bind(cmd, set); pipe.pushConstants(cmd, &push, sizeof(push));
            pipe.dispatch(cmd, static_cast<uint32_t>((n[L] + 63) / 64)); barrier(cmd);
        };
        push.mode = L; push.iparam = 0;   // 58.13: wc_extrap.comp's particle flag, always off
        run(0);                                                // masks: knownB, keep; valB = the lattice
        for (int layer = 0; layer < 3; ++layer) {              // B -> A, A -> B, B -> A
            push.mode = 3 + L; push.iparam = layer == 0 ? 100 : 0;
            run(layer == 1 ? 2u : 1u);
        }
        push.mode = 6 + L; push.iparam = 0;   // 58.13: wc_extrap.comp's particle flag, always off
        run(3);                                                // finish: A -> the lattice, in place
    }
    // extrapolation must not write into solid faces (three lattices, disjoint writes: one barrier)
    for (int L = 0; L < 3; ++L) { push.mode = 3 + L; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU + L], push, n[L]); }
    barrier(cmd);
}

// 50.7 MGPCG (docs/WaterCore.md 50.7): the coarse levels - each axis halved over WORLD-ALIGNED pairs (a level's origin is the level
// below's >> 1, floor) until a level holds no more than kMgCoarsest cells; dense over the box. Allocated once (the box never changes);
// Scal's partials follow the capacity. Bricked fill volumes only. Returns false (and says why) when the volume keeps the sweeps.
bool WaterCoreGpu::ensureMg(Volume& vol) {
    if (!vol.bricked) { vol.mgReason = "a dense volume"; return false; }
    const size_t partialsNeed = (vol.cells + 255) / 256 + 1;
    if (vol.mgReady && vol.mgPartials >= partialsNeed) return true;
    if (vol.mgLevels.empty()) {
        glm::ivec3 o = vol.spec.origin, d = vol.spec.dims;
        size_t off = 0;
        while (true) {
            const glm::ivec3 lo(o.x >> 1, o.y >> 1, o.z >> 1), hi((o.x + d.x - 1) >> 1, (o.y + d.y - 1) >> 1, (o.z + d.z - 1) >> 1);
            Volume::MgLevel l; l.origin = lo; l.dims = hi - lo + glm::ivec3(1); l.off = off;
            off += static_cast<size_t>(l.dims.x) * l.dims.y * l.dims.z;
            vol.mgLevels.push_back(l);
            if (static_cast<long>(l.dims.x) * l.dims.y * l.dims.z <= kMgCoarsest || vol.mgLevels.size() >= 16) break;
            o = l.origin; d = l.dims;
        }
        const size_t bytes = off * (16 + 4 + 4);
        if (bytes > kMgMaxBytes) {   // 50.7 amendment C: dense coarse levels scale with the box - a huge box keeps the sweeps (said, not silent)
            char why[160]; std::snprintf(why, sizeof why, "the coarse levels would take %.0f MB (cap %zu MB) - the box, not the water, sets it", bytes / 1048576.0, kMgMaxBytes >> 20);
            vol.mgReason = why; vol.mgLevels.clear(); return false;
        }
        std::string err;
        if (!createBuffer(vol.mgCoef, off * 16, false, &err) || !createBuffer(vol.mgX, off * 4, false, &err) || !createBuffer(vol.mgB, off * 4, false, &err)
            || !createBuffer(vol.mgInfo, (8 * (vol.mgLevels.size() + 1)) * 4, true, &err)) {
            for (Buffer* b : {&vol.mgCoef, &vol.mgX, &vol.mgB, &vol.mgInfo}) destroyBuffer(*b);
            vol.mgReason = "allocation: " + err; vol.mgLevels.clear(); return false;
        }
        auto* info = static_cast<int32_t*>(vol.mgInfo.mapped);
        std::memset(info, 0, vol.mgInfo.bytes);
        info[0] = static_cast<int32_t>(vol.mgLevels.size());
        info[1] = vol.spec.origin.x; info[2] = vol.spec.origin.y; info[3] = vol.spec.origin.z;
        for (size_t k = 0; k < vol.mgLevels.size(); ++k) {
            const Volume::MgLevel& l = vol.mgLevels[k];
            int32_t* e = info + 8 * (k + 1);
            e[0] = l.dims.x; e[1] = l.dims.y; e[2] = l.dims.z; e[3] = l.origin.x; e[4] = l.origin.y; e[5] = l.origin.z; e[6] = static_cast<int32_t>(l.off);
        }
    }
    if (vol.mgPartials < partialsNeed) {
        destroyBuffer(vol.mgScal);
        std::string err;
        if (!createBuffer(vol.mgScal, (16 + partialsNeed) * 4, false, &err)) { vol.mgReason = "allocation: " + err; return false; }
        vol.mgPartials = partialsNeed;
    }
    settle(vol);
    vkDeviceWaitIdle(m_device);   // the descriptors change: nothing in flight may use them
    bindPipelines(vol);
    vol.mgReady = true; vol.mgReason.clear();
    return true;
}

void WaterCoreGpu::recordMgBuild(VkCommandBuffer cmd, Volume& vol, WcPush push) {
    push.mode = 3;
    for (size_t k = 1; k <= vol.mgLevels.size(); ++k) {
        const Volume::MgLevel& l = vol.mgLevels[k - 1];
        push.iparam = static_cast<int32_t>(k);
        dispatch(cmd, *vol.pipes[Mg], push, static_cast<size_t>(l.dims.x) * l.dims.y * l.dims.z, 256);
    }
}

void WaterCoreGpu::recordMgPrecond(VkCommandBuffer cmd, Volume& vol, WcPush push) {
    const size_t cells = liveCells(vol);
    const int K = static_cast<int>(vol.mgLevels.size());
    auto lv = [&](int k) { const Volume::MgLevel& l = vol.mgLevels[static_cast<size_t>(k - 1)]; return static_cast<size_t>(l.dims.x) * l.dims.y * l.dims.z; };
    vkCmdFillBuffer(cmd, vol.valB.buf, 0, cells * 4, 0); barrier(cmd);   // z = 0
    push.mode = 1; push.iparam = 0; dispatch(cmd, *vol.pipes[Mg], push, cells, 256); push.iparam = 1; dispatch(cmd, *vol.pipes[Mg], push, cells, 256);
    push.mode = 12; dispatch(cmd, *vol.pipes[Mg], push, cells, 256);   // the fine residual into q (restrict sums it)
    push.mode = 5; push.iparam = 0; dispatch(cmd, *vol.pipes[Mg], push, lv(1), 256);
    for (int k = 1; k < K; ++k) {
        push.mode = 4; push.iparam = 2 * k; dispatch(cmd, *vol.pipes[Mg], push, lv(k), 256); push.iparam = 2 * k + 1; dispatch(cmd, *vol.pipes[Mg], push, lv(k), 256);
        push.mode = 5; push.iparam = k; dispatch(cmd, *vol.pipes[Mg], push, lv(k + 1), 256);
    }
    push.mode = 7; push.param0 = static_cast<float>(s_mgCoarsePairs); dispatch(cmd, *vol.pipes[Mg], push, 256, 256); push.param0 = 0.0f;
    for (int k = K - 1; k >= 1; --k) {
        push.mode = 6; push.iparam = k; dispatch(cmd, *vol.pipes[Mg], push, lv(k), 256);
        push.mode = 4; push.iparam = 2 * k + 1; dispatch(cmd, *vol.pipes[Mg], push, lv(k), 256); push.iparam = 2 * k; dispatch(cmd, *vol.pipes[Mg], push, lv(k), 256);
    }
    push.mode = 2; dispatch(cmd, *vol.pipes[Mg], push, cells, 256);
    push.mode = 1; push.iparam = 1; dispatch(cmd, *vol.pipes[Mg], push, cells, 256); push.iparam = 0; dispatch(cmd, *vol.pipes[Mg], push, cells, 256);
}

void WaterCoreGpu::recordMgDot(VkCommandBuffer cmd, Volume& vol, WcPush push, int which, int slot) {
    const size_t cells = liveCells(vol), groups = (cells + 255) / 256;
    push.mode = 8; push.iparam = which; dispatch(cmd, *vol.pipes[Mg], push, cells, 256);
    push.mode = 9; push.iparam = slot; push.param0 = static_cast<float>(groups); dispatch(cmd, *vol.pipes[Mg], push, 256, 256);
}

// CG on A p = rhs from p = 0 (classify zeroed p), z = M r by the V-cycle: s_mgIterations, fixed (no host sync). Scal: 0 s.q, 1 / 2 r.z.
void WaterCoreGpu::recordMgSolve(VkCommandBuffer cmd, Volume& vol, WcPush push) {
    const size_t cells = liveCells(vol);
    recordMgBuild(cmd, vol, push);
    copy(cmd, vol.rhs, vol.valA, cells * 4); barrier(cmd);   // r = rhs - A 0
    recordMgPrecond(cmd, vol, push);
    recordMgDot(cmd, vol, push, 1, 1);                          // r.z -> RZ(0)
    push.mode = 11; push.param0 = 1.0f; dispatch(cmd, *vol.pipes[Mg], push, cells, 256); push.param0 = 0.0f;   // s = z
    for (int it = 0; it < s_mgIterations; ++it) {
        push.mode = 0; dispatch(cmd, *vol.pipes[Mg], push, cells, 256);                                         // q = A s
        recordMgDot(cmd, vol, push, 0, 0);                                                                     // s.q
        push.mode = 10; push.param1 = static_cast<float>(it); dispatch(cmd, *vol.pipes[Mg], push, cells, 256);   // x += a s, r -= a q
        if (it + 1 == s_mgIterations) break;
        recordMgPrecond(cmd, vol, push);
        recordMgDot(cmd, vol, push, 1, 1 + ((it + 1) & 1));                                                    // r.z -> RZ(it + 1)
        push.mode = 11; push.param1 = static_cast<float>(it + 1); dispatch(cmd, *vol.pipes[Mg], push, cells, 256);   // s = z + b s
    }
}

// 50.7 test hooks: dense <-> the volume's storage (bricked), through staging
void WaterCoreGpu::scatterDenseForTest(Volume& vol, const std::vector<float>& dense, Buffer& to) {
    settle(vol);
    std::vector<float> st(vol.cells, 0.0f);
    const glm::ivec3 n = vol.spec.dims;
    for (int z = 0; z < n.z; ++z) for (int y = 0; y < n.y; ++y) for (int x = 0; x < n.x; ++x) {
        const long i = storageIndex(vol, x, y, z);
        if (i >= 0) st[static_cast<size_t>(i)] = dense[static_cast<size_t>(x) + static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z)];
    }
    std::memcpy(static_cast<char*>(vol.staging.mapped) + vol.offP, st.data(), vol.cells * 4);
    VkCommandBuffer cmd = beginCommands(); copy(cmd, vol.staging, to, vol.cells * 4, vol.offP, 0); submitAndWait(cmd);
}
void WaterCoreGpu::gatherDenseForTest(Volume& vol, const Buffer& from, std::vector<float>& dense) {
    settle(vol);
    VkCommandBuffer cmd = beginCommands(); copy(cmd, from, vol.staging, vol.cells * 4, 0, vol.offP); submitAndWait(cmd);
    const float* st = reinterpret_cast<const float*>(static_cast<const char*>(vol.staging.mapped) + vol.offP);
    const glm::ivec3 n = vol.spec.dims;
    dense.assign(static_cast<size_t>(n.x) * n.y * n.z, 0.0f);
    for (int z = 0; z < n.z; ++z) for (int y = 0; y < n.y; ++y) for (int x = 0; x < n.x; ++x) {
        const long i = storageIndex(vol, x, y, z);
        if (i >= 0) dense[static_cast<size_t>(x) + static_cast<size_t>(n.x) * (y + static_cast<size_t>(n.y) * z)] = st[static_cast<size_t>(i)];
    }
}
namespace {
WcPush mgTestPush(const WaterCoreGpu::Volume& vol) {
    WcPush p; p.nx = vol.spec.dims.x; p.ny = vol.spec.dims.y; p.nz = vol.spec.dims.z; p.h = vol.spec.h; return p;
}
}
bool WaterCoreGpu::mgSpmvForTest(Volume& vol, const std::vector<float>& sDense, std::vector<float>& qDense) {
    if (!ensureMg(vol)) return false;
    scatterDenseForTest(vol, sDense, vol.uOld);
    WcPush push = mgTestPush(vol); fillPushBricks(vol, push); push.setFrozenOn(0);
    VkCommandBuffer cmd = beginCommands(); push.mode = 0; dispatch(cmd, *vol.pipes[Mg], push, liveCells(vol), 256); submitAndWait(cmd);
    gatherDenseForTest(vol, vol.vOld, qDense);
    return true;
}
bool WaterCoreGpu::mgVcycleForTest(Volume& vol, const std::vector<float>& rDense, std::vector<float>& zDense) {
    if (!ensureMg(vol)) return false;
    scatterDenseForTest(vol, rDense, vol.valA);
    WcPush push = mgTestPush(vol); fillPushBricks(vol, push); push.setFrozenOn(0);
    VkCommandBuffer cmd = beginCommands(); recordMgBuild(cmd, vol, push); recordMgPrecond(cmd, vol, push); submitAndWait(cmd);
    gatherDenseForTest(vol, vol.valB, zDense);
    return true;
}
bool WaterCoreGpu::mgCoefForTest(Volume& vol, int level, std::vector<float>& coefDense4, glm::ivec3& dims, glm::ivec3& origin) {
    if (!ensureMg(vol) || level < 1 || level > static_cast<int>(vol.mgLevels.size())) return false;
    WcPush push = mgTestPush(vol); fillPushBricks(vol, push); push.setFrozenOn(0);
    VkCommandBuffer cmd = beginCommands(); recordMgBuild(cmd, vol, push); submitAndWait(cmd);
    const Volume::MgLevel& l = vol.mgLevels[static_cast<size_t>(level - 1)];
    dims = l.dims; origin = l.origin;
    const size_t cnt = static_cast<size_t>(l.dims.x) * l.dims.y * l.dims.z;
    Buffer tmp; std::string err;
    if (!createBuffer(tmp, cnt * 16, true, &err)) return false;
    cmd = beginCommands(); copy(cmd, vol.mgCoef, tmp, cnt * 16, l.off * 16, 0); submitAndWait(cmd);
    coefDense4.assign(static_cast<const float*>(tmp.mapped), static_cast<const float*>(tmp.mapped) + cnt * 4);
    destroyBuffer(tmp);
    return true;
}

void WaterCoreGpu::captureStagePoints(VkCommandBuffer cmd, Volume& vol, int stage) {
    if (!vol.stagePointRecording || !vol.stagePointCap.buf || stage < 0 || stage >= vol.stagePointSlots) return;
    const int ny = vol.spec.dims.y;
    const size_t np = vol.stagePointCells.size();
    const VkDeviceSize plane = static_cast<VkDeviceSize>(vol.stagePointSlots) * np * ny;
    auto capture = [&](const Buffer& from, int channel, glm::ivec3 delta) {
        std::vector<VkBufferCopy> regions;
        regions.reserve(np * static_cast<size_t>(ny));
        for (size_t p = 0; p < np; ++p) {
            const glm::ivec2 c = vol.stagePointCells[p];
            if (c.x < 0 || c.y < 0 || c.x >= vol.spec.dims.x || c.y >= vol.spec.dims.z) continue;
            for (int y = 0; y < ny; ++y) {
                const long src = storageIndex(vol, c.x + delta.x, y + delta.y, c.y + delta.z);
                if (src < 0) continue;
                VkBufferCopy q{};
                q.srcOffset = static_cast<VkDeviceSize>(src) * sizeof(float);
                q.dstOffset = (static_cast<VkDeviceSize>(channel) * plane + static_cast<VkDeviceSize>(stage) * np * ny
                               + static_cast<VkDeviceSize>(p) * ny + y) * sizeof(float);
                q.size = sizeof(float);
                regions.push_back(q);
            }
        }
        if (!regions.empty()) vkCmdCopyBuffer(cmd, from.buf, vol.stagePointCap.buf, static_cast<uint32_t>(regions.size()), regions.data());
    };
    barrier(cmd);
    capture(vol.f, 0, {0, 0, 0});
    capture(vol.u, 1, {0, 0, 0}); capture(vol.u, 2, {1, 0, 0});
    capture(vol.v, 3, {0, 0, 0}); capture(vol.v, 4, {0, 1, 0});
    capture(vol.w, 5, {0, 0, 0}); capture(vol.w, 6, {0, 0, 1});
    barrier(cmd);
}

void WaterCoreGpu::recordSubstep(VkCommandBuffer cmd, Volume& vol, WcPush push, const SolverParams& params, int sweeps, bool quietBefore) {
    const size_t n[3] = {liveLattice(vol, 0), liveLattice(vol, 1), liveLattice(vol, 2)};
    const size_t cells = liveCells(vol), cols = liveColumns(vol);
    auto enforceSolids = [&]() {
        WcPush face = push; face.iparam = vol.spec.origin.y;
        for (int L = 0; L < 3; ++L) { face.mode = 3 + L; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU + L], face, n[L]); }
        barrier(cmd);
    };
    auto cap = [&](int k) {
        if (vol.stageCap.buf) { barrier(cmd); copy(cmd, vol.f, vol.stageCap, cells * sizeof(float), 0, k * cells * sizeof(float)); barrier(cmd); }
        if (k >= 1 && k <= 6) captureStagePoints(cmd, vol, vol.stagePointBase + k - 1);
    };   // 26.10 test hook + targeted live measurement
    beginStamp(cmd, vol, TsSources);
    for (int i = 0; i < vol.sourceCount; ++i) { push.iparam = i; dispatch(cmd, *vol.pipes[Sources], push, 1, 1); }   // one source per dispatch: no shared-neighbour races
    cap(1);
    stamp(cmd, vol, TsSources);
    beginStamp(cmd, vol, TsTransport);
    enforceSolids();
    {   // transport (58.13: the FLIP branch removed; fills are the only transport)
        // transport: fills (6 checkerboard passes, each a hazard on f), then velocities from the old copies
        copy(cmd, vol.f, vol.fOrig, cells * sizeof(float));
        copy(cmd, vol.u, vol.uOld, n[0] * sizeof(float)); copy(cmd, vol.v, vol.vOld, n[1] * sizeof(float)); copy(cmd, vol.w, vol.wOld, n[2] * sizeof(float));
        barrier(cmd);
        if (EulerianTransport::s_allFacesAtOnce) {   // 26.5: the CPU's rule - all faces at once, gathered, the excess carried up
            push.mode = 3; dispatch(cmd, *vol.pipes[FillAdvect], push, cells);
            push.mode = 4; dispatch(cmd, *vol.pipes[FillAdvect], push, cells); cap(2);
            if (!(s_disableStagesForTest & 4)) { push.mode = 5; dispatch(cmd, *vol.pipes[FillAdvect], push, cols); } cap(3);
        } else
        for (int dir = 0; dir < 3; ++dir) for (int parity = 0; parity < 2; ++parity) {
            push.mode = dir; push.iparam = parity;
            dispatch(cmd, *vol.pipes[FillAdvect], push, n[dir]);
        }
        stamp(cmd, vol, TsTransport);
        beginStamp(cmd, vol, TsVelAdvect);
        for (int L = 0; L < 3; ++L) { push.mode = L; dispatchNoBarrier(cmd, *vol.pipes[VelAdvectU + L], push, n[L]); }   // read old, write new: disjoint
        barrier(cmd);
        stamp(cmd, vol, TsVelAdvect);
        beginStamp(cmd, vol, TsCompaction);
        if (vol.hasSolids) { push.mode = 3; dispatch(cmd, *vol.pipes[ColumnOps], push, cols); }   // 20.5 ledger: fresh / walled-in water up its column
        cap(4);
        enforceSolids();
        {   // compaction (fills only, 24.11): voids under liquid always - slowly (param1 m/s) in moving water, at free fall while
            // settling; under a thin film only while settling (param0 = 1)
            const float p0 = push.param0, p1 = push.param1;
            const int i0 = push.iparam;
            push.mode = 1; push.iparam = vol.spec.origin.y; push.param0 = quietBefore ? 1.0f : 0.0f; push.param1 = s_compactionSpeedOverrideForTest >= 0.0f ? s_compactionSpeedOverrideForTest : params.compactionSpeed;
            push.vcBand = s_compactionBandOverride >= 0.0f ? s_compactionBandOverride : params.compactionBand;   // 50.6c: the band rides vcBand (classify sets its own below)
            if (!(s_disableStagesForTest & 1)) dispatch(cmd, *vol.pipes[ColumnOps], push, cols);
            push.param0 = p0; push.param1 = p1; push.iparam = i0;
        }
        cap(5);
        stamp(cmd, vol, TsCompaction);
    }
    beginStamp(cmd, vol, TsForces);
    push.mode = 0; push.iparam = vol.spec.origin.y; dispatch(cmd, *vol.pipes[FaceOpsV], push, n[1]);         // gravity; a seeded floor is an activation-only wall
    push.mode = 1; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU], push, n[0]);                                // film slope x
    push.mode = 2; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsW], push, n[2]);                                // film slope z (disjoint lattices)
    barrier(cmd);
    push.mode = 0; if (!(s_disableStagesForTest & 2)) dispatch(cmd, *vol.pipes[ColumnOps], push, cols); else barrier(cmd);   // settle
    enforceSolids();
    // projection
    stamp(cmd, vol, TsForces);
    beginStamp(cmd, vol, TsClassify);
    push.mode = 0; push.param0 = 0.0f; push.param1 = params.volumeCorrectionTime; push.vcBand = params.volumeCorrectionBand;   // 26.21: the volume correction
    push.iparam = (s_pressureDeviation ? 1 : 0) | (s_airRisesEverywhereForTest ? 2 : 0);   // 50.6d: the sweeps solve the deviation from the guess (classify modes 0 / 2 / 4)
    if (vol.boundaryCount > 0 && !s_boundariesOffForTest) {   // 54.2: the open (level-only) columns held again before this solve (wc_boundary modes 3 / 4)
        WcPush bp = push; bp.iparam = vol.boundaryCount;
        for (int parity = 0; parity < 2; ++parity) { bp.mode = 3 + parity; dispatch(cmd, *vol.pipes[Boundary], bp, static_cast<size_t>(vol.boundaryCount)); }
    }
    dispatch(cmd, *vol.pipes[Classify], push, cells); push.param0 = 0.0f; push.param1 = 0.0f;
    if (vol.boundaryCount > 0 && !s_boundariesOffForTest) {   // 54.2: the boundary columns' liquid cells FIXED (an open edge: wc_boundary mode 2)
        WcPush bp = push; bp.mode = 2; bp.iparam = vol.boundaryCount;
        dispatch(cmd, *vol.pipes[Boundary], bp, static_cast<size_t>(vol.boundaryCount));
    }
    if (s_stillWaterGuess && !(s_disableStagesForTest & 16)) { push.mode = 2; dispatch(cmd, *vol.pipes[Classify], push, cols); }   // 26.9: the still-water first guess
    if (s_pressureDeviation) { push.mode = 4; dispatch(cmd, *vol.pipes[Classify], push, cells); }   // 50.6d: rhs -= A pg (the surface ghost too, guess or not)
    stamp(cmd, vol, TsClassify);
    beginStamp(cmd, vol, TsSweeps);
    // 54.2: a volume with boundary columns runs the RBGS sweeps - the only solver that knows a FIXED cell (liq 2; MG and the line
    // sweeps would solve it as an unknown and close the open edge)
    const bool mg = s_pressureSolver == 1 && vol.mgReady && vol.bricked && vol.boundaryCount == 0;   // 50.7: MGPCG (ensureMg ran before recording)
    if (mg) recordMgSolve(cmd, vol, push);
    else if (s_lineSweeps > 0 && vol.bricked && vol.spec.dims.y <= kLineMaxNy && vol.boundaryCount == 0) {   // 28: zebra line sweeps (one workgroup per brick column)
        for (int s = 0; s < s_lineSweeps; ++s) for (int colour = 0; colour < 2; ++colour) {
            push.mode = 0; push.iparam = colour; push.param1 = s_lineOmega; dispatch(cmd, *vol.pipes[RbgsLine], push, cols);
        }
    } else
    for (int s = 0; s < sweeps; ++s) for (int colour = 0; colour < 2; ++colour) {
        push.mode = 0; push.iparam = colour; push.param1 = m_omega; dispatch(cmd, *vol.pipes[Rbgs], push, cells);
    }
    if (push.tallY >= 0 && !mg)   // 27.22: the tall layer converged on its own after the band's sweeps (cheap: one cell a column); MGPCG solves it with the rest
        for (int s = 0; s < s_tallSweeps; ++s) for (int colour = 0; colour < 2; ++colour) {
            push.mode = 2; push.iparam = colour; push.param1 = m_omega; dispatch(cmd, *vol.pipes[Rbgs], push, cols);
        }
    stamp(cmd, vol, TsSweeps);
    beginStamp(cmd, vol, TsVelUpdate);
    push.mode = 1; dispatch(cmd, *vol.pipes[Rbgs], push, cells);                                            // residual
    for (int L = 0; L < 3; ++L) { push.mode = 6 + L; push.iparam = vol.spec.origin.y; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU + L], push, n[L]); }   // velocity update (disjoint; 66 L8 floor)
    barrier(cmd);
    if (s_pressureDeviation) { push.mode = 3; dispatch(cmd, *vol.pipes[Rbgs], push, cells); }   // 50.6d: p = pg + d for every later reader
    stamp(cmd, vol, TsVelUpdate);
    beginStamp(cmd, vol, TsExtrapolate);
    recordExtrapolate(cmd, vol, push);
    stamp(cmd, vol, TsExtrapolate);
    beginStamp(cmd, vol, TsSettle);
    if (vol.anySeedFloor) {   // extrapolation can refill a held v face; close it before reductions and the next transport
        push.mode = 4; push.iparam = vol.spec.origin.y; dispatch(cmd, *vol.pipes[FaceOpsV], push, n[1]);
    }
    push.mode = 0; if (!(s_disableStagesForTest & 2)) dispatch(cmd, *vol.pipes[ColumnOps], push, cols); else barrier(cmd);   // settle again
    // friction and rest damping (FaceOps mode 9): dense - iparam = the lattice's length; bricked - iparam = the lattice (26.6)
    if (params.bedManning > 0.0f) {   // 26.13: Manning at the bed replaces pond friction (WaterSolver::applyBedManning), u and w faces
        push.mode = 10; push.param0 = params.bedManning * params.bedManning;
        push.iparam = 0; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU], push, n[0]);
        push.iparam = 2; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsW], push, n[2]);
        barrier(cmd);
    } else if (params.pondFriction > 0.0f) {   // 24.7 pond friction: all motion, every substep (WaterSolver::applyPondFriction)
        push.mode = 9; push.param0 = std::max(0.0f, 1.0f - params.pondFriction * push.dt);
        for (int L = 0; L < 3; ++L) { push.iparam = vol.bricked ? L : static_cast<int32_t>(n[L]); dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU + L], push, n[L]); }
        barrier(cmd);
    }
    if (!vol.discCentres.empty() && s_disturbanceRadiusM > 0.0f && vol.sourceCount == 0 && params.bedManning <= 0.0f) {
        // 51 S1: the area threshold - waves fade within the radius of a disturbance (standing water only: a current is not a wave)
        push.mode = 13; push.param0 = std::min(1.0f, s_spongeRate * push.dt);
        for (int L = 0; L < 3; ++L) { push.iparam = L; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU + L], push, n[L]); }
        barrier(cmd);
    }
    if (vol.anySettle && vol.bricked) {   // 50.6f: the settling columns' faces at the rest rate (FaceOps mode 11)
        push.mode = 11; push.param0 = std::min(1.0f, params.restDamping * push.dt);
        for (int L = 0; L < 3; ++L) { push.iparam = L; dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU + L], push, n[L]); }
        barrier(cmd);
    }
    if (quietBefore) {
        const float k = std::max(0.0f, 1.0f - params.restDamping * push.dt);
        push.mode = 9; push.param0 = k;
        for (int L = 0; L < 3; ++L) { push.iparam = vol.bricked ? L : static_cast<int32_t>(n[L]); dispatchNoBarrier(cmd, *vol.pipes[FaceOpsU + L], push, n[L]); }
        barrier(cmd);
    }
    cap(6);
    stamp(cmd, vol, TsSettle);
}

void WaterCoreGpu::recordReductions(VkCommandBuffer cmd, Volume& vol, WcPush push) {
    auto fold = [&](size_t partials, int slot, int startMode) {
        int mode = startMode;
        while (true) {
            const size_t groups = (partials + 255) / 256;
            push.mode = mode; push.param0 = static_cast<float>(partials); push.param1 = groups == 1 ? 1.0f : 0.0f; push.iparam = slot;
            dispatch(cmd, *vol.pipes[Reduce], push, partials, 256);
            if (groups == 1) break;
            partials = groups; mode = mode == 2 ? 3 : 2;
        }
    };
    // 27.23 W1e: a frozen column is not stepped (no kernel writes its cells), so its units are the ones the kept map holds - the
    // CACHED call reduces the awake bricks only (slots [0, stepSlots) after the partition) and mode 6 reads the frozen units from
    // the map. Anything that writes frozen cells (upload, seed, a regrid, a pool grow, occupancy) sets unitsFullNext: every unit.
    const int fullSlots = vol.slotsUsed;
    const bool cached = s_unitCache && vol.bricked && vol.unitMap.buf && vol.unitMapValid && (!vol.unitsFullNext || s_unitCacheStaleForTest)
                        && vol.stepSlots > 0 && vol.stepSlots < fullSlots;
    const bool speedLane = s_unitCache && vol.bricked && vol.unitMap.buf;
    auto prefix = [&](bool on) { vol.slotsUsed = on ? vol.stepSlots : fullSlots; fillPushBricks(vol, push); push.setFrozenOn(0); };
    if (cached) prefix(true);
    const size_t cells = liveCells(vol);
    vol.lastReduceSlots = vol.slotsUsed; vol.lastReduceCached = cached; vol.lastSpeedLane = speedLane;
    push.mode = 0; dispatch(cmd, *vol.pipes[Reduce], push, cells, 256);
    if (cached) prefix(false);
    if (vol.bricked) {
        // 26.6: the per-half-brick partials into MAP order (absent bricks as zero), then the fold - the same tree whichever
        // bricks are stored, so the sums the rest and settle decisions read are the dense run's bit for bit
        // 26.17: per 128-cell unit, gathered into the world-aligned unit map - the same tree for every brick height
        const size_t units = static_cast<size_t>(vol.bn.x) * vol.nuy * static_cast<size_t>(vol.bn.z);
        push.mode = 6; push.param0 = static_cast<float>(vol.nuy); push.param1 = cached ? 1.0f : 0.0f;
        dispatch(cmd, *vol.pipes[Reduce], push, units, 256);
        push.param1 = 0.0f;
        if (vol.unitMap.buf) { vol.unitMapValid = true; if (!cached) vol.unitsFullNext = false; }
        vol.unitPending = false;
        if (s_unitCapture || vol.partialWake) {   // 26.31: the map before the fold overwrites its head (the partial wake reads it every call)
            if (vol.unitCap.buf && vol.unitCap.bytes < units * 16) destroyBuffer(vol.unitCap);
            if (!vol.unitCap.buf && !createBuffer(vol.unitCap, units * 16, true, nullptr)) vol.unitCap = Buffer{};
            if (vol.unitCap.buf) { copy(cmd, vol.part2, vol.unitCap, units * 16); barrier(cmd); vol.unitPending = true; }
        }
        fold(units, 0, 3);
    } else {
        fold(2 * ((cells + 255) / 256), 0, 2);   // 26.17: mode 0 writes a partial per 128-cell half
    }
    if (!speedLane)   // 27.23 W1e: with the speed lane the three maxima came with mode 0 (out[0].w)
        for (int L = 0; L < 3; ++L) {
            const size_t n = liveLattice(vol, L);
            push.mode = 1; push.iparam = L; dispatch(cmd, *vol.pipes[Reduce], push, n, 256);
            fold((n + 255) / 256, 1 + L, 2);
        }
    // the residual: of the cells the sweeps solved (a frozen cell's residual is its last awake call's - reported, never decided on)
    if (cached) prefix(true);
    push.mode = 4; dispatch(cmd, *vol.pipes[Reduce], push, liveCells(vol), 256); fold((liveCells(vol) + 255) / 256, 4, 2);
    if (cached) prefix(false);
    const size_t cols = std::max<size_t>(liveColumns(vol), 1);
    push.mode = 5; dispatch(cmd, *vol.pipes[Reduce], push, cols, 256); fold((cols + 255) / 256, 5, 2);
}

void WaterCoreGpu::updateOccupancy(Volume& vol, const WaterGrid& g, const std::vector<int>& cells) {
    vol.unitsFullNext = true;   // 27.23 W1e: this writes stored cells, frozen ones included - the next reduction computes every unit
    if (cells.empty() || vol.hostOcc.size() != vol.dCells) return;
    settle(vol);   // 26.16: the call in flight reads the occupancy we are about to write
    const glm::ivec3 n = vol.spec.dims;
    std::vector<size_t> bricks; std::vector<size_t> cols;
    for (int d : cells) {
        if (d < 0 || static_cast<size_t>(d) >= vol.dCells) continue;
        const int x = d % n.x, y = (d / n.x) % n.y, z = d / (n.x * n.y);
        vol.hostOcc[static_cast<size_t>(d)] = static_cast<uint32_t>(g.occ(x, y, z));
        cols.push_back(static_cast<size_t>(x) + static_cast<size_t>(n.x) * z);
        if (vol.bricked) {
            const glm::ivec3 b = (glm::ivec3(x, y, z) + vol.o) / vol.bs();
            bricks.push_back(static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z));
        }
    }
    std::sort(cols.begin(), cols.end()); cols.erase(std::unique(cols.begin(), cols.end()), cols.end());
    std::sort(bricks.begin(), bricks.end()); bricks.erase(std::unique(bricks.begin(), bricks.end()), bricks.end());
    std::vector<int> restoreFloorSlots;
    if (vol.seedFloor.mapped) {
        auto* floors = static_cast<float*>(vol.seedFloor.mapped);
        for (size_t c : cols) if (c < vol.dColumns && floors[c] != 0.0f) {
            const int x = static_cast<int>(c % static_cast<size_t>(n.x)), z = static_cast<int>(c / static_cast<size_t>(n.x));
            const int y = static_cast<int>(std::floor(floors[c] / vol.spec.h + 1e-5f)) - vol.spec.origin.y - 1;
            if (y >= 0 && y < n.y) {
                const long i = storageIndex(vol, x, y, z);
                if (i >= static_cast<long>(kFirstSlot * vol.bc)) restoreFloorSlots.push_back(static_cast<int>(i / static_cast<long>(vol.bc)));
            }
            floors[c] = 0.0f; --vol.seedFloorColumns;
        }
        vol.seedFloorColumns = std::max(0, vol.seedFloorColumns); vol.anySeedFloor = vol.seedFloorColumns > 0;
    }
    // the solid top of each touched column, as upload computes it (a dry column's record is rebuilt from it)
    if (vol.hostSolidTop.size() == vol.dColumns)
        for (size_t c : cols) {
            const int x = static_cast<int>(c % static_cast<size_t>(n.x)), z = static_cast<int>(c / static_cast<size_t>(n.x));
            float top = -1e30f;
            for (int y = n.y - 1; y >= 0; --y)
                if (g.occ(x, y, z) == Occ::Solid) { top = (static_cast<float>(g.spec().origin.y) + static_cast<float>(y) + 1.0f) * g.spec().h; break; }
            vol.hostSolidTop[c] = top;
        }
    vol.solidTopDirty = true;   // 29 S1
    auto* st = static_cast<char*>(vol.staging.mapped);
    VkCommandBuffer cmd = beginCommands();
    if (vol.bricked) {
        // 26.18: which bricks are all ground, re-read for the touched ones (out-of-box cells count as Solid, as upload's)
        if (vol.groundOn && vol.allSolid.size() == vol.mapCount && !s_patchStaleGroundForTest)
            for (size_t m : bricks) {
                const glm::ivec3 b(static_cast<int>(m % static_cast<size_t>(vol.bn.x)), static_cast<int>((m / static_cast<size_t>(vol.bn.x)) % static_cast<size_t>(vol.bn.y)),
                                   static_cast<int>(m / (static_cast<size_t>(vol.bn.x) * static_cast<size_t>(vol.bn.y))));
                char all = 1;
                for (int l = 0; l < static_cast<int>(vol.bc) && all; ++l) {
                    const glm::ivec3 c = b * vol.bs() + glm::ivec3(l & 7, l >> 6, (l >> 3) & 7) - vol.o;   // local = x + 8 z + 64 y (26.17)
                    if (c.x < 0 || c.y < 0 || c.z < 0 || c.x >= n.x || c.y >= n.y || c.z >= n.z) continue;
                    if (vol.hostOcc[static_cast<size_t>(c.x) + static_cast<size_t>(n.x) * (c.y + static_cast<size_t>(n.y) * c.z)] != static_cast<uint32_t>(Occ::Solid)) all = 0;
                }
                vol.allSolid[m] = all;
            }
        // the stored bricks among them: their occupancy, staged and copied (a ground or absent brick takes its occupancy from the
        // host copy when the next call's residency stores it)
        std::vector<int> slots = std::move(restoreFloorSlots);
        for (size_t m : bricks) if (vol.map[m] >= kFirstSlot) slots.push_back(vol.map[m]);
        recordOccupancyUploads(cmd, vol, std::move(slots));
    } else {
        // the dense layout (FLIP volumes): the whole occupancy buffer
        std::memcpy(st + vol.offOcc, vol.hostOcc.data(), vol.cells * 4);
        copy(cmd, vol.staging, vol.occ, vol.cells * 4, vol.offOcc);
    }
    submitAndWait(cmd);
    wakeAll(vol);   // the ground moved: the water must look again
}

void WaterCoreGpu::releaseSeedFloors(Volume& vol, const std::vector<int>& columns) {
    if (columns.empty() || !vol.seedFloor.mapped) return;
    settle(vol);
    auto* floors = static_cast<float*>(vol.seedFloor.mapped);
    std::vector<int> slots;
    bool released = false;
    for (int c : columns) if (c >= 0 && static_cast<size_t>(c) < vol.dColumns && floors[c] != 0.0f) {
        const int x = c % vol.spec.dims.x, z = c / vol.spec.dims.x;
        const int y = static_cast<int>(std::floor(floors[c] / vol.spec.h + 1e-5f)) - vol.spec.origin.y - 1;
        if (y >= 0 && y < vol.spec.dims.y) {
            const long i = storageIndex(vol, x, y, z);
            if (i >= static_cast<long>(kFirstSlot * vol.bc)) slots.push_back(static_cast<int>(i / static_cast<long>(vol.bc)));
        }
        floors[c] = 0.0f; --vol.seedFloorColumns; released = true;
    }
    vol.seedFloorColumns = std::max(0, vol.seedFloorColumns); vol.anySeedFloor = vol.seedFloorColumns > 0;
    if (!slots.empty()) {
        VkCommandBuffer cmd = beginCommands();
        recordOccupancyUploads(cmd, vol, std::move(slots));
        submitAndWait(cmd);
    }
    if (released) wakeAll(vol);   // a full occupancy refresh can open ground under still water; the new state must actually step
}

GpuStepStats WaterCoreGpu::step(Volume& vol, const SolverParams& params, float dt, int ticks, int sweeps) {
    auto hp = WaterHostProfile::Clock::now();   // 27.28
    settle(vol);   // 26.16: the call in flight is collected first (its record decides this call's residency, its speed the substeps)
    WaterHostProfile::lap("gpu.01 settle (collect the call before)", hp);
    if (vol.solidWakePending) { applySolidWake(vol); vol.solidWakePending = false; }   // 44.2: after the collect, as before the fold
    if (vol.growWant > 0) { const size_t want = vol.growWant; vol.growWant = 0; growPool(vol, want); }   // 27.23 W1d.1: before any recording
    if (s_pressureSolver == 1 && !ensureMg(vol)) vol.mgReady = false;   // 50.7: allocated and bound before any recording (else the sweeps)
    GpuStepStats st; st.ticks = ticks; st.sweeps = sweeps;
    m_dispatchCount = 0; m_barrierCount = 0;   // 28: this call's launches
    st.capacity = vol.bricked ? static_cast<int>(vol.capacity) - 1 : 0;
    st.brickHeight = vol.by;   // 26.17
    WaterHostProfile::lap("gpu.02 grow pool", hp);
    if (!vol.asleep && !vol.preparationHold) updatePartialWake(vol, params);   // 26.31: may freeze every column (asleep)
    WaterHostProfile::lap("gpu.03 partial wake (freeze test)", hp);
    st.awakeColumns = vol.awakeCols; st.frozenColumns = vol.frozenCols; st.movingColumns = vol.movingCols; st.settlingColumns = vol.settleCols;
    if (!vol.preparationHold && !vol.discCentres.empty()) {   // 51 S1: a centre expires when no stored, awake brick column lies within its radius
        const float rCells = std::max(s_disturbanceRadiusM, s_disturbanceBandM + 2.0f) / vol.spec.h + 6.0f;   // + half a brick's diagonal
        const size_t nc = static_cast<size_t>(vol.bn.x) * vol.bn.z;
        auto awakeNear = [&](const glm::vec2& c) {
            if (vol.asleep) return false;
            if (!vol.partialWake || vol.colFrozen.size() != nc) return true;   // no freeze test: the radius holds while the volume is awake
            for (const int packed : vol.colEntries) {
                const int bx = packed & 1023, bz = (packed >> 10) & 1023;
                const size_t ci = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
                if (ci >= nc || vol.colFrozen[ci]) continue;
                const glm::vec2 mid(bx * 8.0f + 4.0f - vol.o.x, bz * 8.0f + 4.0f - vol.o.z);
                if (glm::length(mid - c) <= rCells) return true;
            }
            return false;
        };
        const size_t before = vol.discCentres.size();
        vol.discCentres.erase(std::remove_if(vol.discCentres.begin(), vol.discCentres.end(), [&](const glm::vec2& c) { return !awakeNear(c); }), vol.discCentres.end());
        if (vol.discCentres.size() != before) { vol.discExpired += static_cast<int>(before - vol.discCentres.size()); vol.discDirty = true; }
    }
    if (vol.discDirty && vol.discBuf.mapped) {   // after this call's settle: no call in flight reads it
        auto* d = static_cast<float*>(vol.discBuf.mapped);
        const float rd = std::max(s_disturbanceRadiusM, s_disturbanceBandM + 2.0f), band = std::max(0.5f, s_disturbanceBandM);   // the clamp: the fade never starts at the centre
        d[0] = s_disturbanceRadiusM > 0.0f ? static_cast<float>(vol.discCentres.size()) : 0.0f; d[1] = rd / vol.spec.h; d[2] = band / vol.spec.h; d[3] = 0.0f;
        for (size_t i = 0; i < vol.discCentres.size(); ++i) { d[4 + 4 * i] = vol.discCentres[i].x; d[5 + 4 * i] = vol.discCentres[i].y; d[6 + 4 * i] = 0.0f; d[7 + 4 * i] = 0.0f; }
        vol.discDirty = false;
    }
    // 58.3: an asleep volume with host surface writes queued (a woken tile's seed, adopt's rows) still submits a call - no tick, no
    // water moved (the momentum stays queued, as an asleep volume left it), only the surface and its mesh rebuilt: the renderer draws
    // the device mesh, and without a call a woken tile was drawn by nobody - the record had let it go (the owner saw the squares)
    // Host surface writes do not advance water and therefore do not need a water
    // tick. Let an otherwise idle render frame carry preparation to the device;
    // the surface-only command below deliberately executes zero solver ticks.
    const bool surfaceOnly = (vol.asleep || vol.preparationHold) && (!vol.surfPending.empty() || !vol.surfRows.empty()) && !s_surfaceOnlyOffForTest;
    if (((vol.asleep || vol.preparationHold) && !surfaceOnly) || (ticks <= 0 && !surfaceOnly)) {
        flushSolidUpload(vol);   // 44.2: nothing recorded this call - the bodies' box goes up on its own, as before the fold
        st.asleep = vol.asleep || vol.preparationHold; st.quietTicks = vol.quietTicks;
        if (vol.bricked) { st.bricks = vol.storedCount; st.groundBricks = vol.groundCount; }
        return st;
    }
    if (surfaceOnly) { ticks = 0; ++vol.surfaceOnlyCalls; }   // 58.3: nothing steps (the tick loop below runs zero times)
    WcPush push; push.nx = vol.spec.dims.x; push.ny = vol.spec.dims.y; push.nz = vol.spec.dims.z;
    push.h = vol.spec.h; push.thr = params.liquidThreshold; push.gravity = params.gravity; push.filmHold = params.filmHoldDepth / vol.spec.h; push.thetaMin = static_cast<float>(params.thetaMin);
    push.setSurfaceGhost(WaterSolver::s_surfaceGhost);   // 26.9: one switch for both backends
    push.quietRise = EulerianTransport::s_quietRiseFraction * std::sqrt(2.0f * 9.81f * vol.spec.h);   // 26.9: the CPU's gate, the CPU's g
    // CFL from the last known max speed plus the gravity a few ticks can add. The margin is capped at
    // six ticks' worth: a 60-tick benchmark call otherwise carried +9.8 m/s and doubled its substeps
    // (2.39 ms at 1/3 m with 2 substeps, 2026-10-08). The fill move is bounded (min of donor, room)
    // and the velocity advection is semi-Lagrangian, so a late-call speed-up past the bound degrades
    // accuracy, not stability; realtime calls are one tick and exact.
    const double vmax = vol.lastMaxSpeed + params.gravity * dt * std::min(ticks, 6);
    const double limit = params.cflFraction * vol.spec.h;
    const int n = std::clamp(static_cast<int>(std::ceil(vmax * dt / limit)), 1, params.maxSubsteps);
    const float ds = dt / static_cast<float>(n);
    push.dt = ds;
    const auto t0 = std::chrono::steady_clock::now();
    // 58.3: a deferred seed's buffer IS this call's (its copies and their barrier first)
    VkCommandBuffer cmd = m_pendingCmd ? m_pendingCmd : beginCommands();
    m_pendingCmd = VK_NULL_HANDLE;
    const bool gpuSurf = s_gpuSurface && vol.bricked;   // 29 S1
    if (!gpuSurf) vol.meshValid = false;   // the switch off: turned on again, the field is built whole first
    if (gpuSurf) {   // 29 S1: the frame before may still be drawing the mesh this call rewrites (one queue: an execution dependency)
        vol.surfaceWriteSlot = vol.surfaceSlots.beginProduce(m_completedGraphicsSerial);
        if (vol.surfaceWriteSlot >= 0) bindSurfaceOutput(vol);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
    }
    if (vol.solidUpPending) { recordSolidUpload(cmd, vol); barrier(cmd); }   // 44.2 step 1(a): the bodies' box, first in the call
    if (!vol.newlyFrozen.empty()) {   // §50.6b: a column that froze is at rest - its stored velocities zeroed, before anything reads them
        bool any = false;
        for (const int c : vol.newlyFrozen) {
            const int bx = c % vol.bn.x, bz = c / vol.bn.x;
            for (int by = 0; by < vol.bn.y; ++by) {
                const int slot = vol.map[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (by + static_cast<size_t>(vol.bn.y) * bz)];
                if (slot < kFirstSlot) continue;
                const VkDeviceSize first = static_cast<VkDeviceSize>(slot) * vol.bc, count = vol.bc;
                for (Buffer* b : {&vol.u, &vol.v, &vol.w, &vol.uOld, &vol.vOld, &vol.wOld}) vkCmdFillBuffer(cmd, b->buf, first * 4, count * 4, 0);
                any = true;
            }
        }
        vol.newlyFrozen.clear();
        if (any) { barrier(cmd); vol.unitsFullNext = true; }   // the frozen cells' kinetic energy changed: the cached unit sums are stale
    }
    WaterHostProfile::lap("gpu.03b the bodies' box (44.2)", hp);   // its own lap: it read as residency before (44.5)
    vol.tsCount = -1;   // 26.11 test hook: armed only for single-tick, single-substep calls
    if (!vol.callTs) { VkQueryPoolCreateInfo qi{}; qi.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = 2;
                       if (vkCreateQueryPool(m_device, &qi, nullptr, &vol.callTs) != VK_SUCCESS) vol.callTs = VK_NULL_HANDLE; }
    if (vol.callTs) { vkCmdResetQueryPool(cmd, vol.callTs, 0, 2); vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, vol.callTs, 0); }
    if ((s_kernelTiming && ticks == 1 && n == 1) || s_callLog) {   // D9: ordinary calls sample one rotating stage; catch-up calls need the whole timeline
        if (!vol.tsPool) { VkQueryPoolCreateInfo qi{}; qi.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = static_cast<uint32_t>(vol.tsLabel.size());
                           if (vkCreateQueryPool(m_device, &qi, nullptr, &vol.tsPool) != VK_SUCCESS) vol.tsPool = VK_NULL_HANDLE; }
        if (vol.tsPool) {
            vkCmdResetQueryPool(cmd, vol.tsPool, 0, static_cast<uint32_t>(vol.tsLabel.size()));
            vol.tsCount = 0;
            // A rotating sample reconstructs recurring one-tick work without filling the
            // command stream with timestamps.  It cannot explain a rare multi-tick impact
            // hitch because no equivalent calls may ever sample the other stages.  Record
            // every existing stage boundary on those catch-up calls; timestamp commands
            // add no memory dependency and the normal dispatch/barrier counts stay exact.
            if (s_callLog && ticks > 1) vol.tsSelected = TsStart;
            else {
                vol.tsSelected = s_callLog ? s_callLogNextStage++ : TsStart;
                if (s_callLogNextStage >= TsLabelCount) s_callLogNextStage = 1;
            }
            if (vol.tsSelected == 0) stamp(cmd, vol, TsStart);
        }
    }
    beginStamp(cmd, vol, TsResidency);
    // 27.22: COLLAPSE - the heights to the device, the water under the tall layer gathered into it, while its bricks are still
    // stored; the residency below then reads them as ground (tallActive)
    if (vol.tallPending == 1 && vol.bricked) {
        auto* hs = reinterpret_cast<int32_t*>(static_cast<char*>(vol.staging.mapped) + vol.offBricks) + vol.tallOff;
        for (size_t c = 0; c < vol.dColumns; ++c) hs[c] = packedTallHeight(vol, c);
        copy(cmd, vol.staging, vol.bricks, vol.dColumns * 4, vol.offBricks + vol.tallOff * 4, vol.tallOff * 4);
        barrier(cmd);
        WcPush tp = push; fillPushBricks(vol, tp); tp.tallY = vol.tallY; tp.tallOff = static_cast<int32_t>(vol.tallOff); tp.mode = 0; tp.setFrozenOn(0);
        vol.unitsFullNext = true;   // 27.23 W1e: the regrid writes every column, frozen ones too
        dispatch(cmd, *vol.pipes[Tall], tp, liveColumns(vol));
        vol.tallActive = true; vol.tallPending = 0; ++vol.tallRegrids;
    }
    if (!surfaceOnly && vol.bricked && vol.sparse) {
        // 26.6 RESIDENCY - a pure function of the water: the bricks holding water and those within `reach` cells of it, reach =
        // the extrapolation's three layers + one (a face beside an absent cell) + the farthest this call can move water
        // (vmax over every tick of the call, + 1). Needs > one ring (8 cells) only for fast water.
        const int travel = static_cast<int>(std::ceil(vmax * dt * ticks / vol.spec.h)) + 1;
        const int reach = kReachLiquid + travel;                 // the larger of the two (liquid); films get kReachFilm + travel
        vol.lastTravelForTest = travel;
        const int rings = std::max(1, (reach + vol.by - 2) / vol.by);   // reported only: the rings up/down (markNeed walks each axis to the reach)
        std::vector<char> need(vol.mapCount, 0);
        vol.liquidAtStartForTest.clear();
        if (vol.recordValid) for (size_t s = 1; s < static_cast<size_t>(vol.slotsUsed); ++s)   // 26.23 diagnostic
            if (vol.slotBrick[s] >= 0 && (vol.hostInfo[2 * s + 1] & 1)) vol.liquidAtStartForTest.push_back(vol.slotBrick[s]);
        if (vol.recordValid && !vol.freezeForTest) {
            const int32_t* info = vol.hostInfo.data();
            const size_t ncol = static_cast<size_t>(vol.bn.x) * vol.bn.z;
            // 29 S3: round the awake water only - `active` columns are recomputed, the marks come from the slots in `src` (active dilated
            // by the rings a mark reaches); every other entry keeps its state (a frozen column's water does not move)
            const bool restrict = s_residencyAwakeOnly && vol.partialWake && vol.anyFrozen && vol.colFrozen.size() == ncol;
            std::vector<char> active, src;
            if (restrict) {
                const int R = (reach + kB - 1) / kB;
                auto dilate = [&](const std::vector<char>& in, int r) {
                    if (r <= 0) return in;
                    std::vector<char> rowOut(ncol, 0), out(ncol, 0);
                    for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {   // separable: x, then z
                        bool any = false;
                        for (int k = std::max(0, bx - r); k <= std::min(vol.bn.x - 1, bx + r) && !any; ++k) any = in[static_cast<size_t>(k) + static_cast<size_t>(vol.bn.x) * bz] != 0;
                        rowOut[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz] = any;
                    }
                    for (int bz = 0; bz < vol.bn.z; ++bz) for (int bx = 0; bx < vol.bn.x; ++bx) {
                        bool any = false;
                        for (int k = std::max(0, bz - r); k <= std::min(vol.bn.z - 1, bz + r) && !any; ++k) any = rowOut[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * k] != 0;
                        out[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz] = any;
                    }
                    return out;
                };
                std::vector<char> awake(ncol, 0);
                for (size_t c = 0; c < ncol; ++c) awake[c] = (vol.colFrozen[c] || s_residencyCopyAllForTest) ? 0 : 1;
                active = dilate(awake, R);
                src = dilate(active, R);
                ++s_residencyRestrictedCallsForTest;
            }
            auto marks = [&](std::vector<char>& nd, bool onlySrc) {
                for (size_t s = 1; s < static_cast<size_t>(vol.slotsUsed); ++s) {
                    const int packed = vol.slotBrick[s];
                    if (packed < 0 || !(info[2 * s] & 1)) continue;   // record 0: any water
                    const glm::ivec3 b(packed & 1023, (packed >> 10) & 1023, (packed >> 20) & 1023);
                    if (onlySrc && !src[static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * b.z]) continue;
                    nd[static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z)] = 2;
                    for (int r = 0; r < 2; ++r) {
                        const int rec = info[2 * s + r];
                        if (!(rec & 1)) continue;
                        int dist[6]; for (int k = 0; k < 6; ++k) dist[k] = (rec >> (1 + 3 * k)) & 7;
                        markNeed(vol, nd, b, dist, (r == 0 ? kReachFilm : kReachLiquid) + travel);
                    }
                }
            };
            marks(need, restrict);
            if (restrict) {
                const size_t sx = static_cast<size_t>(vol.bn.x), sxy = sx * static_cast<size_t>(vol.bn.y);
                for (size_t m = 0; m < vol.mapCount; ++m)
                    if (!active[(m % sx) + sx * (m / sxy)] && need[m] == 0)
                        need[m] = vol.map[m] >= kFirstSlot ? 2 : (vol.map[m] == kGround ? 1 : 0);
                if (s_residencyCheckForTest) {   // TEST ONLY: the full residency, outcome by outcome
                    std::vector<char> full(vol.mapCount, 0);
                    marks(full, false);
                    const bool ground = vol.groundOn && vol.allSolid.size() == vol.mapCount;
                    auto outcome = [&](size_t m, char nv) { return nv == 0 ? 0 : ((ground && nv == 1 && vol.allSolid[m]) ? 1 : 2); };
                    for (size_t m = 0; m < vol.mapCount; ++m) {
                        const size_t c = (m % sx) + sx * (m / sxy);
                        if (vol.colRecorded.size() == ncol && vol.colRecorded[c]) continue;   // applyResidency's own rule there
                        if (vol.tallActive && vol.tallPending != 2 && vol.tallY >= 0 && static_cast<int>((m / sx) % static_cast<size_t>(vol.bn.y)) < (vol.tallY + vol.o.y) / vol.by) continue;   // under the tall layer: its rule
                        if (outcome(m, need[m]) != outcome(m, full[m])) {
                            if (s_residencyFirstMismatchCallForTest < 0) {
                                s_residencyFirstMismatchCallForTest = s_residencyCallsCheckedForTest;
                                s_residencyFirstMismatchMapForTest = static_cast<int>(m);
                                s_residencyFirstMismatchNeedForTest = outcome(m, need[m]);
                                s_residencyFirstMismatchFullForTest = outcome(m, full[m]);
                                s_residencyFirstMismatchActiveForTest = active[c] != 0;
                                s_residencyFirstMismatchFrozenForTest = vol.colFrozen[c] != 0;
                                s_residencyFirstMismatchBxForTest = static_cast<int>(m % sx);
                                s_residencyFirstMismatchByForTest = static_cast<int>((m / sx) % static_cast<size_t>(vol.bn.y));
                                s_residencyFirstMismatchBzForTest = static_cast<int>(m / sxy);
                                for (size_t q = 1; q < static_cast<size_t>(vol.slotsUsed); ++q) {
                                    const int sourcePacked = vol.slotBrick[q];
                                    if (sourcePacked < 0 || !(info[2 * q] & 1)) continue;
                                    const glm::ivec3 source(sourcePacked & 1023, (sourcePacked >> 10) & 1023, (sourcePacked >> 20) & 1023);
                                    std::vector<char> probe(vol.mapCount, 0);
                                    probe[static_cast<size_t>(source.x) + sx * (source.y + static_cast<size_t>(vol.bn.y) * source.z)] = 2;
                                    for (int rr = 0; rr < 2; ++rr) {
                                        const int rec = info[2 * q + rr];
                                        if (!(rec & 1)) continue;
                                        int dist[6]; for (int k = 0; k < 6; ++k) dist[k] = (rec >> (1 + 3 * k)) & 7;
                                        markNeed(vol, probe, source, dist, (rr == 0 ? kReachFilm : kReachLiquid) + travel);
                                    }
                                    if (outcome(m, probe[m]) != outcome(m, full[m])) continue;
                                    const size_t sourceCol = static_cast<size_t>(source.x) + sx * source.z;
                                    s_residencyFirstMismatchSourceBxForTest = source.x;
                                    s_residencyFirstMismatchSourceByForTest = source.y;
                                    s_residencyFirstMismatchSourceBzForTest = source.z;
                                    s_residencyFirstMismatchSourceActiveForTest = active[sourceCol] != 0;
                                    s_residencyFirstMismatchSourceFrozenForTest = vol.colFrozen[sourceCol] != 0;
                                    s_residencyFirstMismatchSourceRecord0ForTest = info[2 * q];
                                    s_residencyFirstMismatchSourceRecord1ForTest = info[2 * q + 1];
                                    break;
                                }
                            }
                            ++s_residencyMismatchForTest;
                        }
                    }
                    ++s_residencyCallsCheckedForTest;
                }
            }
        } else {
            for (size_t m = 0; m < vol.mapCount; ++m) need[m] = vol.map[m] != 0 ? 1 : 0;   // the upload's residency stands for its first call (nothing is freed: all stored bricks stay)
        }
        for (const std::vector<int>* list : {&vol.sourceCells, &vol.boundaryCells}) for (int c : *list) {   // a pump's cell is water from the start of the call (marked from the cell, never a grid scan); 54.2: a boundary's too
            if (c < 0 || static_cast<size_t>(c) >= vol.dCells) continue;
            const int nx = vol.spec.dims.x, ny = vol.spec.dims.y;
            glm::ivec3 b; int dist[6];
            cellToRecord(vol.o, vol.bs(), c % nx, (c / nx) % ny, c / (nx * ny), b, dist);
            need[static_cast<size_t>(b.x) + static_cast<size_t>(vol.bn.x) * (b.y + static_cast<size_t>(vol.bn.y) * b.z)] = 2;
            markNeed(vol, need, b, dist, reach);
        }
        WaterHostProfile::lap("gpu.04 residency: which bricks", hp);
        const std::vector<int> fresh = applyResidency(vol, need);
        vol.lastRings = rings;
        if (!fresh.empty()) { scatterSlots(vol, fresh, nullptr); recordSlotUploads(cmd, vol, fresh, true); }
        WaterHostProfile::lap("gpu.05 residency: apply", hp);
        barrier(cmd);
        vol.lastCompacted = compactSlots(cmd, vol);
        if (vol.lastCompacted > 0) barrier(cmd);
        WaterHostProfile::lap("gpu.06 compact", hp);
        vol.lastPartitionMoves = partitionSlots(cmd, vol);   // 26.31 step 2: the awake bricks first (after residency + compaction)
        WaterHostProfile::lap("gpu.07a partition", hp);   // 58.10 measurement: gpu.07 split
        if (vol.tablesDirty) {   // the steady state (nothing allocated, freed or moved) uploads nothing
            writeTablesToStaging(vol);
            copy(cmd, vol.staging, vol.bricks, vol.counterOff * 4, vol.offBricks);
            vol.tablesDirty = false;
        }
        WaterHostProfile::lap("gpu.07b tables", hp);
        if (vol.settleDirty && vol.colSettle.size() == vol.colCap) {   // 50.6f: the settle flags (one int per brick column)
            const size_t so = vol.tallOff + vol.dColumns;
            auto* hs = reinterpret_cast<int32_t*>(static_cast<char*>(vol.staging.mapped) + vol.offBricks) + so;
            for (size_t c = 0; c < vol.colCap; ++c) hs[c] = vol.colSettle[c];
            copy(cmd, vol.staging, vol.bricks, vol.colCap * 4, vol.offBricks + so * 4, so * 4);
            vol.settleDirty = false;
        }
        WaterHostProfile::lap("gpu.07 partition + tables", hp);
    } else if (vol.bricked) {
        vol.lastAllocated = 0; vol.lastFreed = 0; vol.lastHeld = 0; vol.lastRings = 0; vol.lastCompacted = 0;
    }
    // 27.22: EXPAND - the bricks under the floor are stored again (the residency above, tallPending 2); the tall cells spread into them
    if (vol.tallPending == 2 && vol.bricked) {
        WcPush tp = push; fillPushBricks(vol, tp); tp.tallY = vol.tallY; tp.tallOff = static_cast<int32_t>(vol.tallOff); tp.mode = 1; tp.setFrozenOn(0);
        vol.unitsFullNext = true;   // 27.23 W1e
        barrier(cmd);
        dispatch(cmd, *vol.pipes[Tall], tp, liveColumns(vol));
        vkCmdFillBuffer(cmd, vol.bricks.buf, vol.tallOff * 4, vol.dColumns * 4, 0);
        barrier(cmd);
        vol.tallActive = false; vol.tallPending = 0; vol.tallY = -1; vol.tallH.clear(); vol.tallColumns = 0; ++vol.tallRegrids;
    }
    stamp(cmd, vol, TsResidency);
    const auto tResidency = std::chrono::steady_clock::now();
    // 26.31 step 2: the step covers the awake bricks only (slots [0, stepSlots), the awake column entries) - restored before the
    // record, the reductions and the surface, which cover every stored brick
    const int fullSlots = vol.slotsUsed, fullCols = vol.colCount;
    const bool levelExchangeApplied = vol.levelExchangePending && !surfaceOnly;
    if (levelExchangeApplied) {
        WcPush lp = push; fillPushBricks(vol, lp); lp.mode = 6; lp.setFrozenOn(0);
        dispatch(cmd, *vol.pipes[ColumnOps], lp, liveColumns(vol));
        vol.levelExchangePending = false;
        vol.unitsFullNext = true;       // frozen cells changed: do not reuse their cached unit sums
        vol.meshFullNext = true;        // surfPending patches moved frozen columns; rebuild normals around those writes
    }
    if (vol.stepSlots > 0) {
        // the frozen bricks' liq to 0 (they lie in [stepSlots, slotsUsed) after the partition): the sweeps read no pressure from them
        if (fullSlots > vol.stepSlots) vkCmdFillBuffer(cmd, vol.liq.buf, static_cast<VkDeviceSize>(vol.stepSlots) * vol.bc * 4, static_cast<VkDeviceSize>(fullSlots - vol.stepSlots) * vol.bc * 4, 0);
        vol.slotsUsed = vol.stepSlots; vol.colCount = vol.stepCols;
    }
    st.stepSlots = vol.stepSlots; st.partitionMoves = vol.lastPartitionMoves;
    fillPushBricks(vol, push);
    std::vector<float> stageMomentum;
    if (!vol.pendingMomentum.empty() && !surfaceOnly) {   // 58.3: a surface-only call leaves it queued, as the asleep return did
        // 26.26: the debris exchange - before the first substep (where the CPU path's change landed), one workgroup per record, in
        // order (each dispatch ends with a barrier: deterministic). The call before has settled, so the host buffer is free.
        const size_t n = vol.pendingMomentum.size() / 8;
        if (s_stagePointCapture && !s_stagePointWorld.empty()) stageMomentum = vol.pendingMomentum;
        std::memcpy(vol.momentum.mapped, vol.pendingMomentum.data(), vol.pendingMomentum.size() * sizeof(float));
        barrier(cmd);
        for (size_t i = 0; i < n; ++i) { push.iparam = static_cast<int32_t>(i); dispatch(cmd, *vol.pipes[Momentum], push, 64); }
        push.iparam = 0;
        st.momentumRecords = static_cast<int>(n); vol.momentumApplied += static_cast<long>(n);
        vol.pendingMomentum.clear();
    }
    if (vol.bricked) vkCmdFillBuffer(cmd, vol.bricks.buf, vol.counterOff * 4, kCounters * 4, 0);   // this call's counters
    vkCmdFillBuffer(cmd, vol.dropped.buf, 0, vol.dropped.bytes, 0);
    vkCmdFillBuffer(cmd, vol.births.buf, 0, vol.births.bytes, 0);   // 21: this call's birth records
    vkCmdFillBuffer(cmd, vol.lists.buf, 0, vol.lists.bytes, 0);     // 26.11: the packed lists start empty
    const size_t cols = liveColumns(vol);
    barrier(cmd);
    if (vol.solidRatesPending) {   // 20 (M1): q and the ledger marks from the device's own fill, once per upload
        push.mode = 1; push.param0 = vol.solidFrame; dispatch(cmd, *vol.pipes[Classify], push, liveCells(vol)); push.mode = 0; push.param0 = 0.0f;
        vol.solidRatesPending = false;
    }
    const bool capture = s_stageCapture && ticks == 1 && n == 1;   // 26.10 test hook
    bool stagePoints = s_stagePointCapture && ticks > 0 && n > 0 && !surfaceOnly && !s_stagePointWorld.empty();
    WaterHostProfile::lap("gpu.08a momentum + fills", hp);   // 58.3: gpu.08 split (6.1 ms live in a patch's first calls)
    const double swellT0 = vol.swellTime;   // 55.4: this call's ticks run at swellT0 + t dt; the clock then runs on
    vol.swellTime = swellT0 + static_cast<double>(ticks) * dt;
    if (capture && !vol.stageCap.buf && !createBuffer(vol.stageCap, kStages * vol.cells * sizeof(float), true, nullptr)) vol.stageCap = Buffer{};
    if (stagePoints) {
        vol.stagePointCells.clear(); vol.stagePointCells.reserve(s_stagePointWorld.size());
        bool anyPointInside = false;
        for (const glm::vec2& p : s_stagePointWorld)
        {
            const glm::ivec2 c(static_cast<int>(std::floor(p.x / vol.spec.h)) - vol.spec.origin.x,
                               static_cast<int>(std::floor(p.y / vol.spec.h)) - vol.spec.origin.z);
            vol.stagePointCells.push_back(c);
            anyPointInside = anyPointInside || (c.x >= 0 && c.y >= 0 && c.x < vol.spec.dims.x && c.y < vol.spec.dims.z);
        }
        stagePoints = anyPointInside;
        vol.stagePointSlots = ticks * (3 + 6 * n);
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(Volume::kStagePointChannels) * vol.stagePointSlots
                                   * vol.stagePointCells.size() * vol.spec.dims.y * sizeof(float);
        if (stagePoints && (!vol.stagePointCap.buf || vol.stagePointCap.bytes < bytes)) {
            destroyBuffer(vol.stagePointCap);
            if (!createBuffer(vol.stagePointCap, bytes, true, nullptr)) stagePoints = false;
        }
        if (stagePoints) { vkCmdFillBuffer(cmd, vol.stagePointCap.buf, 0, bytes, 0); barrier(cmd); }
    }
    vol.stagePointRecording = stagePoints;
    Buffer capBuf; if (!capture) std::swap(capBuf, vol.stageCap);   // the substep captures only when the buffer is there
    auto capAt = [&](int k) { if (vol.stageCap.buf) { barrier(cmd); copy(cmd, vol.f, vol.stageCap, liveCells(vol) * sizeof(float), 0, k * liveCells(vol) * sizeof(float)); barrier(cmd); } };
    int stagePointSlot = 0;
    for (int t = 0; t < ticks; ++t) {
        if (vol.boundaryCount > 0 && !s_boundariesOffForTest) {   // 54.2: the prescribed columns, before anything moves (WaterSolver::step)
            WcPush bp = push; bp.iparam = vol.boundaryCount;
            bp.param0 = static_cast<float>(swellT0 + static_cast<double>(t) * dt);   // 55.4: the swell columns' clock, tick t of the call
            for (int parity = 0; parity < 2; ++parity) { bp.mode = parity; dispatch(cmd, *vol.pipes[Boundary], bp, static_cast<size_t>(vol.boundaryCount)); }
        }
        copy(cmd, vol.f, vol.fPrev, liveCells(vol) * sizeof(float));
        barrier(cmd);
        capAt(0);
        captureStagePoints(cmd, vol, stagePointSlot++);
        for (int s = 0; s < n; ++s) {
            vol.stagePointBase = stagePointSlot;
            recordSubstep(cmd, vol, push, params, sweeps, vol.quietBefore);
            stagePointSlot += 6;
        }
        beginStamp(cmd, vol, TsSweepBirths);
        if (!(s_disableStagesForTest & 8)) { push.mode = 2; push.param0 = 1e-6f; dispatch(cmd, *vol.pipes[ColumnOps], push, cols); push.param0 = 0.0f; }   // sweep (fills only)
        capAt(7);
        captureStagePoints(cmd, vol, stagePointSlot++);
        if (vol.dropletsOn) {   // 21: droplet births, once per tick; 51.11: then each scrap's water back down its own column (cosmetic droplets)
            push.mode = 4; push.param0 = dt; dispatch(cmd, *vol.pipes[ColumnOps], push, cols); push.param0 = 0.0f;
            push.mode = 5; dispatch(cmd, *vol.pipes[ColumnOps], push, cols); push.mode = 0;
        }
        capAt(8);
        captureStagePoints(cmd, vol, stagePointSlot++);
        stamp(cmd, vol, TsSweepBirths);
    }
    if (vol.boundaryCount > 0 && vol.swellBoundaries && !s_boundariesOffForTest && !s_swellEndPinOffForTest && !surfaceOnly) {
        // 55.5 (W6.2b): the swell columns' level pinned at the call's END time (level only): the surface drawn from this state is the
        // swell the sea beside the band is drawn with (a tick's inflow had raised the ring a mean 5 cm over it)
        WcPush bp = push; bp.iparam = vol.boundaryCount;
        bp.param0 = static_cast<float>(swellT0 + static_cast<double>(ticks) * dt);
        for (int parity = 0; parity < 2; ++parity) { bp.mode = 5 + parity; dispatch(cmd, *vol.pipes[Boundary], bp, static_cast<size_t>(vol.boundaryCount)); }
        barrier(cmd);
    }
    if (!capture) std::swap(capBuf, vol.stageCap);   // the capture buffer is back in place (only the recording needed it hidden)
    WaterHostProfile::lap("gpu.08b the substeps", hp);
    vol.slotsUsed = fullSlots; vol.colCount = fullCols;   // 26.31 step 2: every stored brick from here
    fillPushBricks(vol, push);
    push.setFrozenOn(0);   // 26.31: the record, the reductions and the surface cover every stored brick (a frozen column is still drawn and weighed)
    const size_t colsAll = liveColumns(vol);
    beginStamp(cmd, vol, TsBrickRecord);
    if (!surfaceOnly && vol.bricked) {   // 26.6: the water record residency reads next call, and the absent brick's check
        dispatch(cmd, *vol.pipes[Bricks], push, static_cast<size_t>(vol.slotsUsed) * 64, 64);
        copy(cmd, vol.bricks, vol.staging, (vol.infoOff + 2 * static_cast<size_t>(vol.slotsUsed) - vol.counterOff) * 4, vol.counterOff * 4, vol.offBricks + vol.counterOff * 4);
    }
    stamp(cmd, vol, TsBrickRecord);
    beginStamp(cmd, vol, TsReduce);
    if (!surfaceOnly) recordReductions(cmd, vol, push);
    else vkCmdFillBuffer(cmd, vol.out.buf, 0, kOutSlots * 16, 0);
    copy(cmd, vol.out, vol.staging, kOutSlots * 16, 0, vol.offOut);
    stamp(cmd, vol, TsReduce);
    beginStamp(cmd, vol, TsSurfaceKernel);
    const int surfaceKernelDispatchBegin = static_cast<int>(m_dispatchCount);
    WaterHostProfile::lap("gpu.08c record + reductions", hp);
    // Phase F: the surface field rides the same submission (one float per sub-column of top/bottom/
    // solid - never the grid), so the renderer sees every step's surface
    push.param0 = WaterGrid::kSurfaceMinDepth / vol.spec.h; push.iparam = vol.spec.origin.y;
    push.param1 = static_cast<float>(vol.columns);   // 26.11: where the multi-run records start in surf (x 8 floats)
    // 26.33: with frozen columns the surface covers the awake column entries only (they lie first after the partition); the host
    // keeps the frozen columns' last surface (readSurface) - it cannot change while they are frozen
    const bool surfaceFullRequested = vol.surfaceFullNext;
    const bool meshFullRequested = vol.meshFullNext;
    const int hostSurfaceWrites = static_cast<int>(vol.surfPending.size() + vol.surfRows.size());
    const bool surfPartial = surfaceOnly || (s_partialSurface && !vol.surfaceFullNext && vol.stepSlots > 0 && vol.stepCols > 0 && vol.stepCols < fullCols
                             && !(gpuSurf && !vol.meshValid));   // 29 S1: the device field is built whole once first
    vol.surfaceFullNext = false;
    vol.pend.surfCols.clear();
    if (surfPartial && !surfaceOnly) {
        vol.pend.surfCols.assign(vol.colEntries.begin(), vol.colEntries.begin() + vol.stepCols);
        vol.colCount = vol.stepCols; fillPushBricks(vol, push); push.setFrozenOn(0);
    }
    const size_t colsSurf = surfaceOnly ? 0 : (surfPartial ? liveColumns(vol) : colsAll);
    WcPush mp = push;   // 29 S1: the mesh kernel's push (the field's lattice: origin x / z, every dense column)
    mp.param0 = static_cast<float>(vol.spec.origin.x); mp.param1 = static_cast<float>(vol.spec.origin.z); mp.dt = s_meshNoRingForTest ? 0.0f : 1.0f;
    mp.setOwnTopAtRecord(s_meshOwnTopAtRecord);   // 58.11
    const size_t denseCols = vol.dColumns;
    bool meshFull = !surfPartial || vol.meshFullNext;
    if (gpuSurf) {   // 29 S1: before the surface pass - the solid tops, the dry template (a full pass), the host's writes
        if (vol.solidTopDirty && vol.hostSolidTop.size() == vol.dColumns) {
            auto* up = reinterpret_cast<float*>(static_cast<char*>(vol.surfUp.mapped) + vol.dColumns * sizeof(Core::Water::SurfaceColumn));
            std::memcpy(up, vol.hostSolidTop.data(), vol.dColumns * 4);
            copy(cmd, vol.surfUp, vol.solidTopD, vol.dColumns * 4, vol.dColumns * sizeof(Core::Water::SurfaceColumn), 0);
            barrier(cmd);
            vol.solidTopDirty = false;
        }
        if (!surfPartial) {   // as the host's full read: every column not holding water is dry over its solid top (a recorded one kept)
            mp.mode = 4; dispatch(cmd, *vol.pipes[SurfaceMesh], mp, denseCols);
        }
        if (!vol.surfPending.empty() || !vol.surfRows.empty()) {
            auto* rec = static_cast<Core::Water::SurfaceColumn*>(vol.surfUp.mapped);
            // 58.2: runs (first, count) - the rows queueSurfaceRows wrote already, then each column write (later ones win: written
            // after the rows), merged into disjoint regions (one copy's regions may not overlap)
            std::vector<std::pair<uint32_t, uint32_t>> runs; runs.reserve(vol.surfPending.size() + vol.surfRows.size());
            const uint32_t nCols = static_cast<uint32_t>(vol.dColumns);
            for (const auto& rw : vol.surfRows) if (rw.first < nCols) runs.push_back({rw.first, std::min<uint32_t>(rw.second, nCols - rw.first)});
            for (const auto& [c, r] : vol.surfPending) if (c < vol.dColumns) { rec[c] = r; runs.push_back({c, 1u}); }
            std::sort(runs.begin(), runs.end());
            std::vector<VkBufferCopy> regions;
            const VkDeviceSize R = sizeof(Core::Water::SurfaceColumn);
            for (size_t i = 0; i < runs.size();) {   // overlapping or touching runs joined, one region each
                const uint32_t a = runs[i].first;
                uint32_t e = runs[i].first + runs[i].second;
                size_t j = i + 1;
                while (j < runs.size() && runs[j].first <= e) { e = std::max(e, runs[j].first + runs[j].second); ++j; }
                if (e > a) regions.push_back({a * R, a * R, (e - a) * R});
                i = j;
            }
            if (!regions.empty()) vkCmdCopyBuffer(cmd, vol.surfUp.buf, vol.surfDense.buf, static_cast<uint32_t>(regions.size()), regions.data());
            barrier(cmd);
            vol.surfPending.clear(); vol.surfRows.clear();
            meshFull = true;
        }
    }
    WaterHostProfile::lap("gpu.08d host surface writes", hp);
    if (!surfaceOnly) dispatch(cmd, *vol.pipes[Surface], push, colsSurf);
    if (levelExchangeApplied) {   // the ordinary partial pass skips frozen columns, including the still donors changed by §66
        WcPush ep = push; ep.mode = 1; ep.colCount = fullCols; ep.setFrozenOn(0);
        dispatch(cmd, *vol.pipes[Surface], ep, colsAll);
    }
    if (!surfaceOnly && vol.levelDelta.buf && !vol.levelExchangePending) {   // never overwrite a request a surface-only call could not apply
        WcPush cp = push; cp.mode = 7; cp.colCount = fullCols; cp.setFrozenOn(0);
        dispatch(cmd, *vol.pipes[ColumnOps], cp, colsAll);
    }
    const int surfaceKernelDispatches = static_cast<int>(m_dispatchCount) - surfaceKernelDispatchBegin;
    stamp(cmd, vol, TsSurfaceKernel);
    beginStamp(cmd, vol, TsSurfaceCopy);
    beginStamp(cmd, vol, TsSurfaceDrawCopy);
    if (gpuSurf && vol.surfaceWriteSlot >= 0) {
        const int prior = vol.surfaceSlots.current();
        // A physical call has the complete canonical surface available, so make the
        // versioned draw output self-contained below with a full mesh pass. Copying a
        // partially rebuilt mesh between output slots kept old corner heights in frozen
        // columns whose wider smoothing neighbourhood had changed. A zero-tick
        // preparation call is different: it patches only its queued seed rectangle, so
        // it must inherit the rest of the previously completed mesh.
        if (surfaceOnly && prior >= 0 && prior != vol.surfaceWriteSlot) {
            copy(cmd, vol.meshCorners[prior], vol.meshCorners[vol.surfaceWriteSlot], vol.meshCorners[prior].bytes);
            copy(cmd, vol.meshMeta[prior], vol.meshMeta[vol.surfaceWriteSlot], vol.meshMeta[prior].bytes);
            copy(cmd, vol.meshList[prior], vol.meshList[vol.surfaceWriteSlot], vol.meshList[prior].bytes);
            copy(cmd, vol.meshArgs[prior], vol.meshArgs[vol.surfaceWriteSlot], vol.meshArgs[prior].bytes);
            barrier(cmd);
        }
        copy(cmd, vol.surfDense, vol.surfDraw[vol.surfaceWriteSlot], vol.surfDense.bytes);
    }
    stamp(cmd, vol, TsSurfaceDrawCopy);
    beginStamp(cmd, vol, TsSurfaceMesh);
    const int surfaceMeshDispatchBegin = static_cast<int>(m_dispatchCount);
    bool outputMeshFullForCall = false;
    size_t surfaceMeshPrimaryThreads = 0;
    if (gpuSurf && vol.surfaceWriteSlot >= 0 && surfaceOnly) {
        // L12: preparation changes one woken tile. Rebuild only it and its one-column
        // normal seam; recorded tiles are still drawn by the record and earlier woken
        // tiles keep their mesh. The first physical call performs the ordinary full pass.
        if (vol.prepMeshX1 > vol.prepMeshX0 && vol.prepMeshZ1 > vol.prepMeshZ0) {
            const int w = vol.prepMeshX1 - vol.prepMeshX0, h = vol.prepMeshZ1 - vol.prepMeshZ0;
            mp.mode = 10;
            mp.iparam = (vol.prepMeshX0 & 0xffff) | ((vol.prepMeshZ0 & 0xffff) << 16);
            mp.colCount = (w & 0xffff) | ((h & 0xffff) << 16);
            surfaceMeshPrimaryThreads = static_cast<size_t>(w) * h;
            dispatch(cmd, *vol.pipes[SurfaceMesh], mp, static_cast<size_t>(w) * h);
            vol.prepMeshX0 = vol.prepMeshZ0 = INT_MAX; vol.prepMeshX1 = vol.prepMeshZ1 = -1;
        }
        vol.meshValid = true;
    } else if (gpuSurf && vol.surfaceWriteSlot >= 0) {   // 29 S1: the mesh - the covered columns and a ring round them (or every column), then the extras list
        // Every physical call writes a different draw slot. Rebuild the draw mesh whole
        // from surfDense instead of carrying partial mesh state across versions. Keep the
        // intentional no-ring red control partial so it still proves that the normal
        // production path covers the stale-neighbour failure.
        const bool outputMeshFull = meshFull || !s_meshNoRingForTest;
        outputMeshFullForCall = outputMeshFull;
        surfaceMeshPrimaryThreads = outputMeshFull ? denseCols : static_cast<size_t>(vol.colCount) * 100;
        if (outputMeshFull) { mp.mode = 3; dispatch(cmd, *vol.pipes[SurfaceMesh], mp, denseCols); }
        else { mp.mode = 0; dispatch(cmd, *vol.pipes[SurfaceMesh], mp, static_cast<size_t>(vol.colCount) * 100); }
        // 29 S2: the tall floor's numbers - per brick column (the covered ones, or all after host writes / a full pass), folded
        if (!surfaceOnly) {
            if (meshFull && !s_tallAggNoFullForTest) { mp.mode = 7; dispatch(cmd, *vol.pipes[SurfaceMesh], mp, static_cast<size_t>(vol.bn.x) * vol.bn.z); }
            else { mp.mode = 5; dispatch(cmd, *vol.pipes[SurfaceMesh], mp, static_cast<size_t>(vol.colCount)); }
            mp.mode = 6; dispatch(cmd, *vol.pipes[SurfaceMesh], mp, 64);
        }
        if (!surfaceOnly) {   // 29 S2: motion - the covered columns (or every column after host writes / a full pass)
            const int32_t init[10] = {0, 0, 0, 0, INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN};
            vkCmdUpdateBuffer(cmd, vol.motionOut.buf, 0, sizeof(init), init);
            barrier(cmd);
            mp.vcBand = s_motionMoveM; mp.dt = s_motionHalfThresholdForTest ? 2.0f : 1.0f;
            if (meshFull) { mp.mode = 9; dispatch(cmd, *vol.pipes[SurfaceMesh], mp, denseCols); }
            else { mp.mode = 8; dispatch(cmd, *vol.pipes[SurfaceMesh], mp, static_cast<size_t>(vol.colCount) * 64); }
            copy(cmd, vol.motionOut, vol.motionOutHost, 40);
        }
        Buffer& drawArgs = vol.meshArgs[vol.surfaceWriteSlot];
        vkCmdFillBuffer(cmd, drawArgs.buf, 4, 4, 0);    // instanceCount
        vkCmdFillBuffer(cmd, drawArgs.buf, 16, 8, 0);   // wanted, dropped
        barrier(cmd);
        mp.mode = 1; mp.iparam = static_cast<int32_t>(vol.meshListCap); dispatch(cmd, *vol.pipes[SurfaceMesh], mp, denseCols);
        copy(cmd, drawArgs, vol.meshArgsHost, 32);
        vol.meshFullNext = false; vol.meshValid = true;
    }
    const int surfaceMeshDispatches = static_cast<int>(m_dispatchCount) - surfaceMeshDispatchBegin;
    stamp(cmd, vol, TsSurfaceMesh);
    beginStamp(cmd, vol, TsSurfaceHostCopy);
    // 26.11: only the packed lists cross to the host - the counts, then as many entries as the last call's lists + 25 % + 64 (all of
    // them on a first call). Every pass already knows its bounded maximum: all columns for a full pass, awake columns for a partial
    // pass. That maximum rides the original asynchronous submission. Predicting from the previous list made first contact fall into
    // finishCall's synchronous completion submission behind the render queue (L12: 18.03 ms full/15.88 ms partial in RiverCarve).
    const VkDeviceSize kRec[3] = {kOneRunSurfaceRecordBytes, 32, sizeof(Core::Water::SurfaceColumn)}; // one-run, births, multi-run
    const VkDeviceSize srcOff[3] = {0, 0, vol.columns * 32};                                            // in surf / birthsPacked / surf
    const VkDeviceSize dstOff[3] = {vol.offSurf + 64, vol.offBirths, vol.offSurf + 64 + vol.columns * 32};
    const Buffer* src[3] = {&vol.surf, &vol.birthsPacked, &vol.surf};
    const bool fullListPass = !surfPartial || levelExchangeApplied;
    const size_t listBound = fullListPass ? colsAll : colsSurf;
    const uint32_t boundedEntries = static_cast<uint32_t>(listBound);
    for (int l = 0; l < 3; ++l) {
        // Every list is still complete in the original asynchronous submission. List 0 is
        // dense enough for DMA of the known bound; lists 1/2 are copied below by a GPU pass
        // which reads their actual counters, so empty capacity never crosses to host memory.
        vol.copied[l] = boundedEntries;
        const uint32_t dmaEntries = plannedListDmaEntries(l, boundedEntries);
        vol.pend.surfaceCopied[static_cast<size_t>(l)] = dmaEntries;
        if (dmaEntries > 0) copy(cmd, *src[l], vol.staging, dmaEntries * kRec[l], srcOff[l], dstOff[l]);
    }
    WcPush readback{};
    readback.nx = static_cast<int32_t>(boundedEntries);
    readback.ny = static_cast<int32_t>(dstOff[1] / sizeof(uint32_t));
    readback.nz = static_cast<int32_t>(dstOff[2] / sizeof(uint32_t));
    readback.mode = static_cast<int32_t>(srcOff[2] / sizeof(uint32_t));
    dispatch(cmd, *vol.pipes[SurfaceReadback], readback, listBound);
    copy(cmd, vol.lists, vol.staging, 16, 0, vol.offSurf);
    if (surfPartial) { vol.colCount = fullCols; fillPushBricks(vol, push); push.setFrozenOn(0); }
    stamp(cmd, vol, TsSurfaceHostCopy);
    stamp(cmd, vol, TsSurfaceCopy);
    beginStamp(cmd, vol, TsReduceSurface);
    bool pressureWritten = false;
    uint32_t pressureTag = 0;
    const uint32_t pressureSlot = m_frameSync.pressureWriteSlot();
    if (gpuSurf && pressureWindowTargetsSet(pressureSlot) && !vol.windows.empty() && vol.winReq.mapped) {
        // 31 (M4): write the exact post-step levels into the NEXT graphics frame's
        // pressure slot. The current graphics frame consumes the completed slot prepared
        // for it by the preceding call instead of waiting for this whole call.
        const size_t nw = std::min<size_t>(vol.windows.size(), DebrisShared::MAX_PRESSURE_WINDOWS);
        std::memcpy(vol.winReq.mapped, vol.windows.data(), nw * sizeof(PressureWindowReq));
        pressureTag = vol.windows.front().tag;
        WcPush wp = push; fillPushBricks(vol, wp); wp.setFrozenOn(0);
        wp.iparam = static_cast<int32_t>(nw);
        Vulkan::ComputePipeline& pressure = *vol.pipes[BodyPressure];
        ++m_dispatchCount;
        barrier(cmd);
        pressure.bind(cmd, pressureSlot);
        pressure.pushConstants(cmd, &wp, sizeof(wp));
        pressure.dispatch(cmd, static_cast<uint32_t>(nw));
        barrier(cmd);
        vol.lastWindows = static_cast<uint32_t>(nw);
        pressureWritten = true;
    } else vol.lastWindows = 0;
    push.param0 = 0.0f; push.param1 = 0.0f; push.iparam = 0;
    stamp(cmd, vol, TsReduceSurface);
    if (vol.sourceCount > 0) copy(cmd, vol.sources, vol.staging, vol.sourceCount * sizeof(GpuSource), 0, vol.offSources);   // 26.16: the totals ride the call
    if (vol.callTs) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, vol.callTs, 1);
    // 26.16: submit on the volume's own fence; SYNC collects at once, ASYNC at the next call (or the next host entry: settle)
    WaterHostProfile::lap("gpu.08 record the commands", hp);
    vkEndCommandBuffer(cmd);
    if (!vol.callFence) { VkFenceCreateInfo fi{}; fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO; vkCreateFence(m_device, &fi, nullptr, &vol.callFence); }
    vkResetFences(m_device, 1, &vol.callFence);
    VkSubmitInfo mainSi{}; mainSi.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; mainSi.commandBufferCount = 1; mainSi.pCommandBuffers = &cmd;
    uint64_t signalValue = 0;
    VkTimelineSemaphoreSubmitInfo mainTimeline{};
    VkSemaphore mainWaitSemaphore = VK_NULL_HANDLE, mainSignalSemaphore = VK_NULL_HANDLE;
    VkPipelineStageFlags mainWaitStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const uint64_t waitValue = pressureWritten ? m_frameSync.graphicsValueBeforePressureWrite() : 0;
    if (m_waterTimeline != VK_NULL_HANDLE) {
        signalValue = ++m_nextWaterValue;
        mainSignalSemaphore = m_waterTimeline;
        mainSi.signalSemaphoreCount = 1; mainSi.pSignalSemaphores = &mainSignalSemaphore;
        if (waitValue > 0 && m_graphicsTimeline != VK_NULL_HANDLE) {
            mainWaitSemaphore = m_graphicsTimeline;
            mainSi.waitSemaphoreCount = 1; mainSi.pWaitSemaphores = &mainWaitSemaphore; mainSi.pWaitDstStageMask = &mainWaitStage;
        }
        mainTimeline.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
        mainTimeline.waitSemaphoreValueCount = mainSi.waitSemaphoreCount;
        mainTimeline.pWaitSemaphoreValues = mainSi.waitSemaphoreCount ? &waitValue : nullptr;
        mainTimeline.signalSemaphoreValueCount = 1;
        mainTimeline.pSignalSemaphoreValues = &signalValue;
        mainSi.pNext = &mainTimeline;
    }
    uint64_t graphicsCounterAtSubmit = 0;
    if (s_callLog && m_graphicsTimeline != VK_NULL_HANDLE)
        vkGetSemaphoreCounterValue(m_device, m_graphicsTimeline, &graphicsCounterAtSubmit);
    vol.pend.calibrated = false;
    vol.pend.calibratedDeviceTick = 0;
    vol.pend.calibrationMaxDeviationNs = 0;
    vol.pend.calibrationToSubmitMs = 0.0;
    auto calibrationHost = std::chrono::steady_clock::now();
    if (m_getCalibratedTimestamps) {
        VkCalibratedTimestampInfoEXT ci{};
        ci.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT;
        ci.timeDomain = VK_TIME_DOMAIN_DEVICE_EXT;
        uint64_t tick = 0, deviation = 0;
        if (m_getCalibratedTimestamps(m_device, 1, &ci, &tick, &deviation) == VK_SUCCESS) {
            calibrationHost = std::chrono::steady_clock::now();
            vol.pend.calibrated = true;
            vol.pend.calibratedDeviceTick = tick;
            vol.pend.calibrationMaxDeviationNs = deviation;
        }
    }
    vol.pend.tSubmit = std::chrono::steady_clock::now();
    if (vol.pend.calibrated)
        vol.pend.calibrationToSubmitMs = std::chrono::duration<double, std::milli>(vol.pend.tSubmit - calibrationHost).count();
    vol.lastDispatches = static_cast<int>(m_dispatchCount); vol.lastBarriers = static_cast<int>(m_barrierCount);   // 28
    const VkResult sub = vkQueueSubmit(m_queue, 1, &mainSi, vol.callFence);
    if (sub != VK_SUCCESS) std::fprintf(stderr, "[WaterCoreGpu] step submit %d\n", static_cast<int>(sub));
    WaterHostProfile::lap("gpu.09 submit", hp);
    vol.callCmd = cmd; vol.inFlight = true; vol.pend.callId = ++vol.callsSubmitted; vol.pend.readyValue = signalValue;   // 27.15
    vol.pend.graphicsWaitValue = waitValue; vol.pend.graphicsCounterAtSubmit = graphicsCounterAtSubmit;
    if (pressureWritten && signalValue > 0) m_frameSync.recordPressureWrite(signalValue, pressureTag);
    vol.pend.n = n; vol.pend.ticks = ticks; vol.pend.capture = capture; vol.pend.stagePoints = stagePoints; vol.pend.surfaceOnly = surfaceOnly; vol.pend.params = params; vol.pend.dt = dt;
    vol.pend.fullColumns = fullCols; vol.pend.stepColumns = vol.stepCols;
    vol.pend.denseColumns = static_cast<int>(denseCols); vol.pend.surfaceColumns = static_cast<int>(colsSurf);
    vol.pend.surfaceKernelDispatches = surfaceKernelDispatches; vol.pend.surfaceMeshDispatches = surfaceMeshDispatches;
    vol.pend.surfaceMeshPrimaryThreads = static_cast<int>(std::min<size_t>(surfaceMeshPrimaryThreads, static_cast<size_t>(INT_MAX)));
    vol.pend.hostSurfaceWrites = hostSurfaceWrites;
    vol.pend.surfacePartial = surfPartial; vol.pend.surfaceFullRequested = surfaceFullRequested;
    vol.pend.meshFull = meshFull; vol.pend.meshFullRequested = meshFullRequested; vol.pend.outputMeshFull = outputMeshFullForCall;
    vol.pend.levelExchangeApplied = levelExchangeApplied;
    vol.pend.stageMomentum = std::move(stageMomentum);
    vol.pend.speedLane = vol.lastSpeedLane; st.reduceSlots = vol.lastReduceSlots; st.reduceCached = vol.lastReduceCached;   // 27.23 W1e
    st.dispatches = vol.lastDispatches; st.barriers = vol.lastBarriers;
    vol.pend.t0 = t0; vol.pend.tResidency = tResidency;
    st.hostResidencyMs = std::chrono::duration<double, std::milli>(tResidency - t0).count();
    st.callId = vol.pend.callId;
    st.hostRecordMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    vol.pend.st = st;
    if (!vol.async) { finishCall(vol); return vol.lastStats; }
    if (vol.haveLast) return vol.lastStats;   // the call before this one (collected at the top)
    st.asleep = vol.asleep; st.quietTicks = vol.quietTicks;   // the first call: nothing collected yet
    if (vol.bricked) { st.bricks = vol.storedCount; st.groundBricks = vol.groundCount; }
    return st;
}

// 26.16: everything a call's results feed on the host, once its fence has signalled - the timings, the test hooks, the list
// completion, the copies the host reads between calls (surface, births, sources), the stats, the brick record, the sleep rule.
void WaterCoreGpu::finishCall(Volume& vol) {
    if (!vol.inFlight) return;
    const auto tWait = std::chrono::steady_clock::now();
    auto hp = tWait;   // 27.28
    const bool fenceReadyAtCollect = s_callLog && vkGetFenceStatus(m_device, vol.callFence) == VK_SUCCESS;
    uint64_t waterCounterAtCollect = 0;
    if (s_callLog && m_waterTimeline != VK_NULL_HANDLE)
        vkGetSemaphoreCounterValue(m_device, m_waterTimeline, &waterCounterAtCollect);
    const VkResult wait = vkWaitForFences(m_device, 1, &vol.callFence, VK_TRUE, UINT64_MAX);
    WaterHostProfile::lap("collect.1 fence wait", hp);
    if (wait != VK_SUCCESS) std::fprintf(stderr, "[WaterCoreGpu] step wait %d (VK_ERROR_DEVICE_LOST = -4)\n", static_cast<int>(wait));
    const auto tFence = std::chrono::steady_clock::now();
    if (vol.surfaceWriteSlot >= 0) {
        vol.surfaceSlots.finishProduce(vol.surfaceWriteSlot, vol.pend.callId);
        vol.surfaceSlots.promoteReady();
        vol.surfaceReadyValue = vol.pend.readyValue;
        vol.surfaceWriteSlot = -1;
    }
    vkFreeCommandBuffers(m_device, m_pool, 1, &vol.callCmd);
    vol.callCmd = VK_NULL_HANDLE; vol.inFlight = false;
    GpuStepStats st = vol.pend.st;
    const SolverParams& params = vol.pend.params;
    const int n = vol.pend.n, ticks = vol.pend.ticks;
    const bool capture = vol.pend.capture;
    if (vol.bricked && vol.levelDelta.mapped && !vol.levelExchangePending) vol.levelCapacityValid = true;
    const VkDeviceSize kRec[3] = {kOneRunSurfaceRecordBytes, 32, sizeof(Core::Water::SurfaceColumn)}; // one-run, births, multi-run
    const VkDeviceSize srcOff[3] = {0, 0, vol.columns * 32};                                            // in surf / birthsPacked / surf
    const VkDeviceSize dstOff[3] = {vol.offSurf + 64, vol.offBirths, vol.offSurf + 64 + vol.columns * 32};
    const Buffer* src[3] = {&vol.surf, &vol.birthsPacked, &vol.surf};
    if (vol.callTs) {   // 26.15: the device's own time (the fence has signalled: the results are ready)
        uint64_t q[2] = {0, 0};
        if (vkGetQueryPoolResults(m_device, vol.callTs, 0, 2, sizeof(q), q, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && q[1] >= q[0]) {
            VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(m_physical, &pp);
            st.deviceStartTick = q[0];
            st.deviceEndTick = q[1];
            st.deviceMs = static_cast<double>(q[1] - q[0]) * pp.limits.timestampPeriod * 1e-6;
            if (vol.pend.calibrated && q[0] >= vol.pend.calibratedDeviceTick) {
                const double fromCalibration = static_cast<double>(q[0] - vol.pend.calibratedDeviceTick) * pp.limits.timestampPeriod * 1e-6;
                st.queueBeforeDeviceCalibratedMs = std::max(0.0, fromCalibration - vol.pend.calibrationToSubmitMs);
                st.calibrationMaxDeviationMs = static_cast<double>(vol.pend.calibrationMaxDeviationNs) * 1e-6;
                st.queueCalibrationAvailable = true;
            }
        }
    }
    std::array<double, TsLabelCount> callStageMs{};
    uint64_t sampledStageStartTick = 0, sampledStageEndTick = 0;
    if (vol.tsCount > 1) {   // 26.11 test hook: per-stage GPU time
        std::array<uint64_t, 512> q{};
        if (vkGetQueryPoolResults(m_device, vol.tsPool, 0, static_cast<uint32_t>(vol.tsCount), vol.tsCount * sizeof(uint64_t), q.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS) {
            VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(m_physical, &pp);
            if (vol.tsSelected > 0) {
                for (int k = 1; k < vol.tsCount; ++k) {
                    const size_t a = static_cast<size_t>(k - 1), b = static_cast<size_t>(k);
                    if (vol.tsBegin[a] && !vol.tsBegin[b] && vol.tsLabel[a] == vol.tsLabel[b] && q[b] >= q[a]) {
                        callStageMs[static_cast<size_t>(vol.tsLabel[b])] += static_cast<double>(q[b] - q[a]) * pp.limits.timestampPeriod * 1e-6;
                        if (sampledStageStartTick == 0) sampledStageStartTick = q[a];
                        sampledStageEndTick = q[b];
                    }
                }
            } else for (int k = 1; k < vol.tsCount; ++k)
                callStageMs[static_cast<size_t>(vol.tsLabel[static_cast<size_t>(k)])] += static_cast<double>(q[static_cast<size_t>(k)] - q[static_cast<size_t>(k - 1)]) * pp.limits.timestampPeriod * 1e-6;
            if (vol.tsSelected == 0 && s_kernelTiming && ticks == 1 && n == 1) {   // the 26.11 sums keep their meaning (single-tick, single-substep calls)
                for (int k = 0; k < TsLabelCount; ++k) s_tsMs[k] += callStageMs[static_cast<size_t>(k)];
                ++s_tsCalls;
            }
        }
    }
    if (vol.unitPending && vol.unitCap.mapped) {   // 26.31 measurement
        const size_t units = static_cast<size_t>(vol.bn.x) * vol.nuy * static_cast<size_t>(vol.bn.z);
        const auto* u = static_cast<const glm::vec4*>(vol.unitCap.mapped);
        vol.hostUnits.assign(u, u + units);
        vol.unitPending = false;
        vol.unitsFresh = true; vol.unitsTicks = ticks; vol.unitsDt = vol.pend.dt;   // 26.31; 27.26 the tick
    }
    if (capture && vol.stageCap.buf) {   // 26.10 test hook: exact stage sums (double on the host)
        const auto* sc = static_cast<const float*>(vol.stageCap.mapped);
        const size_t lc = liveCells(vol);
        double sum[kStages];
        for (int k = 0; k < kStages; ++k) { double a = 0.0; for (size_t i = 0; i < lc; ++i) a += sc[k * lc + i]; sum[k] = a; }
        if (vol.stageLast >= 0.0) s_stageDm[0] += sum[0] - vol.stageLast;
        for (int k = 1; k < kStages; ++k) s_stageDm[k] += sum[k] - sum[k - 1];
        for (int k = 1; k < kStages; ++k) {   // 50.6e: gross
            double mx = 0.0, ab = 0.0;
            for (size_t i = 0; i < lc; ++i) { const double d = std::abs(static_cast<double>(sc[k * lc + i]) - sc[(k - 1) * lc + i]); ab += d; mx = std::max(mx, d); }
            s_stageAbsMax[k] = std::max(s_stageAbsMax[k], mx); s_stageAbsSum[k] += ab;
        }
        vol.stageLast = sum[kStages - 1]; ++s_stageCalls;
    } else vol.stageLast = -1.0;
    if (vol.pend.stagePoints && vol.stagePointCap.mapped && s_stagePointRows.size() < 2000) {
        StagePointRow row;
        row.t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - s_stagePointT0;
        row.call = vol.pend.callId; row.origin = vol.spec.origin; row.dims = vol.spec.dims; row.h = vol.spec.h;
        row.ticks = ticks; row.substeps = n; row.slots = vol.stagePointSlots; row.momentumRecords = st.momentumRecords;
        row.disturbanceCentres = static_cast<int>(vol.discCentres.size()); row.sourceCount = vol.sourceCount;
        row.bedManning = vol.pend.params.bedManning; row.pondFriction = vol.pend.params.pondFriction;
        const size_t np = vol.stagePointCells.size();
        row.top.assign(static_cast<size_t>(row.slots) * np, std::numeric_limits<float>::quiet_NaN());
        row.sumF.assign(static_cast<size_t>(row.slots) * np, 0.0f);
        row.surfaceFaces.assign(static_cast<size_t>(row.slots) * np * 6, 0.0f);
        row.maxFaceSpeed.assign(static_cast<size_t>(row.slots) * np * 3, 0.0f);
        row.maxFaceValue.assign(static_cast<size_t>(row.slots) * np * 3, 0.0f);
        row.maxFaceY.assign(static_cast<size_t>(row.slots) * np * 3, -1);
        row.momentum = vol.pend.stageMomentum;
        const float* cap = static_cast<const float*>(vol.stagePointCap.mapped);
        const float fMin = WaterGrid::kSurfaceMinDepth / vol.spec.h;
        const size_t plane = static_cast<size_t>(row.slots) * np * vol.spec.dims.y;
        auto at = [&](int channel, int stage, size_t p, int y) {
            return cap[static_cast<size_t>(channel) * plane + (static_cast<size_t>(stage) * np + p) * vol.spec.dims.y + y];
        };
        for (int stage = 0; stage < row.slots; ++stage) for (size_t p = 0; p < np; ++p) {
            const glm::ivec2 c = vol.stagePointCells[p];
            if (c.x < 0 || c.y < 0 || c.x >= vol.spec.dims.x || c.y >= vol.spec.dims.z) continue;
            double sum = 0.0;
            for (int y = 0; y < vol.spec.dims.y; ++y) {
                sum += at(0, stage, p, y);
                for (int axis = 0; axis < 3; ++axis) for (int side = 0; side < 2; ++side) {
                    const float value = at(1 + axis * 2 + side, stage, p, y);
                    const size_t q = (static_cast<size_t>(stage) * np + p) * 3 + axis;
                    if (std::abs(value) > row.maxFaceSpeed[q]) {
                        row.maxFaceSpeed[q] = std::abs(value);
                        row.maxFaceValue[q] = value;
                        row.maxFaceY[q] = y + (axis == 1 && side == 1 ? 1 : 0);
                    }
                }
            }
            row.sumF[static_cast<size_t>(stage) * np + p] = static_cast<float>(sum);
            for (int y = vol.spec.dims.y - 1; y >= 0; --y) {
                const float f = at(0, stage, p, y);
                if (f <= fMin) continue;
                row.top[static_cast<size_t>(stage) * np + p] = (static_cast<float>(vol.spec.origin.y + y) + std::min(f, 1.0f)) * vol.spec.h;
                for (int face = 0; face < 6; ++face)
                    row.surfaceFaces[(static_cast<size_t>(stage) * np + p) * 6 + face] = at(face + 1, stage, p, y);
                break;
            }
        }
        s_stagePointRows.push_back(std::move(row));
    }
    vol.stagePointRecording = false;
    // 26.16: SYNC - submit to fence (the GPU's time + the queue ahead of it); ASYNC - only the wait at collection
    st.submitWaitMs = std::chrono::duration<double, std::milli>(tFence - (vol.async ? tWait : vol.pend.tSubmit)).count();
    st.inFlightBeforeWaitMs = std::chrono::duration<double, std::milli>(tWait - vol.pend.tSubmit).count();
    st.fenceWaitMs = std::chrono::duration<double, std::milli>(tFence - tWait).count();
    st.submitToCollectMs = std::chrono::duration<double, std::milli>(tFence - vol.pend.tSubmit).count();
    // The whole-call timestamp pair excludes work already queued on the shared graphics
    // queue. Subtract it from submit-to-signal wall time to expose that queue delay. Fence
    // signalling and cross-clock error are included but negligible relative to a queued frame.
    st.queueBeforeDeviceMs = std::max(0.0, st.submitToCollectMs - st.deviceMs);
    std::array<uint32_t, 3> collectedSurfaceLists{};
    auto appendCallLog = [&](const GpuStepStats& measured) {   // D9: one row per collected call, after its work counters exist
        if (!s_callLog || s_callLogRows.size() >= 50000) return;
        CallLogRow row;
        row.callId = measured.callId;
        row.tMs = std::chrono::duration<double, std::milli>(tFence.time_since_epoch()).count();
        row.waitMs = std::chrono::duration<double, std::milli>(tFence - tWait).count();
        row.submitToSignalMs = std::chrono::duration<double, std::milli>(tFence - vol.pend.tSubmit).count();
        row.inFlightMs = std::chrono::duration<double, std::milli>(tWait - vol.pend.tSubmit).count();
        row.deviceMs = measured.deviceMs;
        row.deviceStartTick = measured.deviceStartTick;
        row.deviceEndTick = measured.deviceEndTick;
        row.queueBeforeDeviceCalibratedMs = measured.queueBeforeDeviceCalibratedMs;
        row.calibrationMaxDeviationMs = measured.calibrationMaxDeviationMs;
        row.queueCalibrationAvailable = measured.queueCalibrationAvailable;
        row.ticks = ticks; row.substeps = n; row.sweeps = st.sweeps;
        row.graphicsWaitValue = vol.pend.graphicsWaitValue;
        row.graphicsCounterAtSubmit = vol.pend.graphicsCounterAtSubmit;
        row.waterReadyValue = vol.pend.readyValue;
        row.waterCounterAtCollect = waterCounterAtCollect;
        row.fenceReadyAtCollect = fenceReadyAtCollect;
        row.surfaceCopied = vol.pend.surfaceCopied;
        row.surfaceLists = collectedSurfaceLists;
        const uint64_t listBytes[3] = {kOneRunSurfaceRecordBytes, 32u, sizeof(Core::Water::SurfaceColumn)};
        for (int l = 0; l < 3; ++l) {
            row.surfaceCopiedBytes += static_cast<uint64_t>(row.surfaceCopied[static_cast<size_t>(l)]) * listBytes[l];
            row.surfaceListBytes += static_cast<uint64_t>(row.surfaceLists[static_cast<size_t>(l)]) * listBytes[l];
        }
        row.bricks = measured.bricks; row.stepSlots = measured.stepSlots;
        row.awakeColumns = measured.awakeColumns; row.frozenColumns = measured.frozenColumns;
        row.movingColumns = measured.movingColumns; row.settlingColumns = measured.settlingColumns;
        row.volumeSerial = vol.serial; row.volumeOrigin = vol.spec.origin; row.volumeDims = vol.spec.dims;
        row.fullColumns = vol.pend.fullColumns; row.stepColumns = vol.pend.stepColumns;
        row.denseColumns = vol.pend.denseColumns; row.surfaceColumns = vol.pend.surfaceColumns;
        row.surfaceKernelDispatches = vol.pend.surfaceKernelDispatches; row.surfaceMeshDispatches = vol.pend.surfaceMeshDispatches;
        row.surfaceMeshPrimaryThreads = vol.pend.surfaceMeshPrimaryThreads; row.hostSurfaceWrites = vol.pend.hostSurfaceWrites;
        row.surfacePartial = vol.pend.surfacePartial; row.surfaceFullRequested = vol.pend.surfaceFullRequested;
        row.meshFull = vol.pend.meshFull; row.meshFullRequested = vol.pend.meshFullRequested; row.outputMeshFull = vol.pend.outputMeshFull;
        row.levelExchangeApplied = vol.pend.levelExchangeApplied;
        row.dispatches = st.dispatches; row.barriers = st.barriers;
        row.stamps = std::max(0, vol.tsCount); row.sampledStage = vol.tsSelected; row.stageMs = callStageMs;
        row.sampledStageStartTick = sampledStageStartTick;
        row.sampledStageEndTick = sampledStageEndTick;
        s_callLogRows.push_back(row);
    };
    if (vol.pend.surfaceOnly) {
        // Tile preparation updates only the device mesh and copies seed data recorded before
        // this submission. It has no solver output, packed surface list, births, unit map, or
        // sleep decision to collect. Parsing the deliberately zeroed reduction/list buffers
        // both discarded the host mass ledger and spent several milliseconds rebuilding a
        // dense host surface that this call did not produce.
        GpuStepStats keep = vol.lastStats;
        keep.gpuMs = vol.async
            ? std::chrono::duration<double, std::milli>((vol.pend.tSubmit - vol.pend.t0) + (std::chrono::steady_clock::now() - tWait)).count()
            : std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - vol.pend.t0).count();
        keep.submitWaitMs = st.submitWaitMs;
        keep.callId = st.callId;
        keep.hostRecordMs = st.hostRecordMs;
        keep.inFlightBeforeWaitMs = st.inFlightBeforeWaitMs;
        keep.fenceWaitMs = st.fenceWaitMs;
        keep.submitToCollectMs = st.submitToCollectMs;
        keep.queueBeforeDeviceMs = st.queueBeforeDeviceMs;
        keep.queueBeforeDeviceCalibratedMs = st.queueBeforeDeviceCalibratedMs;
        keep.calibrationMaxDeviationMs = st.calibrationMaxDeviationMs;
        keep.queueCalibrationAvailable = st.queueCalibrationAvailable;
        keep.deviceMs = st.deviceMs;
        keep.asleep = true;
        keep.bricks = vol.storedCount;
        keep.groundBricks = vol.groundCount;
        keep.capacity = static_cast<int>(vol.capacity);
        keep.hostCollectMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tWait).count();
        appendCallLog(keep);
        vol.lastStats = keep;
        vol.haveLast = true;
        WaterHostProfile::lap("collect.2 preparation-only", hp);
        return;
    }
    auto collectSplit = std::chrono::steady_clock::now();
    {   // 26.11: complete a list that outgrew its predicted copy (one more fenced copy, rare: the list grew by > 25 % + 64)
        uint32_t counts[3]; std::memcpy(counts, static_cast<const char*>(vol.staging.mapped) + vol.offSurf, sizeof(counts));
        collectedSurfaceLists = {counts[0], counts[1], counts[2]};
        // The counted GPU pass physically wrote exactly these sparse entries. Record that
        // traffic instead of its dispatch bound so the benchmark reports real host writes.
        vol.pend.surfaceCopied[1] = counts[1];
        vol.pend.surfaceCopied[2] = counts[2];
        if (counts[0] > vol.copied[0] || counts[1] > vol.copied[1] || counts[2] > vol.copied[2]) {
            ++vol.listCompletionSubmits;
            VkCommandBuffer more = beginCommands();
            for (int l = 0; l < 3; ++l) if (counts[l] > vol.copied[l])
                copy(more, *src[l], vol.staging, (counts[l] - vol.copied[l]) * kRec[l], srcOff[l] + vol.copied[l] * kRec[l], dstOff[l] + vol.copied[l] * kRec[l]);
            submitAndWait(more);
        }
        WaterHostProfile::lap("collect.2a list completion", collectSplit);
        for (int l = 0; l < 3; ++l) { vol.lastCount[l] = counts[l]; vol.copied[l] = counts[l]; }
        vol.listsSized = true;
        // 26.16: the host's copies - the next call writes the staging lists while the renderer reads these
        const char* sm = static_cast<const char*>(vol.staging.mapped);
        vol.hostCount = {counts[0], counts[1], counts[2]};
        vol.hostSurfCols = std::move(vol.pend.surfCols); vol.pend.surfCols.clear(); ++vol.surfCollected;   // 26.33
        vol.surfCallId = vol.pend.callId;   // 27.15
        vol.hostSurf.resize(static_cast<size_t>(counts[0]) * kOneRunSurfaceRecordBytes + static_cast<size_t>(counts[2]) * kRec[2]);
        if (counts[0]) std::memcpy(vol.hostSurf.data(), sm + dstOff[0], static_cast<size_t>(counts[0]) * kOneRunSurfaceRecordBytes);
        if (counts[2]) std::memcpy(vol.hostSurf.data() + static_cast<size_t>(counts[0]) * kOneRunSurfaceRecordBytes, sm + dstOff[2], static_cast<size_t>(counts[2]) * kRec[2]);
        WaterHostProfile::lap("collect.2b packed surface copy", collectSplit);
        // 66: keep a whole dense host surface beside the packed renderer copy. Partial calls patch only their covered brick
        // columns. updatePartialWake can then exchange the real neighbouring sub-columns instead of inventing 64 identical
        // surfaces from a brick aggregate.
        const bool fullSurface = vol.hostSurfCols.empty();
        if (vol.hostSurfaceDense.size() != vol.dColumns) {
            vol.hostSurfaceDense.assign(vol.dColumns, Core::Water::SurfaceColumn{});
            vol.hostSurfaceDenseValid = false;
        }
        std::vector<uint8_t> denseWet(vol.dColumns, 0);
        auto putDense = [&](uint32_t c, Core::Water::SurfaceColumn rec) {
            if (c >= vol.dColumns) return;
            rec.solidTopY = c < vol.hostSolidTop.size() ? vol.hostSolidTop[c] : -1e30f;
            vol.hostSurfaceDense[c] = rec; denseWet[c] = 1;
        };
        for (uint32_t k = 0; k < counts[0]; ++k) {
            float r[6]; std::memcpy(r, vol.hostSurf.data() + static_cast<size_t>(k) * kOneRunSurfaceRecordBytes, kOneRunSurfaceRecordBytes);
            uint32_t c; std::memcpy(&c, &r[5], 4);
            Core::Water::SurfaceColumn rec; rec.top[0] = r[0]; rec.bottom[0] = r[1]; rec.runs = 1.0f;
            rec.u = r[2]; rec.w = r[3]; rec.bodyAtSurface = r[4]; putDense(c, rec);
        }
        const char* multi = vol.hostSurf.data() + static_cast<size_t>(counts[0]) * kOneRunSurfaceRecordBytes;
        for (uint32_t k = 0; k < counts[2]; ++k) {
            Core::Water::SurfaceColumn rec; std::memcpy(&rec, multi + static_cast<size_t>(k) * sizeof(rec), sizeof(rec));
            uint32_t c; std::memcpy(&c, &rec.pad2, 4); rec.pad2 = 0.0f; putDense(c, rec);
        }
        auto clearDense = [&](size_t c) {
            if (c >= vol.dColumns || denseWet[c]) return;
            vol.hostSurfaceDense[c] = Core::Water::SurfaceColumn{};
            vol.hostSurfaceDense[c].solidTopY = c < vol.hostSolidTop.size() ? vol.hostSolidTop[c] : -1e30f;
        };
        if (fullSurface) {
            for (size_t c = 0; c < vol.dColumns; ++c) clearDense(c);
            vol.hostSurfaceDenseValid = true;
        } else if (vol.hostSurfaceDenseValid) {
            const int nx = vol.spec.dims.x, nz = vol.spec.dims.z;
            for (int e : vol.hostSurfCols) {
                const int bx = e & 1023, bz = (e >> 10) & 1023;
                for (int lz = 0; lz < 8; ++lz) for (int lx = 0; lx < 8; ++lx) {
                    const int x = bx * 8 + lx - vol.o.x, z = bz * 8 + lz - vol.o.z;
                    if (x >= 0 && z >= 0 && x < nx && z < nz) clearDense(static_cast<size_t>(x) + static_cast<size_t>(nx) * z);
                }
            }
        }
        WaterHostProfile::lap("collect.2c dense surface", collectSplit);
        vol.hostBirths.resize(static_cast<size_t>(counts[1]) * 32);
        if (counts[1]) std::memcpy(vol.hostBirths.data(), sm + dstOff[1], static_cast<size_t>(counts[1]) * 32);
        if (vol.sourceCount > 0) {
            vol.hostSources.resize(static_cast<size_t>(vol.sourceCount));
            std::memcpy(vol.hostSources.data(), sm + vol.offSources, vol.sourceCount * sizeof(GpuSource));
        }
        if (vol.boundaryCount > 0 && vol.bnd.mapped) {   // 54.2: host-visible - the call wrote it, its fence has signalled
            vol.hostBoundaries.resize(static_cast<size_t>(vol.boundaryCount));
            std::memcpy(vol.hostBoundaries.data(), vol.bnd.mapped, vol.boundaryCount * sizeof(GpuBoundary));
        }
        WaterHostProfile::lap("collect.2d remaining copies", collectSplit);
    }
    WaterHostProfile::lap("collect.2 lists + copies", hp);
    if (vol.meshArgsHost.mapped) {   // 29 S1: the extras list as the call left it
        const auto* a = static_cast<const uint32_t*>(vol.meshArgsHost.mapped);
        vol.lastMeshEntries = a[4]; vol.lastMeshDropped = a[5];
        float mt, ws; std::memcpy(&mt, &a[6], 4); std::memcpy(&ws, &a[7], 4);   // 29 S2
        vol.fieldMinTop = mt; vol.fieldWaterSum = ws; vol.fieldStatsValid = vol.meshValid && s_gpuSurface;
        if (vol.motionOutHost.mapped) {   // 29 S2: the call's motion
            const auto* m = static_cast<const int32_t*>(vol.motionOutHost.mapped);
            auto unorder = [](int32_t i) { const int32_t b = i >= 0 ? i : (i ^ 0x7FFFFFFF); float f; std::memcpy(&f, &b, 4); return f; };
            auto bitsF = [](int32_t i) { float f; std::memcpy(&f, &i, 4); return f; };
            Volume::Motion mo; mo.fresh = true; mo.riseCols = m[0]; mo.flowCols = m[1]; mo.maxRise = bitsF(m[2]); mo.maxFlow = bitsF(m[3]);
            mo.x0 = m[4]; mo.x1 = m[5]; mo.z0 = m[6]; mo.z1 = m[7];
            if (mo.riseCols > 0) { mo.y0 = unorder(m[8]); mo.y1 = unorder(m[9]); }
            vol.motion = mo;
        }
    }
    if (!vol.pend.surfaceOnly) vol.surfaceValid = true;
    vol.birthsFresh = true;
    // 26.16: the host's share of the call - SYNC: start to here; ASYNC: recording + this collection
    st.gpuMs = vol.async ? std::chrono::duration<double, std::milli>((vol.pend.tSubmit - vol.pend.t0) + (std::chrono::steady_clock::now() - tWait)).count()
                         : std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - vol.pend.t0).count();
    const auto* out = reinterpret_cast<const float*>(static_cast<const char*>(vol.staging.mapped) + vol.offOut);
    st.substepsLast = n;
    st.kineticEnergy = out[0]; st.maxDeltaF = out[1]; st.totalMass = static_cast<double>(out[2]) * vol.spec.h * vol.spec.h * vol.spec.h;
    st.maxSpeed = vol.pend.speedLane ? out[3] : std::max({out[4 + 3], out[8 + 3], out[12 + 3]});   // 27.23 W1e: the speed lane
    st.rbgsResidualMax = out[16 + 3];
    st.residueDropped = out[20];
    if (vol.bricked) {
        const auto* bi = reinterpret_cast<const int32_t*>(static_cast<const char*>(vol.staging.mapped) + vol.offBricks);
        int32_t counters[kCounters]; std::memcpy(counters, bi + vol.counterOff, sizeof(counters));
        const double cellM3 = static_cast<double>(vol.spec.h) * vol.spec.h * vol.spec.h * 1e-3;   // the carry counters are 1e-3 cells
        st.carryBodyM3 = counters[2] * cellM3; st.carryFlowM3 = counters[3] * cellM3; st.carryParkedM3 = counters[4] * cellM3; st.carryRateM3 = counters[5] * cellM3;
        vol.hostInfo.resize(2 * vol.capacity);
        std::memcpy(vol.hostInfo.data(), bi + vol.infoOff, 2 * static_cast<size_t>(vol.slotsUsed) * 4);   // one bulk read of uncached memory
        st.fluxIntoAbsent = counters[0]; st.sentinelDirty = counters[1] != 0;
        st.bricks = vol.storedCount; st.groundBricks = vol.groundCount;
        st.allocated = vol.lastAllocated; st.freed = vol.lastFreed; st.heldByCapacity = vol.lastHeld; st.haloRings = vol.lastRings;
        st.compacted = vol.lastCompacted;
        st.unstoredWater = vol.unstoredM3;
        if (vol.sparse) {   // 29 S3: every synchronous call; a live one once a second (the last value between)
            const auto now = std::chrono::steady_clock::now();
            if (!vol.async || s_haloCheckEveryCall || now - vol.lastHaloCheck >= std::chrono::seconds(1)) { vol.lastHaloShort = haloShortAfterCall(vol); vol.lastHaloCheck = now; }
            st.haloShort = vol.lastHaloShort;
        }
        st.hostAfterMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tFence).count();
        vol.recordValid = vol.sparse;
    }
    vol.lastMaxSpeed = st.maxSpeed;
    const double specificKE = st.kineticEnergy / std::max(static_cast<double>(out[2]), 1e-9);
    const double rate = s_freezePerTickForTest ? 1.0 : static_cast<double>(vol.pend.dt) * 60.0;   // 27.26: the sleep test in time
    const bool quiet = specificKE < params.keWake && st.maxDeltaF < params.maxDeltaFQuiet * rate && vol.boundaryCount == 0;   // 54.2: a volume fed at its edges never sleeps (the CPU: |exchange| > 0)
    vol.quietRef = quiet ? vol.quietRef + (s_freezePerTickForTest ? static_cast<double>(ticks) : static_cast<double>(ticks) * rate) : 0.0;
    vol.quietTicks = static_cast<int>(std::min(vol.quietRef, 1e9));
    vol.quietBefore = specificKE < params.keSettle;   // the settle band (SolverParams::keSettle), as on the CPU: rest damping + compaction only below it
    if (vol.quietTicks >= params.restTicks) vol.asleep = true;
    st.quietTicks = vol.quietTicks; st.asleep = vol.asleep;
    st.hostCollectMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tWait).count();
    appendCallLog(st);
    vol.lastStats = st; vol.haveLast = true;
    WaterHostProfile::lap("collect.3 stats + record + sleep", hp);
}

}}} // namespace Phyxel::Core::Water
