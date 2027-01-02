#include "ui/CharacterPreview.h"

#include "core/AssetManager.h"
#include "graphics/AnimationSystem.h"
#include "ui/HudDataContext.h"
#include "ui/UIRenderer.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>

namespace Phyxel {
namespace UI {

namespace {

struct Preview {
    std::string id, anim, animResolved, clipWanted, entity;
    std::vector<PreviewAttachment> attachments;   // an entity preview's carried items (refreshed each redraw)
    float yawDeg = 0.0f, pitchDeg = 5.0f, fovDeg = 30.0f, zoom = 1.0f, spinDegPerSec = 0.0f, speed = 1.0f;
    glm::vec3 light = glm::normalize(glm::vec3(-0.4f, 0.8f, 0.6f));
    glm::vec4 background{0.0f, 0.0f, 0.0f, 0.0f};
    int width = 256, height = 384;

    bool loaded = false;
    Skeleton skeleton;
    std::vector<AnimationClip> clips;
    VoxelModel model;
    int clipIndex = -1;
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};
    float time = 0.0f;

    // streaming texture
    int texture = -1, texW = 0, texH = 0;
    std::chrono::steady_clock::time_point last{};
    bool haveLast = false;
    std::vector<unsigned char> pixels;
    std::vector<float> depth;
    float lastDrawMs = 0.0f;
    uint64_t frames = 0;
};

struct Registry {
    std::mutex m;
    std::map<std::string, std::unique_ptr<Preview>> previews;
    HudDataContext* hud = nullptr;
    UIRenderer* renderer = nullptr;
    PreviewSourceResolver source;
};
Registry& reg() { static Registry r; return r; }

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

int pickClip(const std::vector<AnimationClip>& clips, const std::string& wanted) {
    if (clips.empty()) return -1;
    const std::string w = lower(wanted);
    if (w.empty()) return -1;
    for (size_t i = 0; i < clips.size(); ++i) if (lower(clips[i].name) == w) return (int)i;
    for (size_t i = 0; i < clips.size(); ++i) if (lower(clips[i].name).find(w) != std::string::npos) return (int)i;
    return -1;
}

void restPose(Skeleton& s) {
    for (auto& b : s.bones) { b.currentPosition = b.localPosition; b.currentRotation = b.localRotation; b.currentScale = b.localScale; }
}

// Pose the skeleton at p.time (rest pose without a clip).
void pose(Preview& p) {
    AnimationSystem sys;
    if (p.clipIndex >= 0) {
        restPose(p.skeleton);
        sys.updateAnimation(p.skeleton, p.clips[p.clipIndex], p.time, true);
    } else {
        restPose(p.skeleton);
    }
    sys.updateGlobalTransforms(p.skeleton);
}

glm::mat4 boxMatrix(const Skeleton& s, const BoneShape& b) {
    const glm::mat4 bone = (b.boneId >= 0 && b.boneId < (int)s.bones.size()) ? s.bones[b.boneId].globalTransform
                                                                               : glm::mat4(1.0f);
    return glm::scale(glm::translate(bone, b.offset), b.size);
}

bool loadRig(Preview& p, std::string* err) {
    const std::string path = Core::AssetManager::instance().resolveProjectRelative(p.anim);
    Skeleton sk;
    std::vector<AnimationClip> cl;
    VoxelModel vm;
    AnimationSystem sys;
    if (p.anim.empty() || !sys.loadFromFile(path, sk, cl, vm) || vm.shapes.empty()) {
        if (err) *err = "set_character_preview: cannot load a voxel rig from '" + p.anim + "'";
        return false;
    }
    p.skeleton = std::move(sk);
    p.clips = std::move(cl);
    p.model = std::move(vm);
    p.animResolved = path;
    p.loaded = true;
    p.time = 0.0f;
    // framing box: the rest pose (stable, so a clip's swing does not re-zoom the camera)
    restPose(p.skeleton);
    sys.updateGlobalTransforms(p.skeleton);
    glm::vec3 lo(1e9f), hi(-1e9f);
    for (const auto& b : p.model.shapes) {
        const glm::mat4 m = boxMatrix(p.skeleton, b);
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 q((c & 1) ? 0.5f : -0.5f, (c & 2) ? 0.5f : -0.5f, (c & 4) ? 0.5f : -0.5f);
            const glm::vec3 w = glm::vec3(m * glm::vec4(q, 1.0f));
            lo = glm::min(lo, w); hi = glm::max(hi, w);
        }
    }
    p.boundsMin = lo; p.boundsMax = hi;
    p.clipIndex = pickClip(p.clips, p.clipWanted);
    return true;
}

bool readVec(const nlohmann::json& j, size_t n, float* out) {
    if (!j.is_array() || j.size() < n) return false;
    for (size_t i = 0; i < n; ++i) { if (!j[i].is_number()) return false; out[i] = j[i].get<float>(); }
    return true;
}

bool applySpec(Preview& p, const nlohmann::json& spec, std::string* err) {
    if (!spec.is_object()) { if (err) *err = "set_character_preview: the spec must be an object"; return false; }
    auto num = [&](const char* k, float& v) -> bool {
        if (!spec.contains(k)) return true;
        if (!spec[k].is_number()) { if (err) *err = std::string("set_character_preview: '") + k + "' must be a number"; return false; }
        v = spec[k].get<float>();
        return true;
    };
    if (!num("yaw", p.yawDeg) || !num("pitch", p.pitchDeg) || !num("fov", p.fovDeg) || !num("zoom", p.zoom) ||
        !num("spin", p.spinDegPerSec) || !num("speed", p.speed))
        return false;
    p.fovDeg = std::clamp(p.fovDeg, 5.0f, 90.0f);
    p.zoom = std::clamp(p.zoom, 0.1f, 10.0f);
    if (spec.contains("light")) {
        float l[3];
        if (!readVec(spec["light"], 3, l) || (l[0] == 0 && l[1] == 0 && l[2] == 0)) { if (err) *err = "set_character_preview: 'light' must be [x, y, z]"; return false; }
        p.light = glm::normalize(glm::vec3(l[0], l[1], l[2]));
    }
    if (spec.contains("background")) {
        float b[4];
        if (!readVec(spec["background"], 4, b)) { if (err) *err = "set_character_preview: 'background' must be [r, g, b, a]"; return false; }
        p.background = {b[0], b[1], b[2], b[3]};
    }
    if (spec.contains("resolution")) {
        float r[2];
        if (!readVec(spec["resolution"], 2, r) || r[0] < 16 || r[1] < 16 || r[0] > 1024 || r[1] > 1024) {
            if (err) *err = "set_character_preview: 'resolution' must be [w, h], 16..1024";
            return false;
        }
        p.width = (int)r[0]; p.height = (int)r[1];
    }
    if (spec.contains("entity")) {
        if (!spec["entity"].is_string()) { if (err) *err = "set_character_preview: 'entity' must be a string"; return false; }
        p.entity = spec["entity"].get<std::string>();
    }
    const bool newAnim = spec.contains("anim") && spec["anim"].is_string() && spec["anim"].get<std::string>() != p.anim;
    if (spec.contains("clip")) {
        if (!spec["clip"].is_string()) { if (err) *err = "set_character_preview: 'clip' must be a string"; return false; }
        p.clipWanted = spec["clip"].get<std::string>();
    }
    if (!newAnim && !p.loaded && p.anim.empty() && !p.entity.empty()) return true;   // the live actor supplies the rig
    if (newAnim || !p.loaded) {
        const std::string prev = p.anim;
        if (newAnim) p.anim = spec["anim"].get<std::string>();
        if (!loadRig(p, err)) { p.anim = prev; return false; }
    } else if (spec.contains("clip")) {
        p.clipIndex = pickClip(p.clips, p.clipWanted);
        p.time = 0.0f;
    }
    return true;
}

// The CPU rasterizer: every box's 6 faces as 12 triangles, back faces culled, z-buffered, flat Lambert + ambient.
void draw(Preview& p, int W, int H, std::vector<unsigned char>& rgba) {
    const auto t0 = std::chrono::steady_clock::now();
    rgba.assign((size_t)W * H * 4, 0);
    p.depth.assign((size_t)W * H, 1e30f);
    const auto bg = glm::clamp(p.background, glm::vec4(0.0f), glm::vec4(1.0f));
    for (size_t i = 0; i < (size_t)W * H; ++i) {
        rgba[i * 4 + 0] = (unsigned char)(bg.r * 255.0f + 0.5f);
        rgba[i * 4 + 1] = (unsigned char)(bg.g * 255.0f + 0.5f);
        rgba[i * 4 + 2] = (unsigned char)(bg.b * 255.0f + 0.5f);
        rgba[i * 4 + 3] = (unsigned char)(bg.a * 255.0f + 0.5f);
    }
    if (!p.loaded) return;
    pose(p);

    // camera: the character's face is model +Z; yaw 0 shows the face. The camera sits on +Z looking back.
    const glm::vec3 centre = 0.5f * (p.boundsMin + p.boundsMax);
    const glm::vec3 ext = p.boundsMax - p.boundsMin;
    const float aspect = (float)W / (float)H;
    const float halfFov = glm::radians(p.fovDeg) * 0.5f;
    const float fitH = 0.5f * ext.y * 1.1f / std::tan(halfFov);
    const float fitW = 0.5f * std::max(ext.x, ext.z) * 1.1f / (std::tan(halfFov) * aspect);
    const float dist = std::max(fitH, fitW) / p.zoom + 0.5f * std::max(ext.x, ext.z);
    const float pitch = glm::radians(p.pitchDeg);
    const glm::vec3 eye = centre + glm::vec3(0.0f, std::sin(pitch), std::cos(pitch)) * dist;
    const glm::mat4 view = glm::lookAt(eye, centre, glm::vec3(0, 1, 0));
    const glm::mat4 proj = glm::perspective(2.0f * halfFov, aspect, 0.05f, dist * 4.0f + 10.0f);
    const float yaw = glm::radians(p.yawDeg);
    const glm::mat4 turn = glm::translate(glm::mat4(1.0f), centre) *
                           glm::rotate(glm::mat4(1.0f), yaw, glm::vec3(0, 1, 0)) *
                           glm::translate(glm::mat4(1.0f), -centre);
    const glm::mat4 vp = proj * view;
    const glm::vec3 lightDir = p.light;   // light fixed to the camera frame: the preview reads the same at any yaw
    const glm::mat3 viewRot = glm::mat3(view);

    static const int kFace[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
    static const glm::vec3 kNormal[6] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
    // Every box to draw: the rig's, then each carried item's on its bone (translation + rotation of the bone frame).
    std::vector<std::pair<glm::mat4, glm::vec3>> drawBoxes;
    drawBoxes.reserve(p.model.shapes.size());
    for (const auto& b : p.model.shapes)
        drawBoxes.push_back({turn * boxMatrix(p.skeleton, b),
                             b.color.a > 0.0f ? glm::vec3(b.color) : glm::vec3(0.78f, 0.70f, 0.62f)});
    for (const auto& att : p.attachments) {
        if (att.bone < 0 || att.bone >= (int)p.skeleton.bones.size()) continue;
        const glm::mat4 g = p.skeleton.bones[att.bone].globalTransform;
        glm::mat4 boneRT(1.0f);
        for (int c = 0; c < 3; ++c) {
            const glm::vec3 axis(g[c]);
            const float len = glm::length(axis);
            boneRT[c] = glm::vec4(len > 1e-6f ? axis / len : glm::vec3(0.0f), 0.0f);
        }
        boneRT[3] = g[3];
        const glm::mat4 item = turn * boneRT * att.itemInBone;
        for (const auto& bx : att.boxes)
            drawBoxes.push_back({glm::scale(glm::translate(item, bx.center), bx.size), bx.color});
    }
    for (const auto& [m, col] : drawBoxes) {
        glm::vec4 clip[8];
        glm::vec3 world[8];
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 q((c & 1) ? 0.5f : -0.5f, (c & 2) ? 0.5f : -0.5f, (c & 4) ? 0.5f : -0.5f);
            world[c] = glm::vec3(m * glm::vec4(q, 1.0f));
            clip[c] = vp * glm::vec4(world[c], 1.0f);
        }
        for (int f = 0; f < 6; ++f) {
            const glm::vec3 n = glm::normalize(glm::mat3(m) * kNormal[f]);
            const glm::vec3 toEye = eye - world[kFace[f][0]];
            if (glm::dot(n, toEye) <= 0.0f) continue;   // back face
            const glm::vec3 nView = viewRot * n;
            const float lit = 0.38f + 0.62f * std::max(0.0f, glm::dot(nView, lightDir));
            const glm::vec3 shade = glm::clamp(col * lit, glm::vec3(0.0f), glm::vec3(1.0f));
            const unsigned char cr = (unsigned char)(shade.r * 255.0f + 0.5f), cg = (unsigned char)(shade.g * 255.0f + 0.5f),
                                cb = (unsigned char)(shade.b * 255.0f + 0.5f);
            for (int tri = 0; tri < 2; ++tri) {
                const int ia = kFace[f][0], ib = kFace[f][tri + 1], ic = kFace[f][tri + 2];
                const glm::vec4 A = clip[ia], B = clip[ib], C = clip[ic];
                if (A.w <= 0.01f || B.w <= 0.01f || C.w <= 0.01f) continue;
                auto toPx = [&](const glm::vec4& v) {
                    return glm::vec3((v.x / v.w * 0.5f + 0.5f) * W, (1.0f - (v.y / v.w * 0.5f + 0.5f)) * H, v.w);
                };
                const glm::vec3 a = toPx(A), bb = toPx(B), c = toPx(C);
                const float area = (bb.x - a.x) * (c.y - a.y) - (bb.y - a.y) * (c.x - a.x);
                if (std::fabs(area) < 1e-8f) continue;
                const int x0 = std::max(0, (int)std::floor(std::min({a.x, bb.x, c.x})));
                const int x1 = std::min(W - 1, (int)std::ceil(std::max({a.x, bb.x, c.x})));
                const int y0 = std::max(0, (int)std::floor(std::min({a.y, bb.y, c.y})));
                const int y1 = std::min(H - 1, (int)std::ceil(std::max({a.y, bb.y, c.y})));
                for (int y = y0; y <= y1; ++y) {
                    const float py = y + 0.5f;
                    for (int x = x0; x <= x1; ++x) {
                        const float px = x + 0.5f;
                        float w0 = (bb.x - px) * (c.y - py) - (bb.y - py) * (c.x - px);
                        float w1 = (c.x - px) * (a.y - py) - (c.y - py) * (a.x - px);
                        float w2 = (a.x - px) * (bb.y - py) - (a.y - py) * (bb.x - px);
                        if (area < 0) { w0 = -w0; w1 = -w1; w2 = -w2; }
                        if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                        const float s = w0 + w1 + w2;
                        const float z = (w0 * a.z + w1 * bb.z + w2 * c.z) / s;   // view depth (clip w)
                        float& d = p.depth[(size_t)y * W + x];
                        if (z >= d) continue;
                        d = z;
                        unsigned char* o = &rgba[((size_t)y * W + x) * 4];
                        o[0] = cr; o[1] = cg; o[2] = cb; o[3] = 255;
                    }
                }
            }
        }
    }
    p.lastDrawMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++p.frames;
}

// An "entity" preview takes the live actor's rig and clip before each redraw.
void followEntity(Registry& r, Preview& p) {
    if (p.entity.empty() || !r.source) return;
    auto src = r.source(p.entity);
    if (!src) return;
    if (!src->anim.empty() && src->anim != p.animResolved && src->anim != p.anim) {
        const std::string prev = p.anim;
        p.anim = src->anim;
        std::string e;
        if (!loadRig(p, &e)) p.anim = prev;
    }
    if (!src->clip.empty() && src->clip != p.clipWanted) {
        p.clipWanted = src->clip;
        p.clipIndex = pickClip(p.clips, p.clipWanted);
    }
    p.attachments = std::move(src->attachments);
}

void bindProvider(Registry& r, const std::string& id) {
    if (!r.hud) return;
    r.hud->setFloat("preview." + id + ".texture", [id]() -> float {
        Registry& rr = reg();
        std::lock_guard<std::mutex> lk(rr.m);
        auto it = rr.previews.find(id);
        if (it == rr.previews.end() || !rr.renderer) return -1.0f;
        Preview& p = *it->second;
        // Not on screen (a hidden menu, or a panel gated off): keep the last image, draw nothing, hold the clock.
        if (rr.hud && !rr.hud->bindingShown()) { p.haveLast = false; return (float)p.texture; }
        const auto now = std::chrono::steady_clock::now();
        float dt = p.haveLast ? std::chrono::duration<float>(now - p.last).count() : 0.0f;
        const bool due = !p.haveLast || dt >= 1.0f / 30.0f || p.texture < 0;
        if (!due) return (float)p.texture;
        dt = std::min(dt, 0.25f);
        p.last = now; p.haveLast = true;
        followEntity(rr, p);
        p.time += dt * p.speed;
        p.yawDeg += dt * p.spinDegPerSec;
        if (p.texture < 0 || p.texW != p.width || p.texH != p.height) {
            p.texture = rr.renderer->createStreamTexture(p.width, p.height, "preview:" + id);
            p.texW = p.width; p.texH = p.height;
        }
        if (p.texture < 0) return -1.0f;
        draw(p, p.width, p.height, p.pixels);
        rr.renderer->updateStreamTexture(p.texture, p.pixels.data());
        return (float)p.texture;
    });
}

}  // namespace

