#version 450
#extension GL_GOOGLE_include_directive : require
// Fog light shafts (LookQualityPlan P4b/P4c), after the reference's fog_light.wgsl: per
// half-resolution pixel, the sun's light scattered toward the camera by the fog along the view ray,
// importance-sampled in proportion to transmittance, plus the glow of local lights by equiangular
// sampling. Denoised by reach-matched history (share 0.88), as the reference's fog_denoise does in
// time; its 16-tap spatial spiral is not ported.
//
// Where this differs from the reference, and why:
//   * The reference traces one voxel ray toward the sun per sample. Here the sun's visibility is the
//     mid shadow cascade at the sample point (this engine's one answer to "is the sun blocked"), which
//     is a texture read, so each pixel takes 8 stratified samples instead of 1.
//   * The fog's own glow. The reference adds fog_colour * ambient / PI * (1 - T) with ONE ambient for the
//     whole frame, so a sealed room's fog glows like open air (its docs note caves get full ambient
//     fog). Here the same integral is estimated at two of the samples with the PROBE FIELD's up-facing
//     ambient at that point, so indoor fog is as dark as the room. With shafts off the composite falls
//     back to the reference's constant.
//   * Local lights use this engine's attenuation (the one surfaces use), not the reference's window.
// Output: rgb = in-scattered light (already times the fog albedo), a = the ray's reach in metres.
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

struct PointLightGPU { vec4 positionAndRadius; vec4 colorAndIntensity; vec4 extentAndPad; vec4 lobeCenterOffset[4]; vec4 lobeHalfExtent[4]; };
struct SpotLightGPU { vec4 positionAndRadius; vec4 directionAndInnerCone; vec4 colorAndIntensity; vec4 outerConeAndPadding; };
layout(std430, set = 0, binding = 3) readonly buffer LightBuffer {
    uint numPointLights; uint numSpotLights; uint _pad0; uint _pad1;
    PointLightGPU pointLights[32];
    SpotLightGPU spotLights[16];
} lights;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;

const int   SUN_SAMPLES = 8;
const float SHADOW_LIFT = 0.3;             // metres toward the sun before the lookup: a sample ON a lit surface must not read its own acne
const float HISTORY_SHARE = 0.88;          // FOG_HISTORY_SHARE
const float ISOTROPIC = 0.0795774715;
const float FOG_FAINT_LIGHT = 3.0e-4;

float sunVisible(vec3 rel) {
    vec4 c = ubo.biasedLightSpace * vec4(rel + normalize(-ubo.sunDirection) * SHADOW_LIFT, 1.0);
    if (!phxShadowCoordValid(c) || any(lessThan(c.xy, vec2(0.0))) || any(greaterThan(c.xy, vec2(1.0)))) return 1.0;
    float bias = kBiasFoliageWorld / max(ubo.shadowDepthRange, 1e-3);
    return (c.z - bias > texture(shadowMap, c.xy).r) ? 0.0 : 1.0;
}

float attenuation(float d, float radius) {   // voxel.frag calcAttenuation
    float atten = 1.0 / (1.0 + (4.5 / radius) * d + (75.0 / (radius * radius)) * d * d);
    return atten * clamp(1.0 - d / radius, 0.0, 1.0);
}

