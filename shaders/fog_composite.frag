#version 450
#extension GL_GOOGLE_include_directive : require
// Fog composite (LookQualityPlan P4a), after the reference's composite.wgsl:
//     colour * T + fog_radiance * (1 - T) + upsampled shaft light
// at full resolution, in linear HDR, before the temporal resolve and bloom. T is the closed-form
// transmittance of the height fog along the view ray (screenfx.glsl phxFogDepth); the fog's own
// radiance is fog_colour * ambient * (fog_ambient / PI), one constant colour, as in the reference.
// The shaft light is this frame's fog_shafts image, taken with four reach-matched taps.
// Drawn as ONE blend into the scene colour (src ONE, dst SRC_ALPHA), so every opaque surface, the
// sky, grass and far terrain get the same fog from one owner. The scene's alpha (the resolve's
// mover mask) is not written. Glass and water drawn after the scene pass are not fogged (owed).
#include "frame_ubo.glsl"
#include "screenfx.glsl"

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(set = 1, binding = 1) uniform sampler2D shaftsNow;
layout(set = 1, binding = 2) uniform sampler2D shaftsPrev;
layout(set = 1, binding = 3) uniform sampler2D contactNow;

layout(push_constant) uniform FxPush { vec4 a; vec4 b; ivec4 c; } pc;

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(sceneDepth, px, 0).r;
    bool sky = depth <= 0.0;
    vec2 ndc = (vec2(px) + 0.5) * fx.screen.zw * 2.0 - 1.0;
    vec4 far = fx.invViewProj * vec4(ndc, sky ? 1.0e-5 : depth, 1.0);
    vec3 rel = far.xyz / far.w;
    float dist = length(rel);
    vec3 dir = rel / max(dist, 1e-4);
    float reach = min(sky ? fx.fogB.w : dist, fx.fogB.w);
    float camY = fx.cameraWorld.y;
    float T = exp(-phxFogDepth(camY, camY + dir.y * reach, reach));
    vec3 fogRadiance = fx.fogB.rgb * ubo.ambientColor * (fx.fogC.x / 3.14159265);
    vec3 inscatter = vec3(0.0);

    if (fx.fogC.z > 0.5) {
        // Shafts on: the shaft image already holds the sun's light AND the fog's own glow (probe-field
        // ambient). A 3x3 tent of half-resolution taps, each weighted by how well its reach matches
        // (the reference's test, tolerance 10% of the reach): the spatial half of its fog denoise.
        ivec2 size = textureSize(shaftsNow, 0);
        vec2 t = (vec2(px) + 0.5) * 0.5 - 0.5;
        ivec2 base = ivec2(floor(t + 0.5));
        // The brightest and the darkest of the nine are left out (a trimmed mean): a single half-
        // resolution texel that disagrees with its neighbours otherwise shows as a dot.
        vec3 tap[9]; float tw[9]; float lum[9];
        int lo = 0, hi = 0;
        for (int n = 0; n < 9; ++n) {
            ivec2 o = ivec2(n % 3 - 1, n / 3 - 1);
            vec4 v = texelFetch(shaftsNow, clamp(base + o, ivec2(0), size - 1), 0);
            vec2 d = abs(vec2(base + o) - t);
            tap[n] = v.rgb;
            tw[n] = max(1.5 - d.x, 0.0) * max(1.5 - d.y, 0.0)
                  * (1.0 - smoothstep(0.0, 0.1 * max(reach, 0.5), abs(v.a - reach)));
            lum[n] = dot(v.rgb, vec3(0.299, 0.587, 0.114));
            if (lum[n] < lum[lo]) lo = n;
            if (lum[n] > lum[hi]) hi = n;
        }
        vec3 sum = vec3(0.0); float wsum = 0.0;
        for (int n = 0; n < 9; ++n) {
            if (n == lo || n == hi) continue;
            sum += tap[n] * tw[n]; wsum += tw[n];
        }
        inscatter = wsum > 1e-4 ? sum / wsum : texelFetch(shaftsNow, clamp(base, ivec2(0), size - 1), 0).rgb;
    } else {
        inscatter = fogRadiance * (1.0 - T);   // the reference's constant glow
    }
    // Weather in the air: rain or snow cuts visibility at every height, out to a capped distance.
    // Its colour is the overcast sky's (fx.air.w, the grey deck's brightness), so far terrain fades
    // INTO the sky. The sky itself is left alone: the deck or the cloud volume is already the weather.
    if (fx.air.x > 0.0 && !sky) {
        float Tp = exp(-fx.air.x * min(dist, fx.air.y));
        inscatter = inscatter * Tp + vec3(0.92, 0.95, 1.0) * fx.air.w * (1.0 - Tp);
        T *= Tp;
    }
    outColor = vec4(inscatter, T);
}