void registerCharacterPreviewHud(HudDataContext& hud, UIRenderer* renderer) {
    Registry& r = reg();
    std::lock_guard<std::mutex> lk(r.m);
    r.hud = &hud;
    r.renderer = renderer;
    for (const auto& [id, p] : r.previews) {
        p->texture = -1;   // a new renderer: the old texture index means nothing
        bindProvider(r, id);
    }
}

void setCharacterPreviewSourceResolver(PreviewSourceResolver resolver) {
    Registry& r = reg();
    std::lock_guard<std::mutex> lk(r.m);
    r.source = std::move(resolver);
}

bool setCharacterPreview(const std::string& id, const nlohmann::json& spec, std::string* err) {
    if (id.empty()) { if (err) *err = "set_character_preview: 'id' is required"; return false; }
    Registry& r = reg();
    std::lock_guard<std::mutex> lk(r.m);
    auto it = r.previews.find(id);
    const bool fresh = it == r.previews.end();
    auto candidate = std::make_unique<Preview>();
    if (!fresh) *candidate = std::move(*it->second);   // keep the clock and texture
    candidate->id = id;
    if (!applySpec(*candidate, spec, err)) {
        if (!fresh) it->second = std::move(candidate);   // a failed rig load kept the old rig
        return false;
    }
    if (fresh) {
        r.previews[id] = std::move(candidate);
        bindProvider(r, id);
    } else {
        it->second = std::move(candidate);
    }
    return true;
}

