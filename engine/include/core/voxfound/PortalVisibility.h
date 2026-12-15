#pragma once

// Authored interior room/portal visibility for VoxFound fixed worlds. The
// renderer uses this conservative screen-space portal walk before its existing
// per-cluster frustum pass. Missing data and exterior cameras draw more, never
// less, so a ship cannot disappear when viewed from space.

#include <algorithm>
#include <cstddef>
#include <limits>
#include <queue>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace Phyxel::Core::VoxFound {

struct VisibilityRoom {
    std::string id;
    glm::vec3 lo{0.0f}, hi{0.0f};
};

struct VisibilityPortal {
    std::string a, b;
    glm::vec3 lo{0.0f}, hi{0.0f};
    bool open = true;
};

struct PortalVisibility {
    std::vector<VisibilityRoom> rooms;
    std::vector<VisibilityPortal> portals;

    bool empty() const { return rooms.empty() || portals.empty(); }

    int roomAt(const glm::vec3& p) const {
        constexpr float kEpsilon = 0.01f;
        for (size_t i = 0; i < rooms.size(); ++i)
            if (glm::all(glm::greaterThanEqual(p, rooms[i].lo - glm::vec3(kEpsilon))) &&
                glm::all(glm::lessThanEqual(p, rooms[i].hi + glm::vec3(kEpsilon))))
                return int(i);
        return -1;
    }

    // Returns one byte per room. An exterior camera returns every room.
    std::vector<char> visibleRooms(const glm::vec3& camera, const glm::mat4& viewProjection,
                                   size_t maxDepth = std::numeric_limits<size_t>::max()) const {
        std::vector<char> visible(rooms.size(), 0);
        const int start = roomAt(camera);
        if (start < 0 || empty()) {
            std::fill(visible.begin(), visible.end(), 1);
            return visible;
        }
        struct Rect { float x0 = -1.0f, y0 = -1.0f, x1 = 1.0f, y1 = 1.0f; };
        struct Step { int room; Rect clip; size_t depth; };
        std::queue<Step> pending;
        std::vector<char> traversed(portals.size() * 2, 0);
        pending.push({start, {}, 0});
        visible[size_t(start)] = 1;

        auto portalRect = [&](const VisibilityPortal& p, Rect& out) {
            float x0 = std::numeric_limits<float>::infinity();
            float y0 = x0, x1 = -x0, y1 = -x0;
            bool inFront = false, behind = false;
            for (int bits = 0; bits < 8; ++bits) {
                const glm::vec3 q((bits & 1) ? p.hi.x : p.lo.x,
                                  (bits & 2) ? p.hi.y : p.lo.y,
                                  (bits & 4) ? p.hi.z : p.lo.z);
                const glm::vec4 h = viewProjection * glm::vec4(q, 1.0f);
                if (h.w <= 1e-4f) { behind = true; continue; }
                inFront = true;
                const glm::vec2 ndc = glm::vec2(h) / h.w;
                x0 = std::min(x0, ndc.x); y0 = std::min(y0, ndc.y);
                x1 = std::max(x1, ndc.x); y1 = std::max(y1, ndc.y);
            }
            if (!inFront) return false;
            // Near-plane crossings are kept conservatively as full screen.
            out = behind ? Rect{} : Rect{x0, y0, x1, y1};
            return out.x1 >= -1.0f && out.x0 <= 1.0f && out.y1 >= -1.0f && out.y0 <= 1.0f;
        };
        auto intersect = [](const Rect& a, const Rect& b, Rect& out) {
            out = {std::max(a.x0, b.x0), std::max(a.y0, b.y0),
                   std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
            return out.x0 <= out.x1 && out.y0 <= out.y1;
        };

        while (!pending.empty()) {
            const Step s = pending.front();
            pending.pop();
            if (s.depth >= maxDepth) continue;
            for (size_t pi = 0; pi < portals.size(); ++pi) {
                const auto& p = portals[pi];
                if (!p.open) continue;
                const std::string& here = rooms[size_t(s.room)].id;
                const bool forward = p.a == here;
                const std::string* nextId = forward ? &p.b : p.b == here ? &p.a : nullptr;
                if (!nextId) continue;
                const auto nextIt = std::find_if(rooms.begin(), rooms.end(),
                                                 [&](const VisibilityRoom& r) { return r.id == *nextId; });
                if (nextIt == rooms.end()) continue;
                const int next = int(std::distance(rooms.begin(), nextIt));
                Rect aperture, clipped;
                if (!portalRect(p, aperture) || !intersect(s.clip, aperture, clipped)) continue;
                const size_t edge = pi * 2 + (forward ? 0u : 1u);
                if (traversed[edge]) continue;
                traversed[edge] = 1;
                visible[size_t(next)] = 1;
                pending.push({next, clipped, s.depth + 1});
            }
        }
        return visible;
    }

    bool clusterVisible(const glm::vec3& lo, const glm::vec3& hi,
                        const std::vector<char>& visible) const {
        bool belongsToRoom = false;
        for (size_t i = 0; i < rooms.size(); ++i) {
            const auto& r = rooms[i];
            const bool overlaps = glm::all(glm::greaterThanEqual(hi, r.lo)) &&
                                  glm::all(glm::lessThanEqual(lo, r.hi));
            if (!overlaps) continue;
            belongsToRoom = true;
            if (i < visible.size() && visible[i]) return true;
        }
        return !belongsToRoom;
    }
};

} // namespace Phyxel::Core::VoxFound
