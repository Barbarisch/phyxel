#version 450

// World Rendering v2, M2 — instanced far-tree LOD meshes. Each instance is a REAL voxel tree
// (a TemplateLodChain level meshed once per species), placed by the same per-tile instance
// buffers the card tier uses. Fragment stage is far_terrain.frag — same material atlas, same
// lighting as the terrain and (approximately) the near chunks, which is what removes the
// card tier's color mismatch.

// Per-vertex (binding 0): template-local mesh, trunk base at origin.
layout(location = 0) in vec3 inPos;
layout(location = 1) in uint inPacked;   // bits 0-15 atlas tex index, bits 16-18 faceID

// Per-instance (binding 1): FarTreeInstance.
layout(location = 2) in vec4 inInstPosH;    // localX, worldY (trunk base, abs), localZ, height
layout(location = 3) in float inInstCanopyR;
layout(location = 4) in uint inInstPacked;  // species/tint (unused here — textures carry color)

layout(set = 0, binding = 0) uniform UniformBufferObject {
    mat4 view;
    mat4 proj;
    mat4 lightSpaceMatrix;
    vec3 sunDirection;
    vec3 sunColor;
    uint numInstances;
    float ambientLight;
    float emissiveMultiplier;
    vec3 cameraPosition;
    mat4 reflectedViewProj;
    float elapsedTime;
    mat4 viewProj;
    mat4 biasedLightSpace;
    vec3 cameraWorld;
} ubo;

layout(push_constant) uniform PushConstants {
    vec2 tileOriginRel;   // (tile min corner - camera).xz
    vec2 tileOriginAbs;   // exact world-space min corner
    vec2 fadeIn;          // fade-in band (world units, camera distance)
    float baseHeight;     // >= 0: template mesh, UNSCALED (card height, unused); < 0: normalized forge-v2 bucket
                          // mesh, scaled per instance (docs/TreeSystemPlan.md 2d.2)
    float minFade;        // residency handoff floor: 1 = real chunks under this tile are NOT
                          // resident yet, stay fully solid regardless of distance
    vec2 levelBand;       // [lo, hi) camera-distance window THIS DRAW'S chain level owns.
                          // Per-instance level selection (2026-08-05): a tile straddling a
                          // ladder boundary is drawn once per bracketing level, and each
                          // instance dithers to exactly ONE of them — level changes stop
                          // popping tile-at-a-time. {0, 3e8} = no partition (single level).
    ivec2 maskOrigin;    // G-178: chunk column of residency bit 0 (camera column - 11)
    ivec2 maskInfo;      // x: mask enabled, y: grid dim (22)
    uint  mask[16];      // per-column residency bits: some chunk in the column has uploaded faces
} pc;

// G-178: the residency hold per CARD. A card over a chunk column that visibly renders (bit set)
// may dissolve by distance - the real tree is there; a card over a column that does not render
// yet stays solid whatever the distance (streaming is async: no gap where neither tier draws).
// Outside the grid (beyond +-352 u) the caller's per-tile value applies, and the distance fade
// already keeps those solid. Before this the hold was per TILE from four quadrant probes, and a
// tile straddling the load radius held every card in it solid - pale discs 30 u from the camera.
float phxResidencyHold(vec2 worldXZ, float fallback) {
    if (pc.maskInfo.x == 0) return fallback;
    ivec2 col = ivec2(floor(worldXZ / 32.0)) - pc.maskOrigin;
    int dim = pc.maskInfo.y;
    if (col.x < 0 || col.y < 0 || col.x >= dim || col.y >= dim) return fallback;
    int b = col.y * dim + col.x;
    return ((pc.mask[b >> 5] >> uint(b & 31)) & 1u) != 0u ? 0.0 : 1.0;
}

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out flat uint vTex;
layout(location = 2) out flat uint vFace;
layout(location = 3) out flat float vFade;
layout(location = 4) out flat float vLvlLo;  // smoothstep over levelBand.x (1 = past lo)
layout(location = 5) out flat float vLvlHi;  // smoothstep over levelBand.y (0 = below hi)

