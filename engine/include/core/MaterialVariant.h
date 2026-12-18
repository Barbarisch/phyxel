#pragma once
// Material VARIANTS: a material name with modifiers, "<base>#<modifier>[#<modifier>...]". The variant IS its base
// material (textures, physics, transparency, emission, sounds) with two authorable differences:
//
//   #hide=<dirs>   these faces of its voxels are never drawn            (dirs: +x -x +y -y +z -z, comma separated, or all)
//   #show=<dirs>   only these faces are drawn (the complement is hidden)
//   #nocollide     its voxels do not collide (render-only: bodies, characters and navigation pass through)
//
// Purpose (feedback 2026-12-16, one-sided interior surfaces): an interior wall voxelized from a one-sided mesh is drawn
// from the room side only (Stone#show=+x) and is not a slab from outside; an invisible collision shell is
// "Stone#hide=all"; render-only trim is "#nocollide". Hidden faces still hide their neighbours' faces (the voxel is
// solid), still cast shadows and still block light: only the drawn face is dropped (voxfound_face*.vert).
//
// A variant needs no registry entry and no texture layers: MaterialRegistry resolves an unknown "#" name to its base,
// so every lookup by name keeps working on any thread. Each distinct variant used in a region takes one slot of that
// region's 256-material palette. A malformed modifier makes the name unknown (it fails loudly where it is used).
// Face ids follow MaterialRegistry: 0 +Z, 1 -Z, 2 +X, 3 -X, 4 +Y, 5 -Y. Header-only (MaterialVariant tests).

#include <cstdint>
#include <string>

namespace Phyxel {

struct MaterialVariant {
    std::string base;          ///< the material it is (the whole name when it has no modifiers)
    uint8_t hiddenFaces = 0;   ///< bit f = face id f is not drawn
    bool noCollide = false;
    bool isVariant = false;    ///< the name carried at least one modifier
    std::string error;         ///< non-empty: malformed, the name is not a material
};

inline int materialVariantFaceId(const std::string& dir) {
    if (dir == "+z") return 0;
    if (dir == "-z") return 1;
    if (dir == "+x") return 2;
    if (dir == "-x") return 3;
    if (dir == "+y") return 4;
    if (dir == "-y") return 5;
    return -1;
}

inline MaterialVariant parseMaterialVariant(const std::string& name) {
    MaterialVariant v;
    const size_t hash = name.find('#');
    v.base = name.substr(0, hash);
    if (hash == std::string::npos) return v;
    v.isVariant = true;
    if (v.base.empty()) {
        v.error = "material variant '" + name + "' has no base material";
        return v;
    }
    auto faces = [&](const std::string& list, uint8_t& mask) {
        if (list == "all") {
            mask = 0x3F;
            return true;
        }
        mask = 0;
        size_t at = 0;
        while (at <= list.size()) {
            const size_t comma = list.find(',', at);
            const std::string d = list.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
            const int f = materialVariantFaceId(d);
            if (f < 0) {
                v.error = "material variant '" + name + "': unknown face '" + d + "' (use +x -x +y -y +z -z or all)";
                return false;
            }
            mask |= uint8_t(1u << f);
            if (comma == std::string::npos) break;
            at = comma + 1;
        }
        return true;
    };
    bool hide = false, show = false;
    size_t at = hash + 1;
    while (true) {
        const size_t next = name.find('#', at);
        const std::string mod = name.substr(at, next == std::string::npos ? std::string::npos : next - at);
        uint8_t mask = 0;
        if (mod == "nocollide") {
            v.noCollide = true;
        } else if (mod.rfind("hide=", 0) == 0 && !hide && !show) {
            if (!faces(mod.substr(5), mask)) return v;
            v.hiddenFaces = mask;
            hide = true;
        } else if (mod.rfind("show=", 0) == 0 && !hide && !show) {
            if (!faces(mod.substr(5), mask)) return v;
            v.hiddenFaces = uint8_t(~mask & 0x3F);
            show = true;
        } else {
            v.error = "material variant '" + name + "': unknown or repeated modifier '" + mod +
                      "' (use hide=<faces>, show=<faces> or nocollide; hide and show are exclusive)";
            return v;
        }
        if (next == std::string::npos) break;
        at = next + 1;
    }
    return v;
}

// The one palette spelling of a variant, its hidden faces limited to `exposedFaces` (bit f = face f can be seen:
// its neighbour is not an opaque solid). A hidden bit on a covered face changes nothing on screen, and "Stone#show=+x"
// / "Stone#hide=-x,-y,+y,-z,+z" are the same variant, yet each distinct name took one of the switched world's 256
// palette slots (feedback 2026-12-17: an authored one-sided interior hit "palette full (256)"). Normalizing before the
// palette lookup gives one slot per mask that matters; a variant left hiding nothing is the plain base material.
// A face that becomes exposed later (its neighbour broken) is drawn, as an ordinary voxel's would be.
// Malformed names are returned unchanged (the palette lookup reports them).
inline std::string normalizeMaterialVariant(const std::string& name, uint8_t exposedFaces = 0x3F) {
    if (name.find('#') == std::string::npos) return name;
    const MaterialVariant v = parseMaterialVariant(name);
    if (!v.error.empty()) return name;
    // hide=all (an invisible collision shell) stays whole: its inside must not appear when a break exposes it.
    const uint8_t hidden = v.hiddenFaces == 0x3F ? uint8_t(0x3F) : uint8_t(v.hiddenFaces & exposedFaces & 0x3F);
    std::string out = v.base;
    if (hidden == 0x3F) {
        out += "#hide=all";
    } else if (hidden) {
        static const char* kFace[6] = {"+z", "-z", "+x", "-x", "+y", "-y"};
        out += "#hide=";
        bool first = true;
        for (int f = 0; f < 6; ++f)
            if (hidden & (1u << f)) {
                if (!first) out += ',';
                out += kFace[f];
                first = false;
            }
    }
    if (v.noCollide) out += "#nocollide";
    return out;
}

}  // namespace Phyxel
