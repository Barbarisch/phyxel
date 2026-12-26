// Screen effects, shared (LookQualityPlan P3-P7). Set 0 bindings 14-17 of the scene layout:
//   14  the ScreenFx block: last frame's matrices and every effect's knobs (VulkanDevice::ScreenFxUBO)
//   15  contact occlusion, half resolution, written at the end of the PREVIOUS frame
//   16  traced reflections, half resolution, written at the end of the PREVIOUS frame
//   17  the weather cover map: world height of the highest solid per column around the viewer
// A forward shader reads last frame's images at the fragment's position in LAST frame's clip space.
// For the static world that is exact, not a lag: both values are functions of world position. Where
// the stored distance does not match the fragment's (a newly visible surface, a mover), the reader
// gets "no data" and the effect is left out for that pixel.
// All zero = every effect off; each reader tests its own enable word first.
#ifndef PHYXEL_SCREENFX_GLSL
#define PHYXEL_SCREENFX_GLSL

layout(std140, set = 0, binding = 14) uniform PhxScreenFx {
    mat4 invViewProj;      // this frame's clip -> camera-relative world, as rendered (jitter included)
    mat4 prevViewProj;     // last frame's camera-relative world -> clip, as rendered
    vec4 prevCameraDelta;  // xyz: camera now - camera last frame; w: 1 when last frame is usable
    vec4 screen;           // full-resolution w, h, 1/w, 1/h
    vec4 contact;          // x on, y reach (m), z intensity, w rays per pixel
    vec4 reflection;       // x on, y traced image usable, z spare, w roughness below which the trace is used
    vec4 weatherA;         // wetness, puddles, snow, covered wetness
    vec4 weatherB;         // snow colour rgb, rain amount
    vec4 cover;            // x, z of the cover map's min corner (world), extent (m), 1 when valid
    vec4 fogA;             // density, height, falloff, anisotropy
    vec4 fogB;             // colour rgb, distance
    vec4 fogC;             // ambient share, on, shafts on, spare
    vec4 lights;           // x soft local shadows on, y softness, z frame counter, w spare
    vec4 ambient;          // x far ambient on, yzw spare
    vec4 cameraWorld;      // xyz: the camera, world
    vec4 spare[3];
} fx;

layout(set = 0, binding = 15) uniform sampler2D phxContactTex;     // r occlusion share, g distance from last camera
layout(set = 0, binding = 16) uniform sampler2D phxReflectionTex;  // rgb radiance, a distance from last camera
layout(set = 0, binding = 17) uniform sampler2D phxCoverTex;       // r world height of the highest solid

// The reference's per-frame noise (noise.wgsl): an R2 lattice over pixels, advanced each frame.
vec2 phxFxRand2(ivec2 pixel, uint salt, uint frame) {
    // A scrambling hash, not a linear one: p.x*A + p.y*B is a lattice, and a lattice of sample
    // positions shows through as a regular dot pattern in whatever it drives.
    uvec2 p = uvec2(pixel) + salt * uvec2(107u, 239u);
    uint h = p.x * 1664525u + 1013904223u;
    h = (h ^ (h >> 16)) * 2246822519u + p.y * 3266489917u;
    h = (h ^ (h >> 13)) * 668265263u;
    h ^= h >> 16;
    uint h2 = (h ^ 0x9E3779B9u) * 2654435761u; h2 ^= h2 >> 15;
    uvec2 l = uvec2(h, h2) >> 8;
    uint stepIndex = (frame + salt * 1237u) & 4095u;
    return fract(vec2(l) / 16777216.0 + float(stepIndex) * vec2(0.7548776662, 0.5698402910));
}

// Where a camera-relative position of THIS frame was on LAST frame's screen. Returns false when it
// was off screen or there is no last frame. `dist` = its distance from last frame's camera.
bool phxFxPrevUV(vec3 relPos, out vec2 uv, out float dist) {
    vec3 prevRel = relPos + fx.prevCameraDelta.xyz;
    dist = length(prevRel);
    uv = vec2(0.0);
    if (fx.prevCameraDelta.w < 0.5) return false;
    vec4 c = fx.prevViewProj * vec4(prevRel, 1.0);
    if (c.w <= 1e-4) return false;
    uv = c.xy / c.w * 0.5 + 0.5;
    return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
}

// Four half-resolution taps around uv, each kept only if its stored distance (channel `distChannel`)
// matches `dist` within the reference's tolerance (2% of the distance + half a voxel). `weight` = the
// summed bilinear weight of the taps that matched; 0 means nothing there belongs to this surface.
vec4 phxFxTaps(sampler2D tex, vec2 uv, float dist, int distChannel, out float weight) {
    ivec2 size = textureSize(tex, 0);
    vec2 t = uv * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(t));
    vec2 f = t - vec2(base);
    float tolerance = 0.02 * dist + 0.0625;
    vec4 sum = vec4(0.0);
    weight = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1);
        vec4 v = texelFetch(tex, clamp(base + o, ivec2(0), size - 1), 0);
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        w *= step(abs(v[distChannel] - dist), tolerance);
        sum += v * w;
        weight += w;
    }
    return weight > 1e-4 ? sum / weight : vec4(0.0);
}

