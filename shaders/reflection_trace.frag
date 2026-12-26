#version 450
#extension GL_GOOGLE_include_directive : require
// Reflections on ordinary surfaces (LookQualityPlan P5), after the reference's reflection.wgsl: per
// half-resolution pixel ONE ray along the mirror direction, through the voxel world (the micro
// occupancy), 32 m. What the ray sees:
//   * a hit that is on screen this frame (its distance from the camera matches the scene depth
//     there within 2% + two voxels): the lit scene colour at that pixel (the reference's rule);
//   * any other hit (reflect.fallback): half the probe-field ambient at the hit plus the sun through
//     the shadow map, on a mid-grey surface. The occupancy has no material, so this is an estimate;
//   * a miss: the sky in that direction;
//   and the result fades to the sky over the last of the 32 m ((t/32)^4, the reference's).
// Where this differs from the reference, and why: a forward renderer has no roughness per pixel
// here, so every pixel traces the exact mirror ray (the reference bends it by 0.5*roughness and
// skips matte pixels) and the history share is one constant. The forward shader, which does know the
// roughness, decides how much of this image a surface takes (screenfx.glsl phxReflect).
// Output: rgb = radiance seen, a = this surface's distance from the camera (the reader's match key).
#include "frame_ubo.glsl"
#include "lighting.glsl"
#include "occupancy.glsl"
#include "gi_field.glsl"
#include "screenfx.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 2) uniform sampler2D shadowMap;
layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(set = 1, binding = 1) uniform sampler2D history;
layout(set = 1, binding = 2) uniform sampler2D sceneColor;
layout(set = 1, binding = 3) uniform sampler2D contactNow;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;   // a.x fallback shading on, a.y radiance ceiling

const float REFLECTION_DISTANCE = 32.0;
const float HIDDEN_AMBIENT_SHARE = 0.5;
const float HISTORY_SHARE = 0.8;
const float SURFACE_LIFT = 0.04;      // the reference's 0.03 of a 0.1 m voxel, for a 0.125 m one

vec3 relAt(ivec2 fullPx, float depth) {
    vec2 ndc = (vec2(fullPx) + 0.5) * fx.screen.zw * 2.0 - 1.0;
    vec4 p = fx.invViewProj * vec4(ndc, depth, 1.0);
    return p.xyz / p.w;
}

void main() {
    ivec2 halfPx = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    ivec2 px = min(halfPx * 2, fullSize - 1);
    float depth = texelFetch(sceneDepth, px, 0).r;
    if (depth <= 0.0 || (ubo.occupancyBox.w & 1) == 0) { outColor = vec4(0.0); return; }

    vec3 rel = relAt(px, depth);
    ivec2 pxR = min(px + ivec2(1, 0), fullSize - 1), pxL = max(px - ivec2(1, 0), ivec2(0));
    ivec2 pxD = min(px + ivec2(0, 1), fullSize - 1), pxU = max(px - ivec2(0, 1), ivec2(0));
    float dR = texelFetch(sceneDepth, pxR, 0).r, dL = texelFetch(sceneDepth, pxL, 0).r;
    float dD = texelFetch(sceneDepth, pxD, 0).r, dU = texelFetch(sceneDepth, pxU, 0).r;
    vec3 ddx = abs(dR - depth) < abs(dL - depth) ? relAt(pxR, dR) - rel : rel - relAt(pxL, dL);
    vec3 ddy = abs(dD - depth) < abs(dU - depth) ? relAt(pxD, dD) - rel : rel - relAt(pxU, dU);
    vec3 n = normalize(cross(ddy, ddx));
    if (dot(n, rel) > 0.0) n = -n;
    float dist = length(rel);
    vec3 I = rel / max(dist, 1e-4);
    vec3 mirror = reflect(I, n);

    vec3 sky = phxSkyEnv(mirror);
    vec3 origin = rel + fx.cameraWorld.xyz + n * SURFACE_LIFT;
    vec3 hitWorld, hitNormal;
    vec3 seen = sky;
    if (phxDdaTraceProbe(origin, origin + mirror * REFLECTION_DISTANCE, ubo.occupancyBox, hitWorld, hitNormal)) {
        float t = length(hitWorld - origin);
        vec3 hitRel = hitWorld - fx.cameraWorld.xyz;
        float hitDist = length(hitRel);
        vec3 shaded = sky;
        bool onScreen = false;
        vec4 clip = inverse(fx.invViewProj) * vec4(hitRel, 1.0);
        if (clip.w > 1e-4) {
            vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
            if (all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)))) {
                ivec2 hp = ivec2(uv * vec2(fullSize));
                float sd = texelFetch(sceneDepth, hp, 0).r;
                if (sd > 0.0 && abs(length(relAt(hp, sd)) - hitDist) <= 0.02 * hitDist + 0.25) {
                    shaded = textureLod(sceneColor, uv, 0.0).rgb;
                    onScreen = true;
                }
            }
        }
        if (!onScreen && pc.a.x > 0.5) {
            vec3 at = hitWorld + hitNormal * 0.0625;
            vec3 light = phxAmbientNoVisibility(at, hitNormal, ubo.occupancyBox, ubo.giProbeGrid, ubo.ambientColor) * HIDDEN_AMBIENT_SHARE;
            vec3 toSun = normalize(-ubo.sunDirection);
            float ndl = max(dot(hitNormal, toSun), 0.0);
            if (ndl > 0.0) {
                vec4 c = ubo.biasedLightSpace * vec4(at - fx.cameraWorld.xyz + toSun * 0.1, 1.0);
                float lit = 1.0;
                if (phxShadowCoordValid(c) && all(greaterThan(c.xy, vec2(0.0))) && all(lessThan(c.xy, vec2(1.0))))
                    lit = (c.z - kBiasFoliageWorld / max(ubo.shadowDepthRange, 1e-3) > texture(shadowMap, c.xy).r) ? 0.0 : 1.0;
                light += ubo.sunColor * ndl * lit;
            }
            shaded = light * (0.4 / 3.14159265);   // a mid-grey matte surface
        }
        float far = t / REFLECTION_DISTANCE;
        far *= far; far *= far;
        seen = mix(shaded, sky, far);
    }
    float peak = max(seen.r, max(seen.g, seen.b));
    if (peak > pc.a.y && pc.a.y > 0.0) seen *= pc.a.y / peak;     // the reference's radiance ceiling
    if (any(isnan(seen)) || any(isinf(seen))) seen = sky;

    if (pc.c.x != 0) {
        vec2 uv; float prevDist;
        if (phxFxPrevUV(rel, uv, prevDist)) {
            float weight;
            vec4 h = phxFxTaps(history, uv, prevDist, 3, weight);
            if (weight > 0.05 && !any(isnan(h))) seen = mix(seen, h.rgb, HISTORY_SHARE * min(weight, 1.0));
        }
    }
    outColor = vec4(seen, dist);
}
