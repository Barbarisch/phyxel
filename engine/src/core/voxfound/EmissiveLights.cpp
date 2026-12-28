#include "core/voxfound/EmissiveLights.h"

#include <cstdlib>

#include <algorithm>
#include <cmath>
#include <deque>

#include "core/MaterialRegistry.h"

namespace Phyxel::Core::VoxFound {

std::vector<EmitterMaterial> emitterMaterials(const std::vector<std::string>& palette) {
    std::vector<EmitterMaterial> em(std::max<size_t>(palette.size(), 1));
    auto& reg = MaterialRegistry::instance();
    for (size_t i = 1; i < palette.size(); ++i) {
        const auto* md = palette[i].empty() ? nullptr : reg.getMaterial(palette[i]);
        if (!md || (!md->emissive && md->emissiveStrength <= 0.0f)) continue;
        // docs/TreeSystemPlan.md §3.12: a plant's glow is registered per PLANT (<= glow.maxLights), not per block --
        // the scan skips floraGlow materials (chopped enchanted_bark debris therefore emits nothing, by decision)
        // negative control (as PHYXEL_FLORA_PASSABLE_STUB): PHYXEL_FLORA_GLOW_STUB=1 restores the per-block rule (the red)
        static const bool kGlowStub = std::getenv("PHYXEL_FLORA_GLOW_STUB") != nullptr;
        if (md->floraGlow && !kGlowStub) continue;
        if (!md->emitsLight) continue;   // "emissiveLight": {"enabled": false} -- glows, generates no light
        em[i].castShadows = md->lightCastsShadows;
        em[i].radiusScale = md->lightRadiusScale;
        em[i].maxRadius = md->lightMaxRadius;
        const float scale15 = md->emissive ? 15.0f : glm::clamp(md->emissiveStrength * 4.0f, 2.0f, 10.0f);
        em[i].t = scale15 / 15.0f;
        em[i].hue = glm::max(md->physics.colorTint, glm::vec3(0.0f));
    }
    return em;
}

bool anyEmitter(const std::vector<EmitterMaterial>& em) {
    for (const auto& e : em)
        if (e.t > 0.0f) return true;
    return false;
}

float circuitFlickerFactor(const EmissiveLight::Flicker& f, double timeSeconds, bool storyEnabled) {
    if (!f.enabled || !storyEnabled || f.amplitude <= 0.0f) return 1.0f;
    auto hash01 = [](uint32_t x) {
        x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
        return float(x & 0x00ffffffu) / float(0x01000000u);
    };
    const float lo = std::max(0.01f, std::min(f.frequencyMin, f.frequencyMax));
    const float hi = std::max(lo, std::max(f.frequencyMin, f.frequencyMax));
    const float frequency = glm::mix(lo, hi, hash01(f.seed ^ 0x51f2a4d3u));
    double activeTime = std::max(0.0, timeSeconds);
    if (f.burstSeconds > 0.0f && f.restSeconds > 0.0f) {
        const double cycle = f.burstSeconds + f.restSeconds;
        const double inCycle = std::fmod(activeTime + hash01(f.seed) * cycle, cycle);
        if (inCycle >= f.burstSeconds) return 1.0f;
        activeTime = inCycle;
    }
    const float phase = float(std::fmod(activeTime * frequency + hash01(f.seed ^ 0xa341316cu), 1.0));
    const float duty = glm::clamp(f.duty, 0.0f, 1.0f);
    if (duty >= 1.0f) return 1.0f;
    const float attack = std::max(1.0e-4f, f.attackSeconds * frequency);
    const float recovery = std::max(1.0e-4f, f.recoverySeconds * frequency);
    float outage = 0.0f;
    if (phase >= duty) {
        const float rampDown = glm::smoothstep(duty, std::min(1.0f, duty + attack), phase);
        const float rampUp = 1.0f - glm::smoothstep(std::max(duty, 1.0f - recovery), 1.0f, phase);
        outage = std::min(rampDown, rampUp);
    }
    return 1.0f - glm::clamp(f.amplitude, 0.0f, 1.0f) * glm::clamp(outage, 0.0f, 1.0f);
}

void applyEmissiveRadiusControls(EmissiveLight& l) {
    l.radius *= std::max(0.0f, l.radiusScale);
    if (l.maxRadius > 0.0f) l.radius = std::min(l.radius, l.maxRadius);
    l.radius = std::max(l.radius, 0.25f);
}

namespace {
struct Accum {
    glm::vec3 weightedPos{0.0f}, weightedHue{0.0f}, bmin{1e30f}, bmax{-1e30f};
    float power = 0.0f, volume = 0.0f, maxT = 0.0f;
    bool castShadows = false;
    float radiusScale = 1.0f, maxRadius = 0.0f;
    void add(const glm::vec3& centre, const EmitterMaterial& e, float volumeCubes, float half) {
        const float p = e.t * volumeCubes;
        weightedPos += centre * p;
        weightedHue += e.hue * p;
        power += p;
        volume += volumeCubes;
        if (e.t > maxT) radiusScale = e.radiusScale;
        maxT = std::max(maxT, e.t);
        castShadows = castShadows || e.castShadows;
        if (e.maxRadius > 0.0f) maxRadius = maxRadius > 0.0f ? std::min(maxRadius, e.maxRadius) : e.maxRadius;
        bmin = glm::min(bmin, centre - glm::vec3(half));
        bmax = glm::max(bmax, centre + glm::vec3(half));
    }
    bool light(EmissiveLight& l) const {
        if (power <= 0.0f || maxT <= 0.0f) return false;
        l.worldPos = weightedPos / power;
        l.color = glm::max(weightedHue / power, glm::vec3(0.0f));
        l.intensity = maxT;
        const float sizeScale =
            glm::clamp(1.0f + 0.25f * std::log(std::max(volume, 1e-6f)) / std::log(27.0f), 0.5f, 1.0f);
        l.radius = std::max(2.0f, 15.0f * maxT * sizeScale);
        l.castShadows = castShadows;
        l.radiusScale = radiusScale;
        l.maxRadius = maxRadius;
        applyEmissiveRadiusControls(l);
        const glm::vec3 far = glm::max(l.worldPos - bmin, bmax - l.worldPos);
        l.extent = glm::length(glm::max(far, glm::vec3(0.0f)));
        l.boundsMin = bmin;
        l.boundsMax = bmax;
        l.power = power;
        l.volume = volume;
        return true;
    }
};
}  // namespace

void emissiveLightsOfChunk(const BlockStore& store, glm::ivec3 chunk, const std::vector<EmitterMaterial>& em,
                           std::vector<EmissiveLight>& out) {
    const glm::ivec3 nb = store.dim() / 8;
    const glm::vec3 originM = glm::vec3(chunk * (store.dim() / 8));   // world metres of block (0,0,0)
    bool table[256] = {};
    for (size_t m = 1; m < em.size() && m < 256; ++m) table[m] = em[m].t > 0.0f;
    auto emits = [&](uint8_t m) { return table[m]; };
    for (int bx = 0; bx < nb.x; ++bx)
        for (int by = 0; by < nb.y; ++by)
            for (int bz = 0; bz < nb.z; ++bz) {
                const glm::ivec3 b(bx, by, bz);
                uint8_t m = 0;
                Accum a;
                if (store.uniformBlock(b, m)) {
                    if (!emits(m)) continue;
                    a.add(originM + glm::vec3(b) + glm::vec3(0.5f), em[m], 1.0f, 0.5f);   // a whole glow cube
                } else {
                    const uint8_t* mats = store.detailedMaterials(b);
                    bool any = false;
                    for (int i = 0; i < 512 && !any; ++i) any = table[mats[i]];
                    if (!any) continue;   // the common detailed block: no emitter, one tight pass
                    for (int i = 0; i < 512; ++i) {
                        const glm::ivec3 v(i >> 6, (i >> 3) & 7, i & 7);
                        const uint8_t vm = mats[(v.z & 7) + 8 * ((v.y & 7) + 8 * (v.x & 7))];
                        if (!emits(vm)) continue;
                        a.add(originM + glm::vec3(b) + (glm::vec3(v) + glm::vec3(0.5f)) / 8.0f, em[vm], 1.0f / 512.0f,
                              1.0f / 16.0f);
                    }
                }
                EmissiveLight l;
                if (a.light(l)) out.push_back(l);
            }
}

std::vector<EmissiveLight> groupConnectedEmissiveLights(const std::vector<EmissiveLight>& lights) {
    constexpr float kTouchEpsilon = 1.0e-4f;
    constexpr float kColorEpsilon = 1.0e-4f;
    auto compatible = [=](const EmissiveLight& a, const EmissiveLight& b) {
        return a.castShadows == b.castShadows && a.radiusScale == b.radiusScale && a.maxRadius == b.maxRadius &&
               std::abs(a.intensity - b.intensity) <= kColorEpsilon &&
               glm::all(glm::lessThanEqual(glm::abs(a.color - b.color), glm::vec3(kColorEpsilon)));
    };
    auto touches = [=](const EmissiveLight& a, const EmissiveLight& b) {
        // Fixture ownership is face-connected, not merely AABB-connected. Two
        // strips meeting only at an edge/corner are distinct fixtures and must
        // retain independent light identities.
        for (int faceAxis = 0; faceAxis < 3; ++faceAxis) {
            const bool faceTouch =
                std::abs(a.boundsMax[faceAxis] - b.boundsMin[faceAxis]) <= kTouchEpsilon ||
                std::abs(b.boundsMax[faceAxis] - a.boundsMin[faceAxis]) <= kTouchEpsilon;
            if (!faceTouch) continue;
            bool overlapsFace = true;
            for (int axis = 0; axis < 3; ++axis) {
                if (axis == faceAxis) continue;
                const float overlap = std::min(a.boundsMax[axis], b.boundsMax[axis]) -
                                      std::max(a.boundsMin[axis], b.boundsMin[axis]);
                if (overlap <= kTouchEpsilon) { overlapsFace = false; break; }
            }
            if (overlapsFace) return true;
        }
        return false;
    };

    std::vector<EmissiveLight> out;
    std::vector<uint8_t> used(lights.size(), 0);
    for (size_t seed = 0; seed < lights.size(); ++seed) {
        if (used[seed]) continue;
        used[seed] = 1;
        std::deque<size_t> pending{seed};
        std::vector<size_t> component;
        while (!pending.empty()) {
            const size_t i = pending.front();
            pending.pop_front();
            component.push_back(i);
            for (size_t j = 0; j < lights.size(); ++j) {
                if (used[j] || !compatible(lights[i], lights[j]) || !touches(lights[i], lights[j])) continue;
                used[j] = 1;
                pending.push_back(j);
            }
        }

        if (component.size() == 1) {
            out.push_back(lights[seed]);
            continue;
        }
        EmissiveLight merged;
        merged.boundsMin = glm::vec3(1.0e30f);
        merged.boundsMax = glm::vec3(-1.0e30f);
        glm::vec3 weightedPos(0.0f), weightedColor(0.0f);
        for (const size_t i : component) {
            const auto& l = lights[i];
            const float w = std::max(l.power, 1.0e-6f);
            weightedPos += l.worldPos * w;
            weightedColor += l.color * w;
            merged.power += w;
            merged.volume += l.volume;
            merged.intensity = std::max(merged.intensity, l.intensity);
            merged.extent = std::max(merged.extent, l.extent);
            merged.boundsMin = glm::min(merged.boundsMin, l.boundsMin);
            merged.boundsMax = glm::max(merged.boundsMax, l.boundsMax);
        }
        merged.worldPos = weightedPos / merged.power;
        merged.color = weightedColor / merged.power;
        const float sizeScale = glm::clamp(
            1.0f + 0.25f * std::log(std::max(merged.volume, 1e-6f)) / std::log(27.0f), 0.5f, 1.0f);
        merged.radius = std::max(2.0f, 15.0f * merged.intensity * sizeScale);
        merged.castShadows = lights[seed].castShadows;
        merged.radiusScale = lights[seed].radiusScale;
        merged.maxRadius = lights[seed].maxRadius;
        applyEmissiveRadiusControls(merged);
        merged.areaHalfExtent = glm::max(merged.worldPos - merged.boundsMin,
                                         merged.boundsMax - merged.worldPos);
        out.push_back(merged);
    }
    return out;
}

std::vector<EmissiveLight> applyEmissiveCircuits(const std::vector<EmissiveLight>& lights,
                                                  const std::vector<EmissiveCircuit>& circuits) {
    std::vector<EmissiveLight> out;
    std::vector<uint8_t> claimed(lights.size(), 0);
    auto intersects = [](const EmissiveLight& light, const EmissiveCircuit::Lobe& lobe) {
        return glm::all(glm::greaterThanEqual(light.boundsMax, lobe.boundsMin)) &&
               glm::all(glm::lessThanEqual(light.boundsMin, lobe.boundsMax));
    };
    for (const auto& circuit : circuits) {
        if (circuit.id.empty() || circuit.lobes.empty()) continue;
        std::vector<size_t> members;
        for (size_t i = 0; i < lights.size(); ++i) {
            if (claimed[i]) continue;
            for (const auto& lobe : circuit.lobes)
                if (intersects(lights[i], lobe)) { members.push_back(i); claimed[i] = 1; break; }
        }
        if (members.empty()) continue;
        EmissiveLight merged;
        merged.circuitId = circuit.id;
        merged.stableIdentity = 1469598103934665603ull;
        for (unsigned char c : circuit.id)
            merged.stableIdentity = (merged.stableIdentity ^ c) * 1099511628211ull;
        glm::vec3 weightedPos(0.0f), weightedColor(0.0f);
        merged.boundsMin = glm::vec3(1.0e30f);
        merged.boundsMax = glm::vec3(-1.0e30f);
        merged.castShadows = false;
        merged.radiusScale = lights[members.front()].radiusScale;
        for (size_t i : members) {
            const auto& l = lights[i];
            const float w = std::max(l.power, 1.0e-6f);
            weightedPos += l.worldPos * w;
            weightedColor += l.color * w;
            merged.power += w;
            merged.volume += l.volume;
            merged.intensity = std::max(merged.intensity, l.intensity);
            merged.castShadows = merged.castShadows || l.castShadows;
            if (l.maxRadius > 0.0f)
                merged.maxRadius = merged.maxRadius > 0.0f ? std::min(merged.maxRadius, l.maxRadius) : l.maxRadius;
        }
        merged.worldPos = weightedPos / merged.power;
        merged.color = weightedColor / merged.power;
        merged.intensity *= std::max(0.0f, circuit.intensity);
        merged.baseIntensity = merged.intensity;
        merged.flicker = circuit.flicker;
        merged.radius = 0.0f;
        merged.lobeCount = std::min<uint32_t>(uint32_t(circuit.lobes.size()), 4u);
        for (uint32_t i = 0; i < merged.lobeCount; ++i) {
            const glm::vec3 center = (circuit.lobes[i].boundsMin + circuit.lobes[i].boundsMax) * 0.5f;
            const glm::vec3 half = glm::max((circuit.lobes[i].boundsMax - circuit.lobes[i].boundsMin) * 0.5f,
                                            glm::vec3(0.0f));
            merged.lobeCenterOffset[i] = center - merged.worldPos;
            merged.lobeHalfExtent[i] = half;
            merged.boundsMin = glm::min(merged.boundsMin, circuit.lobes[i].boundsMin);
            merged.boundsMax = glm::max(merged.boundsMax, circuit.lobes[i].boundsMax);
            merged.extent = std::max(merged.extent, glm::length(half));
            float farthest = glm::length(center - merged.worldPos) + glm::length(half);
            merged.radius = std::max(merged.radius, farthest + 15.0f * merged.intensity);
        }
        applyEmissiveRadiusControls(merged);
        out.push_back(std::move(merged));
    }
    for (size_t i = 0; i < lights.size(); ++i) if (!claimed[i]) out.push_back(lights[i]);
    return out;
}

std::vector<uint8_t> mirrorMaterials(const std::vector<std::string>& palette) {
    std::vector<uint8_t> t(256, 0);
    auto& reg = MaterialRegistry::instance();
    for (size_t i = 1; i < palette.size() && i < 256; ++i) {
        const auto* md = palette[i].empty() ? nullptr : reg.getMaterial(palette[i]);
        t[i] = (md && md->isMirror) ? 1 : 0;
    }
    return t;
}

bool anyMirror(const std::vector<uint8_t>& table) {
    for (uint8_t v : table)
        if (v) return true;
    return false;
}

void mirrorFacesOfChunk(const BlockStore& store, glm::ivec3 chunk, const std::vector<uint8_t>& table, MirrorFaces& acc,
                        const std::function<uint8_t(glm::ivec3)>* outside) {
    if (table.size() < 256) return;
    const glm::ivec3 dim = store.dim(), nb = dim / 8;
    const glm::ivec3 base = chunk * dim;   // world voxel of the store's voxel 0
    auto matAt = [&](glm::ivec3 p) -> uint8_t {   // store voxel p (may lie outside the store)
        if (store.in(p)) return store.at(p);
        return outside ? (*outside)(base + p) : uint8_t(0);
    };
    for (int bx = 0; bx < nb.x; ++bx)
        for (int by = 0; by < nb.y; ++by)
            for (int bz = 0; bz < nb.z; ++bz) {
                const glm::ivec3 b(bx, by, bz);
                uint8_t m = 0;
                if (store.uniformBlock(b, m)) {
                    if (!table[m]) continue;
                } else {
                    const uint8_t* mats = store.detailedMaterials(b);
                    bool any = false;
                    for (int i = 0; i < 512 && !any; ++i) any = table[mats[i]] != 0;
                    if (!any) continue;
                }
                for (int i = 0; i < 512; ++i) {
                    const glm::ivec3 p = b * 8 + glm::ivec3(i >> 6, (i >> 3) & 7, i & 7);
                    if (!table[store.at(p)]) continue;
                    for (int axis = 0; axis < 3; ++axis)
                        for (int dir : {-1, 1}) {
                            glm::ivec3 q = p;
                            q[axis] += dir;
                            if (matAt(q) != 0) continue;   // hidden: any solid neighbour (the mesher's rule)
                            const int k = 2 * axis + (dir > 0);
                            glm::dvec3 c = (glm::dvec3(base + p) + 0.5) / 8.0;
                            c[axis] += 0.5 * dir / 8.0;   // the face's centre
                            ++acc.count[k];
                            acc.sum[k] += c;
                        }
                }
            }
}

bool mirrorPlane(const MirrorFaces& acc, glm::vec3& point, glm::vec3& normal) {
    int best = -1;
    for (int k = 0; k < 6; ++k)
        if (acc.count[k] > 0 && (best < 0 || acc.count[k] > acc.count[best])) best = k;
    if (best < 0) return false;
    normal = glm::vec3(0.0f);
    normal[best / 2] = (best & 1) ? 1.0f : -1.0f;
    point = glm::vec3(acc.sum[best] / double(acc.count[best]));
    return true;
}

}  // namespace Phyxel::Core::VoxFound
