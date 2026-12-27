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
    vec4 ambient;          // x far ambient on, y dim-light sampling threshold (0 = off), zw spare
    vec4 cameraWorld;      // xyz: the camera, world
    vec4 spare[3];
    vec4 cloudA;           // P8 clouds: coverage, density, type, erosion
    vec4 cloudB;           // bottom (m above sea level), thickness (m), 1 when the cloud image is drawn, spare
    vec4 cloudC;           // xyz: the noise offset the wind has built up (m); w spare
    vec4 air;              // weather in the air: x precipitation extinction per m (all heights), y its distance cap (m), z overcast 0..1, w spare
    mat4 lightTileViewProj;   // P3b: the main camera's view-projection the tiles were built with
    uvec4 lightTiles[2304];   // 64 x 36 tiles: x point lights 0-31, y spot lights, zw the extra point lights 0-63
} fx;

// P3b tiled light lists: which of the uploaded lights can reach this fragment's screen tile
// (x: point lights, y: spot lights; bit i = light i). Built on the CPU each frame from each light's
// bounding sphere (RenderCoordinator::updateLightTiles). The tile is found from the fragment's
// position through the MAIN camera, so a mirror pass or any other view gets the right answer or,
// off screen, every light. Off (fx.lights.w): every light, as before.
uvec4 phxLightTileMask(vec3 relPos) {
    if (fx.lights.w < 0.5) return uvec4(0xFFFFFFFFu);
    vec4 c = fx.lightTileViewProj * vec4(relPos, 1.0);
    if (c.w <= 1.0e-4) return uvec4(0xFFFFFFFFu);
    vec2 uv = c.xy / c.w * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return uvec4(0xFFFFFFFFu);
    ivec2 t = ivec2(uv * vec2(64.0, 36.0));
    return fx.lightTiles[t.y * 64 + t.x];
}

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

// ---- Weather (P7), the reference's surface treatment (weather.wgsl) -------------------------------
float phxWxHash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}
float phxWxNoise(vec2 p) {     // value noise, smooth
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = phxWxHash(vec3(i, 1.7)), b = phxWxHash(vec3(i + vec2(1.0, 0.0), 1.7));
    float c = phxWxHash(vec3(i + vec2(0.0, 1.0), 1.7)), d = phxWxHash(vec3(i + vec2(1.0, 1.0), 1.7));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
// 1 = the point is in the weather, 0 = something solid is above it (the cover map, weather_cover.frag).
// No map, or outside it: in the weather.
float phxWeatherExposed(vec3 worldPos, vec3 n) {
    if (fx.cover.w < 0.5) return 1.0;
    vec3 p = worldPos + n * 0.12;
    vec2 uv = (p.xz - fx.cover.xy) / fx.cover.z;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return 1.0;
    float cover = texelFetch(phxCoverTex, ivec2(uv * 256.0), 0).r;
    return p.y >= cover - 0.06 ? 1.0 : 0.0;
}
// Wetness, puddles and snow on a surface, before it is lit. Returns the puddle share (the caller
// flattens its normal by it). The reference's constants throughout.
float phxWeatherSurface(vec3 worldPos, vec3 n, inout vec3 albedo, inout float rough, inout float metal) {
    float wetness = fx.weatherA.x, puddles = fx.weatherA.y, snow = fx.weatherA.z;
    if (wetness <= 0.0 && puddles <= 0.0 && snow <= 0.0) return 0.0;
    float exposed = phxWeatherExposed(worldPos, n);
    float porosity = (1.0 - metal) * clamp(rough * 1.25, 0.0, 1.0);
    bool top = n.y > 0.7;
    float wet = wetness * mix(fx.weatherA.w, 1.0, exposed);
    float puddle = 0.0;
    if (top && exposed > 0.5 && puddles > 0.0) {
        float noise = 0.65 * phxWxNoise(worldPos.xz * 0.5) + 0.35 * phxWxNoise(worldPos.xz * 1.7);
        float t = 1.0 - puddles * 0.75;
        puddle = smoothstep(t, t + 0.06, noise);
        wet = max(wet, puddle);
        albedo *= mix(1.0, 0.55, puddle);          // PUDDLE_DARKENING
        rough = mix(rough, 0.06, puddle);          // PUDDLE_ROUGHNESS
    }
    albedo *= mix(1.0, 0.5, wet * porosity);       // WET_DARKENING
    rough = mix(rough, min(rough, 0.2), wet * 0.85);   // WET_GLOSS
    if (snow > 0.0 && exposed > 0.5 && n.y > -0.3) {
        vec3 voxel = floor(worldPos * 8.0 - n * 0.5);
        float h = phxWxHash(voxel);
        float chance = 0.65 * phxWxNoise(worldPos.xz * 0.35 + worldPos.y * 0.7) + 0.35 * h;
        bool lies = top ? chance <= snow * 1.25 : chance <= (snow - 0.55) * 1.6;   // SNOW_SIDE_THRESHOLD
        if (lies) {
            albedo = fx.weatherB.rgb * (0.94 + 0.06 * h);
            rough = 0.85;
            metal = 0.0;
            puddle = 0.0;
        }
    }
    return puddle;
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
// normal, color = the fragment's lit colour before haze, skyAccess = 0..1 share of open sky the
// fragment's ambient holds. Matte surfaces return unchanged.
vec3 phxReflect(vec3 color, vec3 relPos, vec3 N, vec3 albedo, float rough, float metal, float skyAccess) {
    if (fx.reflection.x < 0.5) return color;
    vec3 I = normalize(relPos);
    float a = phxReflectivity(dot(I, N), rough, metal);
    if (a <= 0.03) return color;                       // REFLECTIVITY_FLOOR
    // The sky a surface can mirror is the sky it can see: the probe field's sky access (so metal in
    // a sealed room does not turn sky-blue), times the contact share, as the reference scales its sheen.
    vec3 seen = phxSkyEnv(reflect(I, N)) * skyAccess * phxContactShare(relPos + fx.cameraWorld.xyz);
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
// The fog for a surface drawn AFTER the fog composite (water, glass, anything blended over the
// scene): the same closed-form transmittance and the constant glow, without the shaft image.
vec3 phxFogForward(vec3 color, vec3 relPos, vec3 ambientColor) {
    if (fx.fogC.y < 0.5) return color;
    float dist = length(relPos);
    float reach = min(dist, fx.fogB.w);
    float camY = fx.cameraWorld.y;
    float T = exp(-phxFogDepth(camY, camY + relPos.y / max(dist, 1e-4) * reach, reach));
    vec3 fogRadiance = fx.fogB.rgb * ambientColor * (fx.fogC.x / 3.14159265);
    color = color * T + fogRadiance * (1.0 - T);
    if (fx.air.x > 0.0) {   // precipitation haze, toward the overcast sky's brightness (fog_composite.frag)
        float Tp = exp(-fx.air.x * min(dist, fx.air.y));
        color = color * Tp + vec3(0.92, 0.95, 1.0) * fx.air.w * (1.0 - Tp);
    }
    return color;
}
// Henyey-Greenstein, the reference's form.
float phxFogPhase(float cosTheta, float g) {
    float d = max(1.0 + g * g - 2.0 * g * cosTheta, 1e-4);
    return (1.0 - g * g) / (12.566370614 * d * sqrt(d));
}

#endif
