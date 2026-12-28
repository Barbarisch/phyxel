#version 450
#extension GL_GOOGLE_include_directive : require
#include "lighting.glsl"   // shared ambient / shadow / aerial-perspective model
#include "wind.glsl"       // wind debug view (mode 3): per-pixel gust-field map on terrain

layout(location = 0) in flat uint textureIndex;  // from vertex shader
layout(location = 1) in vec2 texCoord;           // from vertex shader
layout(location = 2) in vec4 shadowCoord;        // from vertex shader
layout(location = 3) in flat uint flags;         // from vertex shader
layout(location = 4) in vec3 inNormal;           // from vertex shader
layout(location = 5) in vec3 inWorldPos;         // from vertex shader
layout(location = 6) in float vSkyLight;          // baked skylight 0..1 — SMOOTH (interpolated per-corner)
// U7 stage 2: location 7 (vBlockColor) is GONE. Block light was pinned to 0 from M0 and U3.2
// made emissive voxels real point lights, so nothing wrote it. Locations 8/9 keep their numbers;
// GLSL does not require contiguous locations, so nothing renumbers.
layout(location = 8) in vec3  vTint;              // per-voxel tint multiplier (1,1,1 = none). Decouples color from material.
layout(location = 9) in flat uint vState;         // per-voxel state: 0 normal,1 flaming,2 smoldering,3 charred,4 wet
layout(location = 10) in flat vec3 vChunkBaseAbs; // exact absolute chunk origin (varied-hash seed)
layout(location = 11) in flat vec3 vChunkBaseRel; // camera-relative chunk origin (recovers local pos)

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
    int  debugShadowMode;   // 1 = shadow-only debug view (see lighting.glsl phxShadowOnly)
    float shadowDepthRange; // world-unit depth span of the light volume (bias normalization)
    vec4  grassDisplacers[16];      // declared only to reach the cascade fields below
    vec4  grassDisplacersAux[16];
    ivec4 grassDisplacerMeta;
    // Near shadow cascade (docs/NearShadowCascade.md): tight map whose 0.0195 u texel
    // resolves blade-scale casters. Receivers take min(near, mid) — the near map's 12%
    // border fade IS the cascade blend, and mid-only casters can never vanish up close.
    mat4 biasedLightSpaceNear;
    vec4 shadowCascadeNear;   // x = range end (0 = off), y = near depthRange, z = blend halfwidth
    mat4 lightSpaceMatrixNear;      // (prefix padding to reach the atmosphere fields below)
    mat4 biasedLightSpaceFar;
    vec4 shadowCascadeFar;
    mat4 lightSpaceMatrixFar;
    // ---- Atmosphere-derived lighting + exposure (2026-08-10) --------------------------------
    // The sky is a physical scattering model now, so these come from the SAME transmittance as the
    // sun's disc and colour. exposure converts radiance to something a display can show at all.
    vec3 ambientColor;
    vec3 hazeHorizonColor;
    vec3 hazeZenithColor;
    vec3 moonDirection;
    vec3 moonColor;
    float exposure;
    int   tonemapCurve;
    vec4  skyBodyDirRadius[4];   // (prefix padding to reach occupancyBox below)
    vec4  skyBodyDisc[4];
    vec4  skyBodyLitDir[4];
    vec4  skyBodyLight[4];
    int   skyBodyCount;
    ivec4 occupancyBox;   // xyz = box min corner in CHUNK coords, w = 1 when 11/12 are real
    vec4  giProbeGrid;    // M5.1: xyz = probe (0,0,0) world position, w = spacing
    // Wind debug view (mode 3): A = dirX/dirZ/scrollX/scrollZ, B = gustScale/aniso/base/gustAmp
    // (base+gustAmp pre-multiplied by the grass master strength on the CPU). Appended AFTER the
    // lighting arc's fields (merge 2026-09-03): trailing-field rule, both sides keep their
    // prefixes valid.
    vec4 windDebugA;
    vec4 windDebugB;
    vec4 reflectClipPlane;   // S3: the reflection pass's mirror plane (camera-relative); (0,0,0,1) elsewhere
} ubo;

#include "occupancy.glsl"
#include "crack.glsl"      // progressive fracture field for damaged voxels (P4)

#define PHX_CONTACT_RECEIVER
#define PHX_FRAME_UBO_HAS_SKY 1
#include "gi_field.glsl"    // THE ambient term: probe field (ambient cube), fallback = open sky
                             // (G-141, 2026-09-17: the per-fragment sky trace is no longer a receiver term)

layout(set = 0, binding = 1) uniform sampler2DArray textureArray;     // class 0 albedo: 512px
layout(set = 0, binding = 2) uniform sampler2D shadowMap;             // mid-cascade shadow map
layout(set = 0, binding = 9) uniform sampler2D shadowMapNear;         // near cascade (fine texels)
layout(set = 0, binding = 5) uniform sampler2DArray textureArrayHi;   // class 1 albedo: 1024px
layout(set = 0, binding = 6) uniform sampler2DArray textureNormal;    // class 0 normal+rough: 512px
layout(set = 0, binding = 7) uniform sampler2DArray textureNormalHi;  // class 1 normal+rough: 1024px

// Point light (32 bytes, std430)
struct PointLightGPU {
    vec4 positionAndRadius;     // xyz = position, w = radius
    vec4 colorAndIntensity;     // xyz = color, w = intensity
    vec4 extentAndPad;          // x = local emitter extent; yzw = grouped area half-extent
    vec4 lobeCenterOffset[4];
    vec4 lobeHalfExtent[4];     // [0].w = sparse lobe count
};

// Spot light (64 bytes, std430)
struct SpotLightGPU {
    vec4 positionAndRadius;     // xyz = position, w = radius
    vec4 directionAndInnerCone; // xyz = direction, w = innerCone
    vec4 colorAndIntensity;     // xyz = color, w = intensity
    vec4 outerConeAndPadding;   // x = outerCone, yzw = padding
};

layout(std430, set = 0, binding = 3) readonly buffer LightBuffer {
    uint numPointLights;
    uint numSpotLights;
    uint numExtraPointLights;   // P3b: lights past the first 32, read only through a tile's light list
    uint _pad1;
    PointLightGPU pointLights[32];
    SpotLightGPU spotLights[16];
    PointLightGPU extraPointLights[64];
} lights;

layout(std430, set = 0, binding = 4) readonly buffer AtlasUVBuffer {
    uint count512;        // layers in the 512px (class 0) array
    uint fallbackIndex;   // placeholder layer (class 0)
    uint count1024;       // layers in the 1024px (class 1) array
    uint _pad1;
    vec4 textureUVs[];    // retained for layout compat; no longer sampled
} atlasUVs;

layout(location = 0) out vec4 outColor;   // output color

// Project a world position onto the face plane (the two axes perpendicular to the
// face normal) -> continuous in-plane coords whose integer part is the world cell.
// worldFaceUV, phxWorldPosAbs and the atlas class-select live in voxel_world.glsl, shared with
// transparent_voxel.frag so the two passes cannot drift apart (GlassTransparency.md §1).
#include "voxel_world.glsl"
// Which fragments of a static face exist (flags, cutout), the varied-tiling sample coordinates and
// the albedo sample: shared with the depth prepass (voxel_depth.frag), which must discard exactly
// what this pass discards (docs/PerfProgram2026-09.md P-DP). hash21 lives there too.
#include "voxel_surface.glsl"

