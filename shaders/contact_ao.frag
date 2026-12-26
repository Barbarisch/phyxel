#version 450
#extension GL_GOOGLE_include_directive : require
// Contact occlusion (LookQualityPlan P3a), after the reference engine's ambient-occlusion rays
// (diffuse_light.wgsl): per half-resolution pixel, two cosine-weighted rays through the occupancy
// pool to a 2.4 m reach; a ray that hits contributes hit distance / reach, a ray that misses 1.
// Linear, no power curve, no floor. Noise is the reference's per-frame R2 lattice.
//
// Where this differs from the reference, and why:
//   * The reference weights each ray by "from below is dimmer" (0.6..1). Here the ambient the result
//     multiplies is the probe field, which already carries direction, so only the reach term is kept.
//   * The reference filters with a 16-tap spatial spiral plus history. This pass keeps the history
//     (share 0.94 still) and leaves the spatial part to the bilinear, distance-matched taps of the
//     reader (screenfx.glsl) and to the temporal resolve. A pixel with no history takes 8 rays.
//   * Output is read by NEXT frame's forward shaders (screenfx.glsl explains why that is exact).
// Output: r = ambient share, g = distance from this frame's camera (0 = sky), b,a unused.
#include "frame_ubo.glsl"
#include "occupancy.glsl"
#include "screenfx.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(set = 1, binding = 1) uniform sampler2D history;      // this pass, last frame
layout(set = 1, binding = 2) uniform sampler2D sceneColor;
layout(set = 1, binding = 3) uniform sampler2D unusedAux;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;   // c.x history valid, c.z frame counter

const int   RAYS_NO_HISTORY = 8;
const float HISTORY_SHARE = 0.94;     // AMBIENT_HISTORY_SHARE
const float SURFACE_LIFT = 0.0625;    // half a voxel off the face, as the reference lifts its origin

vec3 relAt(ivec2 fullPx, float depth) {
    vec2 ndc = (vec2(fullPx) + 0.5) * fx.screen.zw * 2.0 - 1.0;
    vec4 p = fx.invViewProj * vec4(ndc, depth, 1.0);
    return p.xyz / p.w;
}

vec3 cosineHemisphere(vec2 u, vec3 n) {
    // concentric disc lifted to the hemisphere, as the reference does
    vec2 o = u * 2.0 - 1.0;
    vec2 d = vec2(0.0);
    if (o.x != 0.0 || o.y != 0.0) {
        float r, theta;
        if (abs(o.x) > abs(o.y)) { r = o.x; theta = 0.78539816 * (o.y / o.x); }
        else                     { r = o.y; theta = 1.57079633 - 0.78539816 * (o.x / o.y); }
        d = r * vec2(cos(theta), sin(theta));
    }
    float z = sqrt(max(1.0 - dot(d, d), 0.0));
    vec3 t = normalize(abs(n.y) < 0.99 ? cross(n, vec3(0.0, 1.0, 0.0)) : cross(n, vec3(1.0, 0.0, 0.0)));
    vec3 b = cross(n, t);
    return normalize(t * d.x + b * d.y + n * z);
}

void main() {
    ivec2 halfPx = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    ivec2 px = min(halfPx * 2, fullSize - 1);
    float depth = texelFetch(sceneDepth, px, 0).r;
    if (depth <= 0.0 || (ubo.occupancyBox.w & 1) == 0) { outColor = vec4(1.0, 0.0, 0.0, 1.0); return; }

    vec3 rel = relAt(px, depth);
    // The face normal from the depth of the nearer neighbour on each axis (the smaller step is the
    // one that stays on this surface).
    ivec2 pxR = min(px + ivec2(1, 0), fullSize - 1), pxL = max(px - ivec2(1, 0), ivec2(0));
    ivec2 pxD = min(px + ivec2(0, 1), fullSize - 1), pxU = max(px - ivec2(0, 1), ivec2(0));
    float dR = texelFetch(sceneDepth, pxR, 0).r, dL = texelFetch(sceneDepth, pxL, 0).r;
    float dD = texelFetch(sceneDepth, pxD, 0).r, dU = texelFetch(sceneDepth, pxU, 0).r;
    vec3 ddx = abs(dR - depth) < abs(dL - depth) ? relAt(pxR, dR) - rel : rel - relAt(pxL, dL);
    vec3 ddy = abs(dD - depth) < abs(dU - depth) ? relAt(pxD, dD) - rel : rel - relAt(pxU, dU);
    vec3 n = normalize(cross(ddy, ddx));
    if (dot(n, rel) > 0.0) n = -n;     // towards the camera
    float dist = length(rel);

    // History first: it decides how many rays this pixel needs.
    float hist = 1.0, histWeight = 0.0;
    if (pc.c.x != 0) {
        vec2 uv; float prevDist;
        if (phxFxPrevUV(rel, uv, prevDist)) {
            vec4 h = phxFxTaps(history, uv, prevDist, 1, histWeight);
            hist = h.r;
        }
    }
    bool haveHistory = histWeight > 0.25;

    float reach = max(fx.contact.y, 0.1);
    float intensity = clamp(fx.contact.z, 0.0, 1.0);
    vec3 origin = rel + ubo.cameraWorld + n * SURFACE_LIFT;
    int rays = haveHistory ? clamp(int(fx.contact.w + 0.5), 1, 16) : RAYS_NO_HISTORY;   // the reference: 2
    int maxCells = int(reach * 8.0 * 1.75) + 4;
    float arrived = 0.0;
    for (int r = 0; r < rays; ++r) {
        vec3 dir = cosineHemisphere(phxFxRand2(halfPx, 101u + uint(r) * 7u, uint(pc.c.z)), n);
        float share = 1.0;
        vec3 hitWorld, hitNormal;
        if (phxDdaTrace(origin, origin + dir * reach, maxCells, ubo.occupancyBox, hitWorld, hitNormal))
            share = clamp(length(hitWorld - origin) / reach, 0.0, 1.0);
        arrived += mix(1.0, share, intensity);
    }
    float now = arrived / float(rays);
    float ao = haveHistory ? mix(now, hist, HISTORY_SHARE) : now;
    outColor = vec4(ao, dist, 0.0, 1.0);
}