void main() {
    // NO scale jitter and NO yaw hash, DELIBERATELY (user: "the lower detail trees dont seem
    // to correspond with high detail trees"). Flora stamps templates UNROTATED and UNSCALED,
    // so the LOD instance must match exactly: same template, same spot, same orientation,
    // same size. Correspondence at the handoff beats artificial variety — the near field is
    // the ground truth this tier degrades from.
    vec3 rp3 = inPos;
    // docs/TreeSystemPlan.md §3.6 (2d.2): a forge-v2 tree's far mesh is its species' bucket mesh, normalized to unit height
    // and unit crown radius; it is scaled by THIS plant's own height (y) and canopyR (x, z) -- its size at its life
    // state, the same numbers its card carries. Not jitter: the instance's size IS the stamped plant's (FarFloraSize).
    // baseHeight >= 0: a template mesh (pool-v1), drawn unscaled exactly as before.
    if (pc.baseHeight < 0.0) rp3 = inPos * vec3(inInstCanopyR, inInstPosH.w, inInstCanopyR);

    // Trunk base in the camera-relative frame.
    vec3 base = vec3(pc.tileOriginRel.x + inInstPosH.x,
                     inInstPosH.y - ubo.cameraWorld.y,
                     pc.tileOriginRel.y + inInstPosH.z);
    // 3D distance, DELIBERATELY — chunk streaming loads terrain by 3D camera distance, so the
    // band where real trees end is a SPHERE around the camera, not a cylinder. Fading on XZ
    // distance opened a bare ring around the nadir from any elevated camera (user-reported
    // deadzone, 2026-08-02): horizontal distance small, 3D distance already past residency.
    float dist = length(base);

    // Fade-in past the residency edge (real trees own the near field). The fade value goes to
    // the fragment stage as a DITHER factor — geometry never changes size (the scale-fade
    // read as "trees shrinking as I approach": user-rejected).
    // minFade floors it: distance says "resident zone" but streaming is ASYNC — until the
    // real chunks under this tile are loaded+meshed, the LOD tree must NOT dissolve, or a
    // gap opens where neither tier draws (user-reported: "lower detail trees fade out
    // before the detailed trees render... for a bit of time there is nothing there").
    float hold = phxResidencyHold(pc.tileOriginAbs + vec2(inInstPosH.x, inInstPosH.z), pc.minFade);
    vFade = max(smoothstep(pc.fadeIn.x, pc.fadeIn.y, dist), hold);

    // Per-instance level partition: adjacent-level draws use COMPLEMENTARY dither tests over
    // the same Bayer threshold (frag keeps iff  b < vLvlLo && b >= vLvlHi), so at a ladder
    // boundary each instance-pixel belongs to exactly one level — a crossfade, never a
    // double-draw or a gap. Half-width 25u; instance distance is per-instance so each TREE
    // crosses individually instead of the whole tile flipping at once.
    const float kLvlW = 25.0;
    vLvlLo = smoothstep(pc.levelBand.x - kLvlW, pc.levelBand.x + kLvlW, dist);
    vLvlHi = smoothstep(pc.levelBand.y - kLvlW, pc.levelBand.y + kLvlW, dist);

    // Split-draw early-out: an instance entirely OUTSIDE this draw's level window (possible
    // only on level-straddling tiles, which submit two draws over the same instance range)
    // would have every fragment killed by the partition test anyway — collapse it to a
    // clipped degenerate instead so it never reaches triangle setup. (Vertex cost remains;
    // the real fix for that is M6 compute binning — docs/evidence/dense_forest_perf_20260806.txt.)
    if (dist < pc.levelBand.x - kLvlW || dist > pc.levelBand.y + kLvlW) {
        gl_Position = vec4(0.0, 0.0, -1.0e6, 1.0);   // z < 0 in Vulkan clip: always clipped
        vFade = 0.0;
        return;
    }

    vec3 rp = base + rp3;
    vWorldPos = vec3(pc.tileOriginAbs.x + inInstPosH.x, inInstPosH.y, pc.tileOriginAbs.y + inInstPosH.z) + rp3;
    vTex  = inPacked & 0xFFFFu;
    vFace = (inPacked >> 16) & 0x7u;
    gl_Position = ubo.proj * ubo.view * vec4(rp, 1.0);
}
