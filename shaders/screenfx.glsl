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
    vec4 reflection;       // x on, y distance (m), z ceiling, w spare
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
    uvec2 p = uvec2(pixel) + salt * uvec2(107u, 239u);
    uvec2 l = uvec2(p.x * 3518319155u + p.y * 2882110345u, p.x * 2882110345u + p.y * 2360945575u) >> 8;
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

#endif