// Soft shadows from local lights (LookQualityPlan P3c, lights.soft_shadows), after the reference
// (diffuse_light.wgsl): the visibility ray ends at a point jittered inside the emitter's body, a
// different point each frame (its "cube" jitter, scaled by the softness knob). Ray 1 at the jittered
// point, ray 2 at the mirrored point; only where they disagree (a penumbra) two more are traced.
// A point emitter has no body, so its half extent is zero and its shadow stays hard: 2 identical
// rays would be waste, so it takes one. The temporal resolve averages the per-frame points.
float phxSoftLightVisibility(vec3 surfaceWorld, vec3 geomNormal, vec3 centerWorld, vec3 halfExtent,
                             float emitterExtent, ivec4 occBox, uint lightSalt) {
    if (max(halfExtent.x, max(halfExtent.y, halfExtent.z)) <= 1.0e-4)
        return phxLightVisibility(surfaceWorld, geomNormal, centerWorld, emitterExtent, occBox);
    ivec2 px = ivec2(gl_FragCoord.xy);
    uint frame = uint(fx.lights.z);
    vec3 base = vec3(phxFxRand2(px, 31u + lightSalt * 5u, frame), phxFxRand2(px, 57u + lightSalt * 3u, frame).x);
    float a = phxLightVisibility(surfaceWorld, geomNormal, centerWorld + (base * 2.0 - 1.0) * halfExtent, emitterExtent, occBox);
    float b = phxLightVisibility(surfaceWorld, geomNormal, centerWorld - (base * 2.0 - 1.0) * halfExtent, emitterExtent, occBox);
    if (a == b) return a;
    const vec3 PENUMBRA_STEP = vec3(0.8191725134, 0.6710436067, 0.5497004779);   // the reference's
    float seen = a + b;
    for (int k = 1; k <= 2; ++k) {
        vec3 u = fract(base + float(k) * PENUMBRA_STEP);
        seen += phxLightVisibility(surfaceWorld, geomNormal, centerWorld + (u * 2.0 - 1.0) * halfExtent, emitterExtent, occBox);
    }
    return seen * 0.25;
}

// Sample albedo + normal/roughness for a per-face index. The index encodes the resolution
// class in bit 15 (0 = 512px, 1 = 1024px) and the within-class layer in bits 0..14. Out of
// range / sentinel (0xFFFF) indices fall back to the placeholder layer in the 512 class.
// nrm = raw 0..1 tangent-space normal (RGB), rough = roughness (A).
//
// When `varied` (materials.json "varied", static cube path only — docs/VoxelOrientation.md
// Phase A), each world cell's tile is hash-rotated (90deg step + optional flip) to break the
// per-cube grid repeat. textureGrad keeps mips correct across the per-tile rotation seam, and
// the tangent-space normal's xy is rotated to match so relief lights consistently.
void sampleVoxelPBR(uint texIndex, vec2 uv, bool varied, vec3 worldPos, vec3 faceNormal,
                    out vec4 albedo, out vec3 nrm, out float rough) {
    uint c; float L;
    phxAtlasSelect(texIndex, c, L);   // shared with the OIT pass (voxel_world.glsl)

    // Sampling coords + screen-space gradients (explicit so divergent rotation is well-defined).
    // Shared with the depth prepass (voxel_surface.glsl) so its cutout test sees the same texel.
    vec2 suv, gx, gy;
    int  rotStep;
    bool flipped;
    phxVoxelSampleCoords(uv, varied, worldPos, faceNormal, suv, gx, gy, rotStep, flipped);

    albedo = phxSampleVoxelAlbedoGrad(texIndex, suv, gx, gy);
    vec4 nr = (c == 1u) ? textureGrad(textureNormalHi, vec3(suv, L), gx, gy)
                        : textureGrad(textureNormal,   vec3(suv, L), gx, gy);
    nrm = nr.rgb;
    if (varied) {                                  // rotate tangent normal xy to match the tile
        vec2 nxy = nrm.xy * 2.0 - 1.0;
        if (flipped) nxy.x = -nxy.x;
        if      (rotStep == 1) nxy = vec2(-nxy.y, nxy.x);
        else if (rotStep == 2) nxy = -nxy;
        else if (rotStep == 3) nxy = vec2(nxy.y, -nxy.x);
        nrm.xy = nxy * 0.5 + 0.5;
    }
    rough = nr.a;
}

// Cook-Torrance GGX BRDF with metalness. F0 = 0.04 for dielectrics, lerps to albedo for
// metals (which also lose their diffuse lobe). N,V,L unit vectors; albedo linear.
vec3 pbrBRDF(vec3 N, vec3 V, vec3 L, vec3 albedo, float rough, float metallic, vec3 radiance) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float ndh = max(dot(N, H), 0.0);
    float ndv = max(dot(N, V), 1e-4);
    float vdh = max(dot(V, H), 0.0);

    float a = max(rough * rough, 1e-3);
    float a2 = a * a;
    // GGX normal distribution
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    float D = a2 / (3.14159265 * d * d);
    // Smith-GGX geometry (Schlick-Beckmann)
    float k = (a + 1.0); k = (k * k) / 8.0;
    float gv = ndv / (ndv * (1.0 - k) + k);
    float gl = ndl / (ndl * (1.0 - k) + k);
    float G = gv * gl;
    // Fresnel (Schlick): dielectric F0 = 0.04, lerping to albedo (tinted reflectance) for metals.
    // Roughness-aware grazing cap: rough surfaces (grass/dirt/stone) don't blow up to full
    // mirror reflectance at grazing angles, which otherwise produces per-texel specular sparkle
    // (fireflies) under a low sun. Glossy metal/gold keep their strong grazing specular.
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 Fgrazing = max(vec3(1.0 - rough), F0);
    vec3 F = F0 + (Fgrazing - F0) * pow(1.0 - vdh, 5.0);

    vec3 spec = (D * G) * F / (4.0 * ndv * ndl + 1e-3);
    // Rough surfaces (grass/dirt/stone, roughness >~0.8) shed their sun specular so they read
    // matte and don't sparkle from normal-map detail at the reflection hotspot. Glossy materials
    // (metal/gold, low roughness) keep their FULL specular glare. Clean matte/glossy separation.
    spec *= 1.0 - smoothstep(0.55, 0.95, rough);
    vec3 kd = (vec3(1.0) - F) * (1.0 - metallic);  // metals have no diffuse lobe
    // The Lambert 1/pi is RESTORED (2026-08-10). It used to be omitted deliberately, and the reason
    // given was sound at the time: "light intensities are authored for the prior (non-PBR) model, so
    // this keeps brightness parity". That rationale expired the moment the sun's colour and intensity
    // started coming from a physical scattering model (graphics/Atmosphere.h) — the sky is radiance
    // and the surfaces were pi times too bright relative to it, which showed up immediately as a
    // correct-looking sky above a washed-out world. A compensation for a problem that no longer
    // exists is just an error.
    // ⚠️ Point/spot light intensities WERE authored against the un-normalised term, so they are now
    // pi times dimmer and need retuning along with the fixture photometry work.
    const float kInvPi = 0.31830989;
    vec3 diffuse = kd * albedo * kInvPi;
    return (diffuse + spec) * radiance * ndl;
}

// Calculate attenuation for a light at distance d with given radius
float calcAttenuation(float d, float radius) {
    float linear = 4.5 / radius;
    float quadratic = 75.0 / (radius * radius);
    float atten = 1.0 / (1.0 + linear * d + quadratic * d * d);
    // Smooth cutoff at radius
    float falloff = clamp(1.0 - (d / radius), 0.0, 1.0);
    return atten * falloff;
}

// Point/spot intensities predate the physically-normalized Lambert diffuse
// term above. Preserve their authored brightness after the 1/pi correction;
// without this, every local fixture is exactly pi times dimmer than intended.
const float kLocalLightPhotometry = 3.14159265;

