#version 450
#extension GL_GOOGLE_include_directive : require
// Volumetric clouds, the march (LookQualityPlan P8), after the reference's cloud_march.wgsl +
// cloud_resolve.wgsl: one view ray per HALF-resolution pixel that has sky near it is marched through
// the cloud layer (48-96 steps by elevation at the reference's setting, jittered), lit by the key body
// with a short light march and three scattering octaves, plus the sky's ambient. The result is blended
// into this pass's own history (the reference's 0.1), reprojected by view DIRECTION.
// Output: rgb = cloud light already dimmed by the air in front of it; a = how much of the sky behind
// still shows (transmittance, raised toward 1 by distance haze). a = 2 marks "not marched".
// Deviations from the reference, stated: one image instead of two (no stored cloud distance, so the
// reprojection ignores cloud drift and there is no neighbourhood clamp); the air in front of a cloud is
// one exponential, not the physical sky's transmittance; no cloud shadow map (the weather's overcast
// value dims the key light instead).
#include "frame_ubo.glsl"
#include "screenfx.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(set = 1, binding = 1) uniform sampler2D history;
layout(set = 1, binding = 2) uniform sampler2D sceneColor;
layout(set = 1, binding = 3) uniform sampler2D contactNow;
layout(set = 1, binding = 4) uniform sampler3D cloudShapeNoise;
layout(set = 1, binding = 5) uniform sampler3D cloudDetailNoise;
layout(set = 1, binding = 6) uniform sampler2D cloudWeatherNoise;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;   // a: max steps, min steps, light steps, history blend; b: key light rgb (not dimmed by overcast), ambient scale

#include "clouds.glsl"

const float kStopTransmittance = 0.01;
const float kHazeLength = 45000.0;   // ours: distance over which a cloud fades into the sky's own colour

bool skyNear(ivec2 full) {
    ivec2 size = textureSize(sceneDepth, 0);
    for (int n = 0; n < 9; ++n) {
        ivec2 o = ivec2(n % 3 - 1, n / 3 - 1) * 12;
        if (texelFetch(sceneDepth, clamp(full + o, ivec2(0), size - 1), 0).r <= 0.0) return true;
    }
    return false;
}

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    outColor = vec4(0.0, 0.0, 0.0, 2.0);
    if (!skyNear(px * 2)) return;

    vec2 size = vec2(textureSize(history, 0));
    vec2 ndc = (vec2(px) + 0.5) / size * 2.0 - 1.0;
    vec4 far = fx.invViewProj * vec4(ndc, 1.0e-5, 1.0);
    vec3 dir = normalize(far.xyz / far.w);

    float altitude = max(fx.cameraWorld.y - 16.0, 1.0);   // metres above sea level (kSeaLevelY)
    float radius = kCloudPlanetRadius + altitude;
    float mu = dir.y;
    float bottomR = kCloudPlanetRadius + fx.cloudB.x;
    float topR = bottomR + fx.cloudB.y;
    vec4 result = vec4(0.0, 0.0, 0.0, 1.0);
    // The ray meets the ground before the layer: nothing to march.
    bool hitsGround = mu < 0.0 && (radius * radius * (mu * mu - 1.0) + kCloudPlanetRadius * kCloudPlanetRadius) >= 0.0;
    if (radius < topR && !hitsGround) {
        float enter = radius < bottomR ? phxCloudSphereExit(radius, mu, bottomR) : 0.0;
        float exit = phxCloudSphereExit(radius, mu, topR);
        if (enter < kCloudMaxDistance) {
            float end = min(exit, kCloudMaxDistance);
            int steps = int(mix(pc.a.x, pc.a.y, clamp(mu * 2.0, 0.0, 1.0)));
            float stepLen = (end - enter) / float(steps);
            float jitter = phxFxRand2(px, 11u, uint(pc.c.z)).x;
            vec3 toLight = normalize(-ubo.sunDirection);
            vec3 lightRadiance = pc.b.rgb;
            bool lit = dot(lightRadiance, lightRadiance) > 0.0 && toLight.y > -0.05;
            float cosine = dot(dir, toLight);
            int lightSteps = int(pc.a.z);
            vec3 origin = vec3(0.0, radius, 0.0);
            vec3 radiance = vec3(0.0);
            float transmittance = 1.0, depthSum = 0.0, depthWeight = 0.0;
            for (int i = 0; i < steps; ++i) {
                float t = enter + stepLen * (float(i) + jitter);
                vec3 p = origin + dir * t;
                float alt = length(p) - kCloudPlanetRadius;
                float height = phxCloudLayerHeight(alt);
                vec3 position = vec3(fx.cameraWorld.x + dir.x * t, alt, fx.cameraWorld.z + dir.z * t);
                float fade = clamp(2.0 - 2.0 * t / kCloudMaxDistance, 0.0, 1.0);
                float density = phxCloudDensity(position, height, true) * fade;
                if (density <= 0.0) continue;
                float extinction = phxCloudExtinction(density);
                vec3 scattering = ubo.ambientColor * (pc.b.a * mix(0.2, 1.0, height));
                if (lit) {
                    float lightDepth = phxCloudLightDepth(position, toLight, lightSteps);
                    float scale = 1.0;
                    for (int o = 0; o < kCloudOctaves; ++o) {
                        scattering += lightRadiance * scale * exp(-lightDepth * scale) * phxCloudPhase(cosine, scale);
                        scale *= 0.5;
                    }
                }
                float stepT = exp(-extinction * stepLen);
                radiance += transmittance * scattering * (1.0 - stepT);
                depthSum += transmittance * t;
                depthWeight += transmittance;
                transmittance *= stepT;
                if (transmittance < kStopTransmittance) break;
            }
            if (depthWeight > 0.0) {
                float haze = 1.0 - exp(-(depthSum / depthWeight) / kHazeLength);
                result = vec4(radiance * (1.0 - haze), transmittance + (1.0 - transmittance) * haze);
            }
        }
    }

    // The reference's temporal blend, by view direction (a direction has no parallax).
    if (pc.c.x != 0 && fx.prevCameraDelta.w > 0.5) {
        vec4 clip = fx.prevViewProj * vec4(dir, 0.0);
        if (clip.w > 1.0e-6) {
            vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
            if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)))) {
                vec2 t = uv * size - 0.5;
                ivec2 base = ivec2(floor(t));
                vec2 f = t - vec2(base);
                vec4 sum = vec4(0.0); float wsum = 0.0;
                for (int n = 0; n < 4; ++n) {
                    ivec2 o = ivec2(n & 1, n >> 1);
                    vec4 v = texelFetch(history, clamp(base + o, ivec2(0), ivec2(size) - 1), 0);
                    float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
                    if (v.a > 1.5) continue;
                    sum += v * w; wsum += w;
                }
                if (wsum > 0.5) result = mix(sum / wsum, result, pc.a.w);
            }
        }
    }
    outColor = result;
}
