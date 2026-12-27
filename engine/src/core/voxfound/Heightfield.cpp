#include "core/voxfound/Heightfield.h"

#include <algorithm>
#include <climits>
#include <memory>
#include <fstream>
#include <iterator>

namespace Phyxel::Core::VoxFound {
namespace fs = std::filesystem;

namespace {

std::string resolveFile(const std::string& name, const std::vector<fs::path>& baseDirs, fs::path& out) {
    std::error_code ec;
    const fs::path p(name);
    if (p.is_absolute()) {
        if (fs::is_regular_file(p, ec)) { out = p; return {}; }
        return "file not found: " + name;
    }
    std::string tried;
    for (const auto& b : baseDirs) {
        if (b.empty()) continue;
        if (fs::is_regular_file(b / p, ec)) { out = fs::absolute(b / p, ec).lexically_normal(); return {}; }
        tried += (tried.empty() ? "" : ", ") + (b / p).string();
    }
    return "file not found: " + name + (tried.empty() ? "" : " (tried " + tried + ")");
}

std::string extOf(const fs::path& p) {
    std::string e = p.extension().string();
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return e;
}

std::string readBytes(const fs::path& p, std::vector<unsigned char>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return "cannot open " + p.string();
    out.assign(std::istreambuf_iterator<char>(f), {});
    return {};
}

std::string readJsonArray(const fs::path& p, nlohmann::json& out) {
    std::ifstream f(p);
    if (!f) return "cannot open " + p.string();
    try { out = nlohmann::json::parse(f); } catch (const std::exception& e) { return p.string() + ": " + e.what(); }
    if (!out.is_array()) return p.string() + ": not a JSON array";
    return {};
}

}  // namespace

bool heightfieldVoxelBox(const HeightfieldSpec& s, glm::ivec3& lo, glm::ivec3& hi) {
    int32_t topMax = HeightfieldSpec::kNoColumn;
    for (int32_t t : s.tops) if (t != HeightfieldSpec::kNoColumn) topMax = std::max(topMax, t);
    if (topMax == HeightfieldSpec::kNoColumn) return false;
    lo = glm::ivec3(s.origin.x, s.baseY, s.origin.y);
    hi = glm::ivec3(s.origin.x + s.w * s.cell - 1, std::max(s.baseY, topMax + s.clearAbove) - 1,
                    s.origin.y + s.d * s.cell - 1);
    return true;
}

std::string parseHeightfield(const nlohmann::json& j, const std::vector<fs::path>& baseDirs, HeightfieldSpec& s) {
    s = HeightfieldSpec{};
    if (!j.is_object()) return "heightfield: not an object";
    if (j.value("units", std::string()) != "voxel")
        return "heightfield: \"units\": \"voxel\" is required (every coordinate is in 1/8 m voxels)";
    auto intField = [&](const nlohmann::json& o, const char* key, int& v, bool required) -> std::string {
        if (!o.contains(key)) return required ? std::string("heightfield: missing ") + key : std::string();
        if (!o[key].is_number_integer()) return std::string("heightfield: ") + key + " must be an integer";
        v = o[key].get<int>();
        return {};
    };
    if (!j.contains("origin") || !j["origin"].is_object()) return "heightfield: missing origin {x, z}";
    std::string e;
    if (!(e = intField(j["origin"], "x", s.origin.x, true)).empty()) return e + " (origin)";
    if (!(e = intField(j["origin"], "z", s.origin.y, true)).empty()) return e + " (origin)";
    if (!j.contains("size") || !j["size"].is_array() || j["size"].size() != 2 || !j["size"][0].is_number_integer() ||
        !j["size"][1].is_number_integer())
        return "heightfield: size must be [w, d] (samples)";
    s.w = j["size"][0].get<int>();
    s.d = j["size"][1].get<int>();
    if (s.w <= 0 || s.d <= 0) return "heightfield: size must be positive";
    if (uint64_t(s.w) * uint64_t(s.d) > kHeightfieldMaxSamples) return "heightfield: more than 4096 x 4096 samples";
    if (!(e = intField(j, "cell", s.cell, false)).empty()) return e;
    if (s.cell < 1 || s.cell > 64) return "heightfield: cell must be 1..64 voxels";
    if (!(e = intField(j, "base_y", s.baseY, true)).empty()) return e;
    int scale = 1, offset = 0;
    if (!(e = intField(j, "height_scale", scale, false)).empty()) return e;
    if (!(e = intField(j, "height_offset", offset, false)).empty()) return e;
    if (scale < 1) return "heightfield: height_scale must be >= 1";
    if (!(e = intField(j, "clear_above", s.clearAbove, false)).empty()) return e;
    if (s.clearAbove < 0 || s.clearAbove > 4096) return "heightfield: clear_above must be 0..4096";
    const size_t n = size_t(s.w) * size_t(s.d);

    // heights
    const bool inlineH = j.contains("heights"), fileH = j.contains("heights_file");
    if (inlineH == fileH) return "heightfield: give exactly one of heights / heights_file";
    s.tops.assign(n, HeightfieldSpec::kNoColumn);
    auto fromJsonArray = [&](const nlohmann::json& a, const std::string& what) -> std::string {
        if (!a.is_array() || a.size() != n)
            return "heightfield: " + what + " must hold w*d = " + std::to_string(n) + " values (has " +
                   std::to_string(a.is_array() ? a.size() : 0) + ")";
        for (size_t i = 0; i < n; ++i) {
            if (a[i].is_null()) continue;
            if (!a[i].is_number_integer()) return "heightfield: " + what + "[" + std::to_string(i) + "] is not an integer";
            s.tops[i] = int32_t(offset + int64_t(a[i].get<int64_t>()) * scale);
        }
        return {};
    };
    if (inlineH) {
        if (!(e = fromJsonArray(j["heights"], "heights")).empty()) return e;
    } else {
        if (!j["heights_file"].is_string()) return "heightfield: heights_file must be a path";
        fs::path p;
        if (!(e = resolveFile(j["heights_file"].get<std::string>(), baseDirs, p)).empty()) return "heightfield: " + e;
        s.sources.push_back(p.string());
        const std::string x = extOf(p);
        if (x == ".json") {
            nlohmann::json a;
            if (!(e = readJsonArray(p, a)).empty()) return "heightfield: " + e;
            if (!(e = fromJsonArray(a, "heights_file")).empty()) return e;
        } else if (x == ".r16" || x == ".raw") {
            std::vector<unsigned char> b;
            if (!(e = readBytes(p, b)).empty()) return "heightfield: " + e;
            if (b.size() != n * 2)
                return "heightfield: " + p.filename().string() + " holds " + std::to_string(b.size()) +
                       " bytes; w*d uint16 = " + std::to_string(n * 2);
            int noData = 65535;
            if (!(e = intField(j, "no_data", noData, false)).empty()) return e;
            for (size_t i = 0; i < n; ++i) {
                const int v = int(b[2 * i]) | (int(b[2 * i + 1]) << 8);
                if (v != noData) s.tops[i] = int32_t(offset + int64_t(v) * scale);
            }
        } else {
            return "heightfield: heights_file must be .json, .r16 or .raw (got " + x + ")";
        }
    }

    // layers + fill
    if (j.contains("layers")) {
        if (!j["layers"].is_array()) return "heightfield: layers must be an array";
        for (const auto& l : j["layers"]) {
            if (!l.is_object() || !l.contains("material") || !l["material"].is_string())
                return "heightfield: every layer needs a material";
            HeightfieldSpec::Layer L{l["material"].get<std::string>(), l.value("depth", 1)};
            if (L.depth < 1) return "heightfield: layer depth must be >= 1 (" + L.material + ")";
            s.layers.push_back(L);
        }
    }
    s.fill = j.value("fill", s.layers.empty() ? std::string("Stone") : s.layers.back().material);

    // material map
    if (j.contains("material_palette")) {
        if (!j["material_palette"].is_array()) return "heightfield: material_palette must be an array of names";
        for (const auto& m : j["material_palette"]) {
            if (!m.is_string()) return "heightfield: material_palette must be an array of names";
            s.palette.push_back(m.get<std::string>());
        }
        if (s.palette.size() > 255) return "heightfield: material_palette holds at most 255 names";
    }
    const bool inlineM = j.contains("material_map"), fileM = j.contains("material_map_file");
    if (inlineM && fileM) return "heightfield: give at most one of material_map / material_map_file";
    if ((inlineM || fileM) && s.palette.empty()) return "heightfield: a material map needs material_palette";
    auto mapFromJson = [&](const nlohmann::json& a) -> std::string {
        if (!a.is_array() || a.size() != n)
            return "heightfield: material map must hold w*d = " + std::to_string(n) + " values";
        s.materialMap.resize(n);
        for (size_t i = 0; i < n; ++i) {
            if (!a[i].is_number_integer()) return "heightfield: material map[" + std::to_string(i) + "] is not an integer";
            const int v = a[i].get<int>();
            if (v < 0 || v > int(s.palette.size()))
                return "heightfield: material map[" + std::to_string(i) + "] = " + std::to_string(v) +
                       " is outside 0.." + std::to_string(s.palette.size());
            s.materialMap[i] = uint8_t(v);
        }
        return {};
    };
    if (inlineM) {
        if (!(e = mapFromJson(j["material_map"])).empty()) return e;
    } else if (fileM) {
        if (!j["material_map_file"].is_string()) return "heightfield: material_map_file must be a path";
        fs::path p;
        if (!(e = resolveFile(j["material_map_file"].get<std::string>(), baseDirs, p)).empty()) return "heightfield: " + e;
        s.sources.push_back(p.string());
        const std::string x = extOf(p);
        if (x == ".json") {
            nlohmann::json a;
            if (!(e = readJsonArray(p, a)).empty()) return "heightfield: " + e;
            if (!(e = mapFromJson(a)).empty()) return e;
        } else if (x == ".r8") {
            std::vector<unsigned char> b;
            if (!(e = readBytes(p, b)).empty()) return "heightfield: " + e;
            if (b.size() != n)
                return "heightfield: " + p.filename().string() + " holds " + std::to_string(b.size()) +
                       " bytes; w*d = " + std::to_string(n);
            s.materialMap.assign(b.begin(), b.end());
            for (size_t i = 0; i < n; ++i)
                if (s.materialMap[i] > s.palette.size())
                    return "heightfield: material map[" + std::to_string(i) + "] = " + std::to_string(s.materialMap[i]) +
                           " is outside 0.." + std::to_string(s.palette.size());
        } else {
            return "heightfield: material_map_file must be .json or .r8 (got " + x + ")";
        }
    }
    if (heightfieldCellCount(s) > kHeightfieldMaxVolume)
        return "heightfield: writes " + std::to_string(heightfieldCellCount(s)) +
               " cells, over the 8,589,934,592 limit - raise base_y or split it into several entries";
    return {};
}

uint64_t heightfieldCellCount(const HeightfieldSpec& s) {
    uint64_t per = 0;
    for (int32_t t : s.tops) {
        if (t == HeightfieldSpec::kNoColumn) continue;
        per += uint64_t(std::max<int64_t>(0, int64_t(t) - s.baseY)) + uint64_t(s.clearAbove);
    }
    return per * uint64_t(s.cell) * uint64_t(s.cell);
}

std::string heightfieldCells(const HeightfieldSpec& s, const HeightfieldMaterialFn& material,
                             const std::function<void(glm::ivec3, uint8_t)>& emit) {
    std::vector<uint8_t> layerIdx, paletteIdx;
    std::string err;
    auto resolve = [&](const std::string& name, std::vector<uint8_t>& into) -> bool {
        const int m = material(name, &err);
        if (m <= 0 || m > 255) {
            err = "heightfield: material '" + name + "': " + (err.empty() ? std::string("unknown") : err);
            return false;
        }
        into.push_back(uint8_t(m));
        return true;
    };
    for (const auto& l : s.layers) if (!resolve(l.material, layerIdx)) return err;
    std::vector<uint8_t> fillIdx;
    if (!resolve(s.fill, fillIdx)) return err;
    for (const auto& p : s.palette) if (!resolve(p, paletteIdx)) return err;
    const int topDepth = s.layers.empty() ? 1 : s.layers.front().depth;

    for (int j = 0; j < s.d; ++j)
        for (int i = 0; i < s.w; ++i) {
            const size_t k = size_t(j) * size_t(s.w) + size_t(i);
            const int32_t top = s.tops[k];
            if (top == HeightfieldSpec::kNoColumn) continue;
            const uint8_t over = s.materialMap.empty() ? 0 : s.materialMap[k];
            for (int cx = 0; cx < s.cell; ++cx)
                for (int cz = 0; cz < s.cell; ++cz) {
                    const int x = s.origin.x + i * s.cell + cx, z = s.origin.y + j * s.cell + cz;
                    for (int64_t y = s.baseY; y < top; ++y) {
                        const int64_t depth = int64_t(top) - 1 - y;   // 0 = the surface voxel
                        uint8_t m = fillIdx[0];
                        if (over && depth < topDepth) {
                            m = paletteIdx[over - 1];
                        } else {
                            int64_t acc = 0;
                            for (size_t L = 0; L < s.layers.size(); ++L) {
                                acc += s.layers[L].depth;
                                if (depth < acc) { m = layerIdx[L]; break; }
                            }
                        }
                        emit({x, int(y), z}, m);
                    }
                    for (int a = 0; a < s.clearAbove; ++a) emit({x, top + a, z}, 0);
                }
        }
    return {};
}

namespace {
int hfFloorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
}

std::string heightfieldField(const HeightfieldSpec& s, const HeightfieldMaterialFn& material, HeightfieldField& out) {
    struct State {
        HeightfieldSpec spec;
        std::vector<uint8_t> layerIdx, paletteIdx;
        uint8_t fill = 0;
        int topDepth = 1, band = 1;
        glm::ivec2 fpLo{0};          // 8x8 footprint grid covering the field (min corner, in footprints)
        int fw = 0, fd = 0;
        std::vector<int32_t> minTop, maxTop;   // per footprint: min column top / max top + clear_above
        std::vector<uint8_t> full;   // every one of its 64 columns has a column
    };
    auto st = std::make_shared<State>();
    st->spec = s;
    std::string err;
    auto resolve = [&](const std::string& name, std::vector<uint8_t>& into) -> bool {
        const int m = material(name, &err);
        if (m <= 0 || m >= kHeightfieldKeep) {
            err = "heightfield: material '" + name + "': " + (err.empty() ? std::string("unknown") : err);
            return false;
        }
        into.push_back(uint8_t(m));
        return true;
    };
    for (const auto& l : s.layers) if (!resolve(l.material, st->layerIdx)) return err;
    std::vector<uint8_t> fillIdx;
    if (!resolve(s.fill, fillIdx)) return err;
    st->fill = fillIdx[0];
    for (const auto& p : s.palette) if (!resolve(p, st->paletteIdx)) return err;
    st->topDepth = s.layers.empty() ? 1 : s.layers.front().depth;
    int layersDepth = 0;
    for (const auto& l : s.layers) layersDepth += l.depth;
    st->band = std::max(layersDepth, st->topDepth);

    auto topAt = [](const HeightfieldSpec& sp, int x, int z, size_t* kOut) -> int32_t {
        const int i = hfFloorDiv(x - sp.origin.x, sp.cell), j = hfFloorDiv(z - sp.origin.y, sp.cell);
        if (i < 0 || j < 0 || i >= sp.w || j >= sp.d) return HeightfieldSpec::kNoColumn;
        const size_t k = size_t(j) * size_t(sp.w) + size_t(i);
        if (kOut) *kOut = k;
        return sp.tops[k];
    };
    // Footprint stats over the field's x/z extent, aligned to the world's 8-voxel block grid.
    const int x0 = s.origin.x, z0 = s.origin.y, x1 = s.origin.x + s.w * s.cell - 1, z1 = s.origin.y + s.d * s.cell - 1;
    st->fpLo = {hfFloorDiv(x0, 8), hfFloorDiv(z0, 8)};
    st->fw = hfFloorDiv(x1, 8) - st->fpLo.x + 1;
    st->fd = hfFloorDiv(z1, 8) - st->fpLo.y + 1;
    const size_t nf = size_t(st->fw) * size_t(st->fd);
    st->minTop.assign(nf, INT32_MAX);
    st->maxTop.assign(nf, INT32_MIN);
    st->full.assign(nf, 1);
    for (int fz = 0; fz < st->fd; ++fz)
        for (int fx = 0; fx < st->fw; ++fx) {
            const size_t f = size_t(fz) * size_t(st->fw) + size_t(fx);
            for (int dz = 0; dz < 8; ++dz)
                for (int dx = 0; dx < 8; ++dx) {
                    const int32_t t = topAt(s, (st->fpLo.x + fx) * 8 + dx, (st->fpLo.y + fz) * 8 + dz, nullptr);
                    if (t == HeightfieldSpec::kNoColumn) { st->full[f] = 0; continue; }
                    st->minTop[f] = std::min(st->minTop[f], t);
                    st->maxTop[f] = std::max(st->maxTop[f], t + s.clearAbove);
                }
        }

    out.voxel = [st, topAt](glm::ivec3 p) -> uint8_t {
        const auto& sp = st->spec;
        size_t k = 0;
        const int32_t top = topAt(sp, p.x, p.z, &k);
        if (top == HeightfieldSpec::kNoColumn || p.y < sp.baseY) return uint8_t(kHeightfieldKeep);
        if (p.y >= top) return int64_t(p.y) < int64_t(top) + sp.clearAbove ? uint8_t(0) : uint8_t(kHeightfieldKeep);
        const int64_t depth = int64_t(top) - 1 - p.y;
        const uint8_t over = sp.materialMap.empty() ? 0 : sp.materialMap[k];
        if (over && depth < st->topDepth) return st->paletteIdx[over - 1];
        int64_t acc = 0;
        for (size_t L = 0; L < sp.layers.size(); ++L) {
            acc += sp.layers[L].depth;
            if (depth < acc) return st->layerIdx[L];
        }
        return st->fill;
    };
    out.block = [st](glm::ivec3 b) -> int {
        const int fx = hfFloorDiv(b.x, 8) - st->fpLo.x, fz = hfFloorDiv(b.z, 8) - st->fpLo.y;
        if (fx < 0 || fz < 0 || fx >= st->fw || fz >= st->fd) return kHeightfieldKeep;
        const size_t f = size_t(fz) * size_t(st->fw) + size_t(fx);
        if (st->maxTop[f] == INT32_MIN) return kHeightfieldKeep;   // no column in this footprint
        const int y0 = b.y, y1 = b.y + 7;
        if (y1 < st->spec.baseY || y0 >= st->maxTop[f]) return kHeightfieldKeep;
        // whole block = fill: every column present, block above base, and its top voxel at least `band` below the
        // shallowest surface (depth of y1 = top - 1 - y1 >= band for every column)
        if (st->full[f] && y0 >= st->spec.baseY && int64_t(y1) + 1 + st->band <= int64_t(st->minTop[f]))
            return st->fill;
        return -1;
    };
    return {};
}

}  // namespace Phyxel::Core::VoxFound