nlohmann::json characterPreviewState() {
    Registry& r = reg();
    std::lock_guard<std::mutex> lk(r.m);
    nlohmann::json out = nlohmann::json::array();
    for (const auto& [id, p] : r.previews) {
        nlohmann::json clips = nlohmann::json::array();
        for (const auto& c : p->clips) clips.push_back(c.name);
        out.push_back({{"id", id}, {"anim", p->anim}, {"entity", p->entity}, {"attachments", p->attachments.size()}, {"loaded", p->loaded},
                       {"clip", p->clipIndex >= 0 ? nlohmann::json(p->clips[p->clipIndex].name) : nlohmann::json(nullptr)},
                       {"clip_requested", p->clipWanted}, {"clips", clips}, {"yaw", p->yawDeg},
                       {"boxes", p->model.shapes.size()}, {"resolution", {p->width, p->height}},
                       {"texture", p->texture}, {"frames_drawn", p->frames}, {"last_draw_ms", p->lastDrawMs}});
    }
    return out;
}

bool renderCharacterPreview(const std::string& id, float dt, int w, int h, std::vector<unsigned char>& rgba) {
    Registry& r = reg();
    std::lock_guard<std::mutex> lk(r.m);
    auto it = r.previews.find(id);
    if (it == r.previews.end()) return false;
    followEntity(r, *it->second);
    it->second->time += dt * it->second->speed;
    draw(*it->second, w, h, rgba);
    return true;
}

void clearCharacterPreviews() {
    Registry& r = reg();
    std::lock_guard<std::mutex> lk(r.m);
    r.previews.clear();
}

}  // namespace UI
}  // namespace Phyxel