void main() {
    // MEASUREMENT PROBE (G-18, debugShadowMode 11). Return a flat colour BEFORE any shading
    // work, so the Static Geometry scope measures rasterisation + varying interpolation
    // only. Comparing mode 11 against mode 0 separates "too many fragment invocations"
    // (overdraw / quad overshading) from "each invocation is expensive" (the shader body).
    // A LOWER BOUND on the non-shader cost: the driver may also drop interpolation for
    // varyings this path never reads. Off by default; not a rendering feature.
    if (ubo.debugShadowMode == 11) { outColor = vec4(0.5, 0.5, 0.5, 1.0); return; }

    // TRANSPARENT FACES ARE DRAWN BY THE OIT PASS ONLY (transparent_voxel.frag).
    // Contract, restored: 7a36910f wrote a note here that transparent voxels render in this pass,
    // and the note was later deleted while the behaviour stayed -- which is how glass came to
    // depend on its TEXTURE having alpha < 0.1 (the cutout discard below) to be see-through at all,
    // and how a texture regen (2ea8b8d9) made it opaque without any code changing. Transparency is
    // now decided by the material's transparent bit (bit 1), never by texture alpha, and the whole
    // face goes to the blended pass -- including its crack, which that pass draws.
    // docs/GlassTransparency.md §1. Kinematic and dynamic voxels write flags = 0 and are
    // unaffected.
    if ((flags & 2u) != 0u) discard;

    // VOXEL-FOUNDATION LOD (docs/VoxelFoundationPlan.md F2.14, §3.5a point 3). Only voxfound_face*.vert set bit 23
    // (static faces' flags are 16 bits). The level is picked PER FRAGMENT from its distance -- a pure function of world
    // position and the pixel, never of chunk -- and dithered over a half-level band with the 4x4 Bayer of tiers 5/8b;
    // a quarter-level slack keeps two levels' slightly different surfaces from both discarding at one pixel (no holes
    // where levels meet). CPU reference + tests: Mesher.h lodKeeps (kLodBand 0.5, kLodSlack 0.25).
    if ((flags & (1u << 23u)) != 0u) {
        const float lodC = float(flags >> 24u) / 8.0 - 16.0;
        const int lodLevel = int((flags >> 16u) & 0xFu), lodMax = int((flags >> 20u) & 7u);
        const float lodL = log2(max(length(inWorldPos), 1e-3)) + lodC;   // inWorldPos is camera-relative
        const ivec2 bp = ivec2(gl_FragCoord.xy) & 3;
        const int bayer[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
        const float lodU = (float(bayer[bp.y * 4 + bp.x]) + 0.5) / 16.0;
        const float lodD = 0.5 * (lodU - 0.5);
        const int lodLo = clamp(int(floor(lodL - 0.25 + lodD)), 0, lodMax);
        const int lodHi = clamp(int(floor(lodL + 0.25 + lodD)), 0, lodMax);
        if (lodLevel < lodLo || lodLevel > lodHi) discard;
    }

    // Sample albedo + normal/roughness for this face (handles the mixed-res class split).
    vec4 textureColor;
    vec3 nrmRaw;
    float rough;
    // Camera-relative rendering (docs/CameraRelativeRendering.md): inWorldPos is relative,
    // so the varied hash is seeded from the reconstructed ABSOLUTE position. vChunkBaseAbs
    // is exact (integer chunk origin); (inWorldPos - vChunkBaseRel) is the local offset at
    // small magnitude, so the sum is camera-independent — rotations never re-roll.
    bool varied = ((flags >> 15u) & 1u) != 0u;
    vec3 worldPosAbs = phxWorldPosAbs(vChunkBaseAbs, inWorldPos, vChunkBaseRel);
    // VoxelFoundationPlan F5.3: a loose BODY's face (bit 16 with the LOD bit 23 clear; voxfound_body.vert) carries its
    // REST-frame world-face coordinates in texCoord, so the varied tile is picked where the voxel was when it broke
    // off and moves with the piece (worldFaceUV of (u, 0, v) with an up normal returns (u, v) unchanged).
    const bool bodyRestUV = varied && (flags & ((1u << 16u) | (1u << 23u))) == (1u << 16u);
    sampleVoxelPBR(textureIndex, texCoord, varied, bodyRestUV ? vec3(texCoord.x, 0.0, texCoord.y) : worldPosAbs,
                   bodyRestUV ? vec3(0.0, 1.0, 0.0) : inNormal, textureColor, nrmRaw, rough);

    // Per-layer material props (metallic, roughness scalar) from the atlas SSBO. Global index
    // = within-class layer, offset by count512 for the 1024 class. The authored roughness scalar
    // (materials.json) drives roughness for ALL materials — natural surfaces (grass/dirt/stone)
    // are matte, metal/gold stay glossy — and we keep a little of the map for surface variation.
    // (Previously the scalar was applied only to metals, so dielectrics used the map's roughness,
    // which read too shiny and produced a sun glare on grass.)
    uint gi = phxAtlasGlobalIndex(textureIndex);
    float metallic = 0.0;
    float emStrength = 0.0;    // masked emission: >0 = bright albedo pixels also EMIT (enchanted log)
    float emThreshold = 0.55;  // albedo luminance above which a pixel glows
    // crackStyle: fracture character, driven per material from brittleS1 (P5). 1.0 until the
    // props array is read below; the default keeps a material with no entry rendering as Stone.
    float crackStyle = 1.0;
    // STRIDE 2 since P5: [gi*2] = metallic/rough/emissive, [gi*2+1].x = crackStyle.
    if (gi < atlasUVs.count512 + atlasUVs.count1024) {
        vec4 mprops = atlasUVs.textureUVs[gi * 2u];
        crackStyle = phxCrackStyleOf(textureIndex);
        metallic = mprops.x;
        rough = mprops.y;  // authored roughness is authoritative (matte nature, glossy metal); avoids grazing-angle specular sparkle from the shiny roughness map
        emStrength = mprops.z;
        emThreshold = mprops.w;
    }

    // Per-voxel damage (flags bits 11..14) from DamageSystem accumulation. The packed value
    // carries kDamageStagesVisible+1 distinct levels spread across the field's full range
    // ({0,5,10,15} at 3 visible stages), so this still normalizes by 15.0 and the shader needs
    // no knowledge of the stage count (docs/VoxelDamageVisualization.md §2).
    float dmg = float((flags >> 11u) & 0xFu) / 15.0;
    if (dmg > 0.0) {
        // COST GATE, not a quality tier (VoxelDamageVisualization.md §4). Pristine is ~100% of voxels in any real scene
        // and this branch is spatially coherent, so the crack costs only where damage exists.
        // It bounds COST, never appearance: wherever there IS damage the detail is
        // unconditional. This is the bladesForDistance pattern.
        // Style is per material, driven from brittleS1 (P5): Glass reads dense-and-fine,
        // Steel sparse-and-wide, from the SAME numbers the physics uses to decide shatter
        // tier -- so the surface's character and the material's behaviour cannot drift apart.
        float crack = crackField(worldPosAbs, inNormal, dmg, crackStyle);

        // DARKEN THE CRACK, NOT THE FACE (VoxelDamageVisualization.md §4). The old code multiplied the entire face by
        // mix(1.0, 0.55, dmg), which is exactly why damage read as GRIME rather than fracture:
        // a uniformly dimmer stone face is a dirty stone face. Cracks are self-shadowing
        // fissures, so the darkening belongs to crack pixels only...
        textureColor.rgb *= mix(1.0, 0.18, crack);

        // ...with a whole-face term for general wear, so a battered surface still reads as worn
        // BETWEEN its cracks instead of pristine-with-lines -- and, critically, so damage stays
        // legible once the crack itself goes sub-pixel at distance. 0.78 is a deliberate middle:
        // the old flat 0.55 is what made damage read as grime, while 0.88 (the first P3 build)
        // left the upper stage steps inside the measurement noise at 16 units.
        textureColor.rgb *= mix(1.0, 0.78, dmg);

        // Roughness follows the same split: broken mineral faces inside a crack scatter far
        // more than the surface around them.
        rough = mix(rough, 1.0, max(crack, dmg * 0.25));
    }

    // Discard fully transparent fragments (cutout transparency). Threshold shared with the depth
    // prepass (voxel_surface.glsl) — the crack code above only touches rgb, so this alpha is the
    // albedo sample's alpha, which is what the prepass tests too.
    if (textureColor.a < PHX_CUTOUT_ALPHA) discard;

    // Discard mirror fragments — handled in the mirror pass (the flag test is shared, see below)
    if (phxStaticFaceSkippedByFlags(flags)) discard;
    // S3: the reflection pass keeps only the viewer's side of the mirror (a no-op elsewhere: the plane is (0,0,0,1))
    if (dot(ubo.reflectClipPlane.xyz, inWorldPos) + ubo.reflectClipPlane.w < -0.01) discard;

    bool isEmissive = (flags & 1u) != 0u;

    // Geometric normal + per-face tangent basis. Voxel faces are axis-aligned, so a stable
    // tangent is derived from the face normal; this gives correct surface relief from the
    // tangent-space normal map even if fine feature orientation is approximate per face.
    vec3 Ng = normalize(inNormal);
    vec3 up = abs(Ng.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(up, Ng));
    vec3 B = cross(Ng, T);
    vec3 nTS = normalize(nrmRaw * 2.0 - 1.0);
    vec3 N = normalize(T * nTS.x + B * nTS.y + Ng * nTS.z);

    vec3 V = normalize(ubo.cameraPosition - inWorldPos);
    vec3 albedo = textureColor.rgb * vTint;   // per-voxel tint (material texture × tint color)
    // P7 weather: wet, puddled or snowed-on surfaces change their albedo, roughness and metalness
    // BEFORE lighting, so every light and the P5 reflection see the weathered surface. A puddle is
    // flat water: it takes the face normal.
    {
        float puddle = phxWeatherSurface(inWorldPos + ubo.cameraWorld, Ng, albedo, rough, metallic);
        if (puddle > 0.0) N = normalize(mix(N, Ng, puddle));
    }

    // Per-voxel STATE visual modifiers (docs/VoxelAppearanceModel.md, Phase 2).
    // Flaming/smoldering: the mesher swapped the surface to the emissive burning_wood
    // ember texture — show it RAW (no tint) so fire colours read true, boosted so the
    // bloom pass catches it, and skip the lit path entirely.
    if (vState == 1u || vState == 2u) {
        float glow = (vState == 1u) ? 1.0 : 0.45;   // flaming bright, smoldering dim
        outColor = vec4(textureColor.rgb * ubo.emissiveMultiplier * glow, ((flags & (1u << 30)) != 0u) ? 0.15 : 1.0);
        return;
    } else if (vState == 3u) {                       // charred — dark, desaturated
        float l = dot(albedo, vec3(0.299, 0.587, 0.114));
        albedo = mix(vec3(l), albedo, 0.25) * 0.32;
    } else if (vState == 4u) {                       // wet — darker + glossier
        albedo *= 0.72;
        rough = min(rough, 0.15);
    }

    // Shadow — CONTACT-HARDENING soft shadows (PCSS). The old path was a fixed 1.5-texel
    // Poisson PCF: razor-hard edges that showed every shadow-map stair-step, an identical
    // sample pattern on every pixel (visible banding in the penumbra), and a hard cutoff at
    // the map border. Three changes, in order of visual impact:
    //   1. BLOCKER SEARCH -> variable penumbra. Real shadows are sharp where the occluder
    //      touches the receiver and blur with separation; a constant-width filter is the
    //      single most "CG" thing about a shadow. Penumbra scales with occluder distance.
    //   2. PER-PIXEL ROTATION of the Poisson disk (interleaved gradient noise). A fixed disk
    //      repeats its pattern across the screen and reads as banding once the filter is
    //      wide enough to matter; rotating each pixel turns that into fine dither.
    //   3. BORDER FADE. Beyond the fitted volume there is no shadow data, and snapping to
    //      fully-lit drew a visible line across the ground at the shadow distance.
    // Shadow: contact-hardening PCSS from the shared model (lighting.glsl). Bias,
    // penumbra, per-pixel dither rotation and border fade all live there, so this pass
    // cannot drift from grass/foliage the way five hand-synced copies did.
    // BISECT PROBE 12 (G-18): everything up to and including albedo/normal sampling has run.
    // mode12 - mode11 = the texture cost (two textureGrad calls per fragment).
    if (ubo.debugShadowMode == 12) { outColor = vec4(textureColor.rgb, 1.0); return; }

    float shadowFactor = 1.0;
    if (!isEmissive) {
        float ndlForBias = dot(N, normalize(-ubo.sunDirection));
        shadowFactor = phxShadowPCSS(shadowMap, shadowCoord, ndlForBias, gl_FragCoord.xy,
                                     ubo.shadowDepthRange);
        // Near cascade: min-compose with the fine map inside its range. min() = union of
        // shadows, so casters recorded only in one map (grass = near-only; foliage =
        // mid-only) still shade correctly, and the near map's border fade blends the split.
        if (ubo.shadowCascadeNear.x > 0.0 &&
            dot(inWorldPos, inWorldPos) <
                ubo.shadowCascadeNear.x * ubo.shadowCascadeNear.x) {
            const float kNearNormalOffset = 0.05;   // finer texels need less receiver offset
            vec4 nearCoord = ubo.biasedLightSpaceNear *
                             vec4(inWorldPos + N * kNearNormalOffset, 1.0);
            shadowFactor = min(shadowFactor,
                               phxShadowPCSS(shadowMapNear, nearCoord, ndlForBias,
                                             gl_FragCoord.xy, ubo.shadowCascadeNear.y));
        }
    }

    if (isEmissive) {
        // Tint the self-illumination by the block's own emitted colour (its baked block-light hue)
        // so a blue-glow block reads blue, a green one green, etc. — not just the texture colour.
        // U7 stage 2: was vBlockColor, which had been a constant 0 since M0 -- so `m` was always
        // below the 0.05 floor and this ALREADY fell back to white. Using the per-voxel tint is
        // behaviour-identical for untinted voxels and strictly better for tinted ones.
        // ⚠️ NOT restored: material-level emissive hue. A `glow_blue` block with no per-voxel tint
        // still self-illuminates white, because the material's colorTint is not carried into this
        // shader. U3.2 already reads that CPU-side for the light colour; carrying it here is the
        // fix, logged rather than silently lost.
        vec3 tint = vTint;
        float m = max(tint.r, max(tint.g, max(tint.b, 0.001)));
        tint = (m > 0.05) ? tint / m : vec3(1.0);  // hue only; fall back to white if unknown
        outColor = vec4(albedo * ubo.emissiveMultiplier * phxEmissiveBrightnessOf(textureIndex) * tint, ((flags & (1u << 30)) != 0u) ? 0.15 : 1.0);
        return;
    }

    // BISECT PROBE 13 (G-18): albedo + BOTH shadow cascades have run, ambient has not.
    // mode13 - mode12 = the shadow sampling cost (phxShadowPCSS, twice inside the near range).
    if (ubo.debugShadowMode == 13) { outColor = vec4(vec3(shadowFactor) * textureColor.rgb, 1.0); return; }

    // AMBIENT = the probe field (gi_field.glsl), evaluated for this fragment's shading normal.
    // Rule R2: one ambient formula, one owner. Sky access is not a separate scalar any more: the
    // only consumers that still want a 0..1 "how enclosed" gate (unshadowed moonlight, direct sun
    // where the cascades have no coverage) derive it from the ambient itself.
    // BISECT PROBE 16: identical general receiver without its up-to-eight short
    // surface-to-probe occupancy marches. BISECT PROBE 20 removes them only for geometric
    // top faces; the shading normal and all ambient-cube lobes remain unchanged. Both are
    // diagnostic only; mode 0 retains the leak guard.
    bool noAmbientVisibility = ubo.debugShadowMode == 16 ||
        (ubo.debugShadowMode == 20 && Ng.y > 0.999);
    vec3  ambientLight = noAmbientVisibility
        ? phxAmbientNoVisibility(inWorldPos + ubo.cameraWorld, N, ubo.occupancyBox, ubo.giProbeGrid, ubo.ambientColor)
        : phxAmbient(inWorldPos + ubo.cameraWorld, N, ubo.occupancyBox, ubo.giProbeGrid, ubo.ambientColor);
    float skyAcc       = phxSkyAccessOf(ambientLight, N, ubo.ambientColor);
    // BISECT PROBE 14 (G-18): + ambient. mode14 - mode13 = the ambient probe lookup, which
    // should agree with the independent GI on/off A/B in rv_perf3.json.
    if (ubo.debugShadowMode == 14 || ubo.debugShadowMode == 16 || ubo.debugShadowMode == 20) {
        outColor = vec4(ambientLight * textureColor.rgb, 1.0); return;
    }
    // Each lighting term is ALSO captured on its own so the debug views below can show one
    // system at a time. Three systems light this engine and they disagree about geometry (sun =
    // rasterized shadow maps, per fragment; baked sky/block = one value per CUBE cell; forward
    // point/spot = per fragment, no occlusion). Telling them apart by eye is guesswork, and
    // guessing is what made an interior-light bug take days.
    vec3 dbgAmbient = ambientLight * albedo;
    vec3  color = dbgAmbient;

    // Sun (directional) — the KEY light. Cook-Torrance, N·L shading, shadow-mapped. Gated by
    // sky access (curved) so surfaces with no sky exposure don't receive direct sun. This is
    // what casts shadows across the scene whenever the sun isn't directly overhead.
    vec3 sunL = normalize(-ubo.sunDirection);
    vec3 dbgDirect = pbrBRDF(N, V, sunL, albedo, rough, metallic, ubo.sunColor) * shadowFactor
                   * phxSunGate(skyAcc, shadowCoord);   // G-135: the map decides direct sun; skyAcc only beyond its coverage
    color += dbgDirect;

    // Moonlight — the same directional model, fed by the atmosphere's phase-scaled moonlight colour,
    // so a new moon contributes literally nothing and a full moon reads clearly. Without this the
    // night sky was rendered but the WORLD was not lit by it: measured at 98% of the frame crushed to
    // black, with a full moon and a new moon producing identical frames.
    // ⚠️ Deliberately NOT multiplied by shadowFactor. The shadow cascades are fitted to the SUN's
    // direction, so at night that map describes a light source below the horizon and applying it to
    // the moon would stamp sun-shaped shadows from the wrong direction. Unshadowed moonlight is the
    // standard approximation and it is dim enough (~3.5% of sunlight) to be unobjectionable; fitting
    // the cascades to whichever body is dominant is the follow-up that earns real moon shadows.
    if (ubo.moonColor.b > 0.0) {
        vec3 m = pbrBRDF(N, V, normalize(-ubo.moonDirection), albedo, rough, metallic,
                         ubo.moonColor) * skyAcc;   // unshadowed, so the field's enclosure gate stands in
        color += m;
        dbgDirect += m;   // moon is the same directional system as the sun
    }

    // Baked COLOURED block light from emissive voxels (torches/glow/crystals). Omnidirectional
    // fill (the bake stores no direction, like a lightmap) carrying each source's own colour, so a
    // glow block lights its room warm, a blue crystal blue, etc. Independent of sky access, so it's
    // the light source indoors / at night. Per-channel convex falloff for a natural rolloff.
    vec3 dbgBlock = vec3(0.0);   // U7 stage 2: block light no longer exists
    color += dbgBlock;

    // BISECT PROBE 15 (G-18): + sun and moon, BEFORE the forward point/spot lights.
    // mode15 - mode14 = the directional PBR cost; mode0 - mode15 = the light loops + fog.
    if (ubo.debugShadowMode == 15) { outColor = vec4(color, 1.0); return; }

    // Point lights
    // G-18 probes: 17 skips the visibility MARCH but keeps every gate and the BRDF, so
    // mode0 - mode17 is the march alone; 18 reports how many marches this fragment ran,
    // which decides whether the answer is "too many lights" or "too costly per light".
    const bool kSkipMarch  = (ubo.debugShadowMode == 17);
    const bool kCountOnly  = (ubo.debugShadowMode == 18);
    // Probe 20: how many in-range lights actually CONTRIBUTE anything, at three visibility
    // thresholds. The gate today is dist < radius, but the attenuation curve reaches 2.3% of
    // peak at half the radius and 0.38% at 80% - so "in range" and "visible" are very
    // different questions, and the answer decides whether a contribution cutoff is enough.
    const bool kContribOnly = (ubo.debugShadowMode == 20);
    float dbgMarchCount = 0.0;
    vec3  dbgContribCount = vec3(0.0);   // counts above 1/255, 1/1024, 1/4096
    vec3 dbgForward = vec3(0.0);

    // A finite emitter needs more than one endpoint to avoid a binary polygon edge, but applying
    // that second march to every area light makes cost scale with the authored fixture count. Pick
    // the strongest facing area source for this fragment; this caps soft visibility at one extra
    // march while placing it on the shadow whose transition is most visible.
    // P3b: point light i is lights.pointLights[i] for i < 32 and lights.extraPointLights[i - 32] past
    // that. The extras exist only while the tiled lists are on, and a tile's bits say which reach here.
    #define PL(i, field) ((i) < 32u ? lights.pointLights[i].field : lights.extraPointLights[(i) - 32u].field)
    const uint pointEnd = 32u + (fx.lights.w > 0.5 ? min(lights.numExtraPointLights, 64u) : 0u);
    uint softAreaLight = 0xFFFFFFFFu;
    float softAreaScore = 0.0;
    const uvec4 lightTiles = phxLightTileMask(inWorldPos);   // P3b: lights that can reach this screen tile
    if (!kSkipMarch && !kCountOnly && !kContribOnly) {
        for (uint i = 0u; i < pointEnd; ++i) {
            if (i < 32u && i >= lights.numPointLights) continue;
            if (((i < 32u ? lightTiles.x >> i : (i < 64u ? lightTiles.z >> (i - 32u) : lightTiles.w >> (i - 64u))) & 1u) == 0u) continue;
            vec3 halfExtent = PL(i, extentAndPad).yzw;
            bool hasArea = max(halfExtent.x, max(halfExtent.y, halfExtent.z)) > (0.5 / 8.0) ||
                           PL(i, lobeHalfExtent[0].w) > 0.5;
            if (!hasArea) continue;
            vec3 toCenter = PL(i, positionAndRadius).xyz - inWorldPos;
            float centerDist = length(toCenter);
            float radius = PL(i, positionAndRadius).w;
            if (centerDist >= radius || dot(N, toCenter) <= 0.0) continue;
            float score = PL(i, colorAndIntensity).w *
                          calcAttenuation(centerDist, radius) *
                          max(PL(i, colorAndIntensity).r,
                              max(PL(i, colorAndIntensity).g,
                                  PL(i, colorAndIntensity).b));
            if (score > softAreaScore) {
                softAreaScore = score;
                softAreaLight = i;
            }
        }
    }
    for (uint i = 0u; i < pointEnd; i++) {
        if (i < 32u && i >= lights.numPointLights) continue;
        if (((i < 32u ? lightTiles.x >> i : (i < 64u ? lightTiles.z >> (i - 32u) : lightTiles.w >> (i - 64u))) & 1u) == 0u) continue;
        vec3 lightCenter = PL(i, positionAndRadius).xyz;
        // Grouped ceiling strips remain a visible extended source while using
        // one budget slot. Shade from the nearest point of their axis-aligned
        // emitter box; ordinary point lights upload a zero half-extent.
        vec3 areaHalf = PL(i, extentAndPad).yzw;
        vec3 lightPos, visibilityCenter, visibilityHalfExtent;
        vec4 lobeCenterOffset[4], lobeHalfExtent[4];
        if (i < 32u) { lobeCenterOffset = lights.pointLights[i].lobeCenterOffset; lobeHalfExtent = lights.pointLights[i].lobeHalfExtent; }
        else { lobeCenterOffset = lights.extraPointLights[i - 32u].lobeCenterOffset; lobeHalfExtent = lights.extraPointLights[i - 32u].lobeHalfExtent; }
        phxSparseAreaLightDomain(lightCenter, areaHalf,
            lobeCenterOffset,
            lobeHalfExtent, inWorldPos,
            lightPos, visibilityCenter, visibilityHalfExtent);
        float radius = PL(i, positionAndRadius).w;
        vec3 lightColor = PL(i, colorAndIntensity).xyz;
        float intensity = PL(i, colorAndIntensity).w;
        vec3 toLight = lightPos - inWorldPos;
        float dist = length(toLight);
        if (dist < radius) {
            vec3 ldir = toLight / max(dist, 1.0e-4);
            // Skip the trace when the surface faces away: pbrBRDF already returns black there, so
            // tracing would cost a march to change nothing. This is also why the reported
            // "wall lit from inside" bug was never the BRDF's fault — it is geometry the light
            // reaches around, which only a visibility term can cut.
            if (dot(N, ldir) > 0.0) {
                float atten = calcAttenuation(dist, radius);
                float contribution = intensity * atten * max(lightColor.r, max(lightColor.g, lightColor.b));
                {   // contribution BEFORE any march - exactly what a cheap gate could test
                    float c = contribution;
                    if (c > 1.0 / 255.0)  dbgContribCount.r += 1.0;
                    if (c > 1.0 / 1024.0) dbgContribCount.g += 1.0;
                    if (c > 1.0 / 4096.0) dbgContribCount.b += 1.0;
                }
                // Evaluate the exact unoccluded result once. A per-light
                // one-display-step cutoff is not safe: many individually tiny
                // lights can add into a visible result. Divide that step by the
                // whole uploaded set, so even the worst-case sum of every
                // omitted source stays below one 8-bit step. Visibility is
                // binary, so tracing can only keep or remove this value.
                vec3 unoccluded = pbrBRDF(N, V, ldir, albedo, rough, metallic,
                                          lightColor * intensity * atten * kLocalLightPhotometry);
                float lightCount = max(float(lights.numPointLights + lights.numSpotLights + (pointEnd - 32u)), 1.0);
                if (max(unoccluded.r, max(unoccluded.g, unoccluded.b)) <=
                    1.0 / (255.0 * lightCount)) continue;
                // P3b dim-light sampling (lights.dim_sampling): a light worth less than the threshold
                // here is traced with chance share / threshold and weighted back by 1 / chance, so the
                // expected light is unchanged, no sample exceeds the threshold, and the marches for the
                // many dim lights of a lit street fall with their dimness. The temporal resolve averages it.
                if (fx.ambient.y > 0.0) {
                    float m = max(unoccluded.r, max(unoccluded.g, unoccluded.b));
                    if (m < fx.ambient.y) {
                        float chance = m / fx.ambient.y;
                        if (phxFxRand2(ivec2(gl_FragCoord.xy), 300u + i, uint(fx.lights.z)).x >= chance) continue;
                        unoccluded /= chance;
                    }
                }
                dbgMarchCount += 1.0;
                float vis = 1.0;
                bool softLocal = fx.lights.x > 0.5 && PL(i, extentAndPad).x >= 0.0;   // negative extent = a no-shadow light (PointLight::castsShadows): plain path, which returns 1
                if (!kSkipMarch && !kCountOnly && !kContribOnly) {
                    if (softLocal) {
                        float body = PL(i, extentAndPad).x;
                        vec3 halfExtent = max(max(visibilityHalfExtent - vec3(0.5 / 8.0), vec3(0.0)), vec3(body * 0.5)) * fx.lights.y;
                        vis = phxSoftLightVisibility(inWorldPos + ubo.cameraWorld, Ng, visibilityCenter + ubo.cameraWorld,
                                                     halfExtent, body, ubo.occupancyBox, i);
                    } else if (i == softAreaLight) {
                        vis = phxAreaLightVisibility(inWorldPos + ubo.cameraWorld, Ng,
                                                     lightPos + ubo.cameraWorld,
                                                     visibilityCenter + ubo.cameraWorld,
                                                     visibilityHalfExtent,
                                                     PL(i, extentAndPad).x,
                                                     ubo.occupancyBox);
                    } else {
                        vis = phxLightVisibility(inWorldPos + ubo.cameraWorld, Ng,
                                                 lightPos + ubo.cameraWorld,
                                                 PL(i, extentAndPad).x,
                                                 ubo.occupancyBox);
                    }
                }
                if (vis > 0.0) dbgForward += softLocal ? unoccluded * vis : unoccluded;
            }
        }
    }

    // Spot lights
    for (uint i = 0u; i < lights.numSpotLights && i < 16u; i++) {
        if ((lightTiles.y & (1u << i)) == 0u) continue;
        vec3 lightPos = lights.spotLights[i].positionAndRadius.xyz;
        float radius = lights.spotLights[i].positionAndRadius.w;
        vec3 spotDir = normalize(lights.spotLights[i].directionAndInnerCone.xyz);
        float innerCone = lights.spotLights[i].directionAndInnerCone.w;
        vec3 lightColor = lights.spotLights[i].colorAndIntensity.xyz;
        float intensity = lights.spotLights[i].colorAndIntensity.w;
        float outerCone = lights.spotLights[i].outerConeAndPadding.x;
        vec3 toLight = lightPos - inWorldPos;
        float dist = length(toLight);
        if (dist < radius) {
            vec3 ldir = toLight / dist;
            float theta = dot(-ldir, spotDir);
            float spotFactor = smoothstep(outerCone, innerCone, theta);
            // Trace only inside the cone and on facing surfaces — outside either, the contribution
            // is already zero and a march would be pure cost.
            if (spotFactor > 0.0 && dot(N, ldir) > 0.0) {
                float atten = calcAttenuation(dist, radius);
                float contribution = intensity * atten * spotFactor *
                                     max(lightColor.r, max(lightColor.g, lightColor.b));
                vec3 unoccluded = pbrBRDF(N, V, ldir, albedo, rough, metallic,
                                          lightColor * intensity * atten * spotFactor * kLocalLightPhotometry);
                float lightCount = max(float(lights.numPointLights + lights.numSpotLights), 1.0);
                if (max(unoccluded.r, max(unoccluded.g, unoccluded.b)) <=
                    1.0 / (255.0 * lightCount)) continue;
                dbgMarchCount += 1.0;
                bool softLocal = fx.lights.x > 0.5;
                float body = lights.spotLights[i].outerConeAndPadding.y;
                float vis = (kSkipMarch || kCountOnly) ? 1.0
                          : softLocal ? phxSoftLightVisibility(inWorldPos + ubo.cameraWorld, Ng, lightPos + ubo.cameraWorld,
                                                               vec3(body * 0.5) * fx.lights.y, body, ubo.occupancyBox, 64u + i)
                          : phxLightVisibility(inWorldPos + ubo.cameraWorld, Ng,
                                               lightPos + ubo.cameraWorld,
                                               lights.spotLights[i].outerConeAndPadding.y, ubo.occupancyBox);
                if (vis > 0.0) dbgForward += softLocal ? unoccluded * vis : unoccluded;
            }
        }
    }
    color += dbgForward;
    // PROBE 18: marches performed by THIS fragment, linear in R (count/32), so a readback
    // with the tone curve off recovers the number. G = 1 marks "some light was in range".
    if (kCountOnly) { outColor = vec4(dbgMarchCount / 32.0, dbgMarchCount > 0.0 ? 1.0 : 0.0, 0.0, 1.0); return; }
    // PROBE 20: R/G/B = how many in-range lights clear 1/255, 1/1024, 1/4096 of a unit
    // contribution. Alpha marks a fragment that had ANY light in range, so empty pixels are
    // excluded from the average. Read with the tone curve off.
    if (kContribOnly) { outColor = vec4(dbgContribCount / 32.0, dbgMarchCount > 0.0 ? 1.0 : 0.0); return; }

    // BISECT PROBE 16 (G-18): + the point/spot light loops, which each run a
    // phxLightVisibility occupancy march PER LIGHT PER FRAGMENT (up to 32 + 16).
    // mode16 - mode15 is that cost; mode0 - mode16 is fog/haze/tonemap.
    if (ubo.debugShadowMode == 16) { outColor = vec4(color, 1.0); return; }

    // Masked emission (docs/MaskedEmissiveSpec.md): the surface above was lit NORMALLY; now ADD glow
    // from the bright pixels of the albedo (e.g. an enchanted log's cracks) without a per-face flag.
    // The glow colour is the albedo's own bright pixels, boosted by emissiveMultiplier so the bloom
    // pass catches it. emStrength==0 for ordinary materials -> no cost effect.
    if (emStrength > 0.0) {
        float luma = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
        float e = smoothstep(emThreshold, 1.0, luma) * emStrength;
        color += e * albedo * ubo.emissiveMultiplier;
    }

    // P5 reflections (reflect.environment / reflect.screen): glossy and metal surfaces take part of
    // their colour from what lies along the mirror direction. Matte surfaces are untouched.
    color = phxReflect(color, inWorldPos, N, albedo, rough, metallic, skyAcc);

    // Aerial perspective (shared curve - lighting.glsl). inWorldPos is ALREADY
    // camera-relative in this pass, so it IS the camera->fragment vector.
    color = phxAerialPerspective(color, inWorldPos, ubo.sunDirection, ubo.sunColor, ubo.hazeHorizonColor, ubo.hazeZenithColor);

    // Debug view 10 — WIND FIELD MAP: the terrain itself painted by the gust field, white
    // (calm) -> red -> black (peak), evaluated per PIXEL with the exact windGustAtEx the
    // grass runs. This is the ground truth for the field's SHAPE: mode 2's per-blade colouring
    // cannot show whether a front is a line or a wave (blades are noisy, sub-pixel at distance,
    // and end-on from above). Grass hides itself in this mode so the map is unobstructed.
    // (Was mode 3 pre-merge; the lighting arc's per-system views own 3-9.)
    if (ubo.debugShadowMode == 10) {
        // Absolute world position, wrapped to the hash domain (same recipe as the varied hash:
        // camera-relative fragment pos minus relative chunk origin recovers the chunk-local
        // offset exactly, then the absolute origin re-anchors it).
        vec3 wpAbs = vChunkBaseAbs + (inWorldPos - vChunkBaseRel);
        float g = windGustAt(mod(wpAbs.xz, 2048.0), ubo.windDebugA.zw, ubo.windDebugA.xy,
                             ubo.windDebugB.x, ubo.windDebugB.y);
        // Ramp on the RAW field value (not the amplitude-scaled lean): the map's job is the
        // field's SHAPE, and thresholds tied to speed/gustAmp washed it out to near-white at
        // moderate settings. g = gust^2 in [0,1], typical swing ~0.05-0.55 (probe measured).
        vec3 c = mix(vec3(1.0), vec3(0.85, 0.05, 0.05), smoothstep(0.06, 0.30, g));
        c      = mix(c, vec3(0.0),                      smoothstep(0.32, 0.60, g));
        outColor = vec4(c, 1.0);
        return;
    }
    // Debug view 19 - CRACK FIELD: the raw fracture field, greyscale, with NO albedo, NO
    // lighting and NO whole-face wear term. Black = intact, white = fully open crack.
    //
    // Added because the field could not be measured through a shaded frame. Pixel statistics
    // failed to detect a deliberately chunk-seeded crack (see docs/VoxelDamageVisualization.md
    // §6, §9), for two reasons that are properties of the observable rather than bugs in the
    // attempts: a pattern RESTART does not change brightness, so every level-based statistic is
    // blind to it; and the stone albedo is high-frequency noise that swamps structure at pixel
    // scale. Stripping albedo and lighting removes both. (Measured in this view: a uv-seeded
    // crack shows as REPETITION between same-sized merge rects, not as a break at the seam.)
    //
    // Deliberately shows the field at FULL STRENGTH regardless of stage, so the PATTERN can be
    // judged independently of how far along the damage is. It also renders on pristine voxels
    // (stage 0), which the shipped path skips - that is the point: continuity across a
    // damaged/undamaged boundary is exactly what a seam test needs to see.
    //
    // MODE 19, not 11 (2026-09-23). This view was mode 11 on the crack branch; main independently
    // took 11 for the G-18 rasterisation probe (flat grey, returned at the TOP of main()), and the
    // merge combined both without a textual conflict -- so the probe returned first and this view
    // silently never ran. 19 is the first number neither side uses.
    if (ubo.debugShadowMode == 19) {
        float c = crackField(worldPosAbs, inNormal, 1.0, crackStyle);
        outColor = vec4(vec3(c), 1.0);
        return;
    }
    // Debug view 2 is the GRASS WIND ramp. Everything that is not grass must go flat and
    // dark, or the shadow-only view underneath drowns the signal it exists to show.
    if (ubo.debugShadowMode == 2) { outColor = vec4(0.05, 0.05, 0.06, 1.0); return; }
    if (ubo.debugShadowMode == 1) { outColor = phxShadowOnly(shadowFactor); return; }

    // ---- PER-SYSTEM LIGHTING VIEWS (3..7) ------------------------------------------------
    // Show ONE lighting system at a time, so "which of the three lit this surface" is read off
    // the screen instead of inferred. Aerial perspective is deliberately NOT applied to these —
    // they are the raw contribution, not the final look.
    //
    //   3 SKY ACCESS   the probe field's enclosure gate for this fragment (ambient luminance over
    //                  the open-sky answer for the same normal), greyscale, no albedo.
    //   4 PROBE FIELD  validity view: R = a visible valid probe found, G = inside the grid,
    //                  B = the field is readable. G+B without R = floor-only fallback.
    //   5 FORWARD      point + spot lights only. These do NO occlusion test of any kind, so
    //                  anything lit here was lit without regard to walls.
    //   6 DIRECT       sun + moon, shadow-mapped against real geometry (sub-voxel accurate).
    //   7 AMBIENT      the probe-field ambient term (x albedo).
    if (ubo.debugShadowMode == 3) { outColor = vec4(vec3(skyAcc), 1.0); return; }
    // Mode 4 was the BLOCK-LIGHT view (deleted, U7); since G-141 it is the probe-field validity view.
    if (ubo.debugShadowMode == 4) {
        // PROBE-FIELD VALIDITY view: R = a visible valid probe neighbour was found, G = inside the
        // grid, B = the field is flagged readable (bit 3). A surface that is G+B without R is on
        // the floor-only fallback (a pocket the 2 u lattice cannot reach).
        vec3 irrT; float edgeT; bool inGridT;
        float got = phxGiIrradiance(inWorldPos + ubo.cameraWorld, N, ubo.occupancyBox, ubo.giProbeGrid,
                                    true, irrT, edgeT, inGridT) ? 1.0 : 0.0;
        outColor = vec4(got, inGridT ? 1.0 : 0.0, ((ubo.occupancyBox.w & 8) != 0) ? 1.0 : 0.0, 1.0); return;
    }
    if (ubo.debugShadowMode == 5) { outColor = vec4(dbgForward, 1.0); return; }
    if (ubo.debugShadowMode == 6) { outColor = vec4(dbgDirect, 1.0); return; }
    if (ubo.debugShadowMode == 7) { outColor = vec4(dbgAmbient, 1.0); return; }
    // Mode 8 — OCCUPANCY HIT (M1 gate). Asks the GPU occupancy about the fragment's own position,
    // stepped slightly ALONG the surface normal into the solid, so a surface reports the matter it
    // belongs to rather than the air in front of it.
    //   red   = the occupancy agrees this surface is made of solid matter. EXPECTED everywhere a
    //           chunk voxel is drawn, at cube, subcube and microcube resolution alike.
    //   green = a surface IS drawn here but the occupancy says its own cell is empty. That is a
    //           DISAGREEMENT between the mesh and the occupancy, not a normal partial cell —
    //           green is the defect colour, and a healthy scene has none. (Gap 15 in
    //           StructurePipelineGaps.md — remove_subcube desyncing the grid — makes green.)
    //   blue  = outside the covered box, or occupancy not resident: reads as "no occlusion".
    // NOTE: the probe steps HALF A MICRO CELL along -N into the surface, so a 2-micro wall or a
    // 3-micro floor reads red on its own faces. Partial cells are not visible as green here; they
    // are proven instead by /api/debug/light_occupancy's per-micro counts, which report exactly
    // how many of a cell's native micro cells are filled.
    if (ubo.debugShadowMode == 8) {
        if ((ubo.occupancyBox.w & 1) == 0) { outColor = vec4(0.0, 0.0, 1.0, 1.0); return; }
        // inWorldPos is CAMERA-RELATIVE (every GPU position is world - camera); cameraWorld puts
        // it back into absolute world space, which is what the occupancy is indexed by.
        int density = phxOccMicroPerAxis(ubo.occupancyBox);
        vec3 probe = inWorldPos + ubo.cameraWorld - N * (0.5 / float(density));
        ivec3 wm = ivec3(floor(probe * float(density)));
        bool solid = phxOccupancySolid(wm, ubo.occupancyBox);
        // Distinguish "outside the box" from "inside but empty": re-ask at the same cell with the
        // guard already checked, and use the directory reach as the box test.
        int microPerChunk = 32 * density;
        ivec3 cc = ivec3(phxFloorDiv(wm.x, microPerChunk),
                         phxFloorDiv(wm.y, microPerChunk),
                         phxFloorDiv(wm.z, microPerChunk)) - ubo.occupancyBox.xyz;
        bool inBox = cc.x >= 0 && cc.x < PHX_OCC_DIR_X && cc.y >= 0 && cc.y < PHX_OCC_DIR_Y &&
                     cc.z >= 0 && cc.z < PHX_OCC_DIR_Z;
        if (!inBox)  { outColor = vec4(0.0, 0.0, 1.0, 1.0); return; }
        outColor = solid ? vec4(1.0, 0.0, 0.0, 1.0) : vec4(0.0, 1.0, 0.0, 1.0);
        return;
    }
    // Mode 9 — CELL FILL CLASS. Asks the GPU occupancy about all native micro cells of the cube this
    // fragment belongs to and classifies the native cells, so that "the shader can read a PARTIALLY filled
    // cell" is answerable from the GPU side rather than only from the CPU mirror.
    //   red   = fully solid cell (density^3 / density^3)
    //   GREEN = PARTIAL (1..728) — the case the old one-value-per-cell lighting could not
    //           represent, and the direct cause of the interior wall-base black band
    //   black = empty cell        blue = uncovered / not resident
    // Deliberately colour CLASSES, not a gradient: this output passes through AgX, so an intensity
    // ramp would not survive to be measured, whereas class colours are still separable by
    // dominant channel. Up to 729 lookups per fragment is heavy and runs ONLY in this mode.
    if (ubo.debugShadowMode == 9) {
        if ((ubo.occupancyBox.w & 1) == 0) { outColor = vec4(0.0, 0.0, 1.0, 1.0); return; }
        int density = phxOccMicroPerAxis(ubo.occupancyBox);
        vec3 probe = inWorldPos + ubo.cameraWorld - N * (0.5 / float(density));
        ivec3 cubeW = ivec3(floor(probe));
        ivec3 cc = ivec3(phxFloorDiv(cubeW.x, 32), phxFloorDiv(cubeW.y, 32),
                         phxFloorDiv(cubeW.z, 32)) - ubo.occupancyBox.xyz;
        if (cc.x < 0 || cc.x >= PHX_OCC_DIR_X || cc.y < 0 || cc.y >= PHX_OCC_DIR_Y ||
            cc.z < 0 || cc.z >= PHX_OCC_DIR_Z) { outColor = vec4(0.0, 0.0, 1.0, 1.0); return; }
        int filled = 0;
        int total = density * density * density;
        for (int i = 0; i < 729; ++i) {
            if (i >= total) break;
            ivec3 inC = ivec3(i % density, (i / density) % density,
                              i / (density * density));
            if (phxOccupancySolid(cubeW * density + inC, ubo.occupancyBox)) ++filled;
        }
        if (filled == 0)        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        else if (filled == total) outColor = vec4(1.0, 0.0, 0.0, 1.0);
        else                    outColor = vec4(0.0, 1.0, 0.0, 1.0);
        return;
    }

    // The scene image's alpha is how far the temporal resolve may trust its history here: 1 = a surface
    // that only the camera moves, PHX_MOVER_STILLNESS = one that moves by itself and has no motion data
    // yet (LookQualityPlan P2a; the reference keeps the same value in its colour alpha, WATER_REACTIVE).
    // Opaque pipelines do not blend, so alpha is free to carry it.
    // A still surface writes exactly 1: the texture's own alpha is a few steps under 1 after block
    // compression, which read as a few percent of 'mover' on every wall.
    outColor = vec4(color, ((flags & (1u << 30)) != 0u) ? 0.15 : 1.0);
}