void main() {
    ivec2 halfPx = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    ivec2 px = min(halfPx * 2, fullSize - 1);
    float depth = texelFetch(sceneDepth, px, 0).r;
    bool sky = depth <= 0.0;
    vec2 ndc = (vec2(px) + 0.5) * fx.screen.zw * 2.0 - 1.0;
    vec4 far = fx.invViewProj * vec4(ndc, sky ? 1.0e-5 : depth, 1.0);
    vec3 rel = far.xyz / far.w;
    float dist = length(rel);
    vec3 dir = rel / max(dist, 1e-4);
    float reach = min(sky ? fx.fogB.w : dist, fx.fogB.w);   // the sky gets the full fog distance
    float camY = fx.cameraWorld.y;
    uint frame = uint(pc.c.z);

    vec3 light = vec3(0.0);
    // --- the sun, sampled in proportion to transmittance; the fog's ambient glow rides the same samples ---
    vec3 toSun = normalize(-ubo.sunDirection);
    float sunLum = max(ubo.sunColor.r, max(ubo.sunColor.g, ubo.sunColor.b));
    if (reach > 1e-3) {
        float phase = sunLum > 1e-4 ? phxFogPhase(dot(dir, toSun), fx.fogA.w) : 0.0;
        vec3 glow = vec3(0.0);
        float rate = max(fx.fogA.x, 1.0 / max(reach, 1.0));
        float covered = 1.0 - exp(-reach * rate);
        float noise = phxFxRand2(halfPx, 3u, frame).x;
        float sum = 0.0;
        for (int k = 0; k < SUN_SAMPLES; ++k) {
            float u = (float(k) + noise) / float(SUN_SAMPLES);
            float t = min(-log(1.0 - u * covered) / rate, reach);
            float pdf = rate * exp(-t * rate) / covered;
            vec3 p = dir * t;
            float y = camY + p.y;
            float w = phxFogSigma(y) * exp(-phxFogDepth(camY, y, t)) / pdf;
            if (phase > 0.0) sum += w * sunVisible(p);
            if ((k & 3) == 1)   // two of the eight samples, each standing for four
                glow += w * 4.0 * phxAmbientUp(p + ubo.cameraWorld, ubo.occupancyBox, ubo.giProbeGrid, ubo.ambientColor);
        }
        light += ubo.sunColor * (sum / float(SUN_SAMPLES)) * phase;
        light += glow / float(SUN_SAMPLES) * (fx.fogC.x / 3.14159265);
    }
    // --- local lights (shafts.local_glow), equiangular along the ray, one visibility segment each ---
    if (fx.fogC.w > 0.5 && reach > 1e-3) {
        for (uint i = 0u; i < lights.numPointLights && i < 32u; ++i) {
            vec3 L = lights.pointLights[i].positionAndRadius.xyz;
            float radius = lights.pointLights[i].positionAndRadius.w;
            float tc = dot(L, dir);
            float D = max(length(L - dir * tc), 0.05);
            if (D > radius || tc < -radius || tc > reach + radius) continue;
            vec3 radiance = lights.pointLights[i].colorAndIntensity.xyz * lights.pointLights[i].colorAndIntensity.w * 3.14159265;
            float thetaA = atan(-tc, D), thetaB = atan(reach - tc, D);
            float u = phxFxRand2(halfPx, 11u + i, frame).x;
            float t = clamp(tc + D * tan(mix(thetaA, thetaB, u)), 0.0, reach);
            float pdf = D / max((thetaB - thetaA) * (D * D + (t - tc) * (t - tc)), 1e-6);
            vec3 p = dir * t;
            float d = length(L - p);
            float att = d < radius ? attenuation(d, radius) : 0.0;
            float y = camY + p.y;
            float w = phxFogSigma(y) * exp(-phxFogDepth(camY, y, t)) * ISOTROPIC * att / pdf;
            if (max(radiance.r, max(radiance.g, radiance.b)) * w < FOG_FAINT_LIGHT) continue;
            float vis = 1.0;
            if ((ubo.occupancyBox.w & 2) != 0 && d > 0.3 && lights.pointLights[i].extentAndPad.x >= 0.0) {   // negative extent = a no-shadow light
                vec3 from = p + ubo.cameraWorld, to = L + ubo.cameraWorld;
                // stop short of the light by its own body, so a lamp's voxels do not shadow it
                float body = max(lights.pointLights[i].extentAndPad.x, 0.125);
                to = from + (to - from) * max(1.0 - 2.0 * body / d, 0.0);
                vis = phxSegmentBlocked(from, to, ubo.occupancyBox) ? 0.0 : 1.0;
            }
            light += radiance * w * vis;
        }
    }
    light *= fx.fogB.rgb;
    if (any(isnan(light)) || any(isinf(light))) light = vec3(0.0);

    // --- history, matched on reach (the reference's test) ---
    if (pc.c.x != 0) {
        vec2 uv; float prevDist;
        if (phxFxPrevUV(dir * (sky ? min(reach, 1000.0) : dist), uv, prevDist)) {
            // Five history taps (centre + a 1.5-texel cross), each kept only where its reach matches.
            // Reading the history slightly blurred every frame is the spatial half of the reference's
            // fog denoise (its 16-tap spiral) at the price of four fetches: shaft light is smooth
            // along a surface, and the reach test keeps it from leaking across depth edges.
            vec2 texel = 1.0 / vec2(textureSize(history, 0));
            const vec2 TAPS[5] = vec2[5](vec2(0.0), vec2(1.5, 0.5), vec2(-0.5, 1.5), vec2(-1.5, -0.5), vec2(0.5, -1.5));
            vec3 hsum = vec3(0.0); float wsum = 0.0;
            for (int i = 0; i < 5; ++i) {
                vec4 h = texture(history, uv + TAPS[i] * texel);
                // A non-finite history texel would stay forever (mix keeps a NaN at any weight).
                if (any(isnan(h)) || any(isinf(h))) continue;
                float w = 1.0 - smoothstep(0.0, 0.1 * max(reach, 0.5), abs(h.a - reach));
                hsum += h.rgb * w; wsum += w;
            }
            if (wsum > 1e-3) light = mix(light, hsum / wsum, HISTORY_SHARE * min(wsum, 1.0));
        }
    }
    if (any(isnan(light)) || any(isinf(light))) light = vec3(0.0);
    outColor = vec4(max(light, vec3(0.0)), reach);
}