// Contact occlusion for a forward fragment (P3a): the share of AMBIENT light that reaches it past
// nearby solids, 1 = open. 1 wherever there is no matching data.
float phxContactShare(vec3 worldPos) {
    if (fx.contact.x < 0.5) return 1.0;
    vec3 relPos = worldPos - fx.cameraWorld.xyz;
    vec2 uv; float dist;
    if (!phxFxPrevUV(relPos, uv, dist)) return 1.0;
    float weight;
    vec4 v = phxFxTaps(phxContactTex, uv, dist, 1, weight);
    return weight > 0.05 ? v.r : 1.0;
}

// ---- Reflections (P5) --------------------------------------------------------------------------
// How much of its colour a surface takes from its reflection: the reference's reflectivity
// (reflection.wgsl) - metals by their gloss, everything else only at grazing angles and only if
// glossy. cosIN = dot(view ray, normal).
float phxReflectivity(float cosIN, float rough, float metal) {
    float gloss = 1.0 - rough;
    float head = metal * gloss;
    return head + exp2(-8.65617 * abs(cosIN)) * (1.0 - head) * gloss * gloss - 0.01;
}
#ifdef PHX_FRAME_UBO_HAS_SKY
// The sky a rough reflection sees: the haze gradient, bent toward half the ambient below the horizon
// (the reference's blurred_env, on this engine's sky colours).
vec3 phxSkyEnv(vec3 dir) {
    float up = clamp(dir.y, 0.0, 1.0);
    vec3 sky = mix(ubo.hazeHorizonColor, ubo.hazeZenithColor, sqrt(up));
    return mix(ubo.ambientColor * 0.5, sky, smoothstep(-0.6, 0.6, dir.y));
}
// Applies the reflection to a lit forward fragment. relPos = camera-relative position, N = shading
// normal, color = the fragment's lit colour before haze. Matte surfaces return unchanged.
vec3 phxReflect(vec3 color, vec3 relPos, vec3 N, vec3 albedo, float rough, float metal) {
    if (fx.reflection.x < 0.5) return color;
    vec3 I = normalize(relPos);
    float a = phxReflectivity(dot(I, N), rough, metal);
    if (a <= 0.03) return color;                       // REFLECTIVITY_FLOOR
    vec3 seen = phxSkyEnv(reflect(I, N)) * phxContactShare(relPos + fx.cameraWorld.xyz);
    float traced = clamp((fx.reflection.w - rough) / 0.15, 0.0, 1.0);   // SHEEN_ROUGHNESS, SHEEN_FADE
    if (traced > 0.0 && fx.reflection.y > 0.5) {
        vec2 uv; float dist;
        if (phxFxPrevUV(relPos, uv, dist)) {
            float weight;
            vec4 v = phxFxTaps(phxReflectionTex, uv, dist, 3, weight);
            if (weight > 0.05) seen = mix(seen, v.rgb, traced);
        }
    }
    return mix(color, seen * mix(vec3(1.0), albedo, metal), clamp(a, 0.0, 1.0));
}
#endif

// ---- Fog (P4), the reference's closed form (fog.wgsl) --------------------------------------------
// Extinction per metre at a world height: constant at or below fog height, exponential above it.
float phxFogSigma(float worldY) {
    return fx.fogA.x * exp(-max(worldY - fx.fogA.y, 0.0) * fx.fogA.z);
}
// Optical depth of a straight segment of length `dist` between world heights y0 and y1. Paths that
// cross the fog height are split there, as the reference does.
float phxFogDepth(float y0, float y1, float dist) {
    float density = fx.fogA.x, height = fx.fogA.y, falloff = fx.fogA.z;
    float lo = min(y0, y1), hi = max(y0, y1);
    if (hi <= height) return density * dist;
    float below = 0.0, aboveDist = dist;
    if (lo < height) {
        float frac = (height - lo) / max(hi - lo, 1e-5);
        below = density * dist * frac;
        aboveDist = dist * (1.0 - frac);
        lo = height;
    }
    float lower = density * exp(-(lo - height) * falloff);
    float span = falloff * (hi - lo);
    float above = span > 0.01 ? aboveDist * lower * (1.0 - exp(-span)) / span : aboveDist * lower * (1.0 - span * 0.5);
    return below + above;
}
// Henyey-Greenstein, the reference's form.
float phxFogPhase(float cosTheta, float g) {
    float d = max(1.0 + g * g - 2.0 * g * cosTheta, 1e-4);
    return (1.0 - g * g) / (12.566370614 * d * sqrt(d));
}

#endif
