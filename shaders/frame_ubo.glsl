// The frame uniform block (set 0 binding 0), whole, for the screen-effect passes. A COPY of the block
// voxel.frag declares: fields are only ever appended, so a shader may declare any prefix of it.
#ifndef PHYXEL_FRAME_UBO_GLSL
#define PHYXEL_FRAME_UBO_GLSL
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
#endif
#define PHX_FRAME_UBO_HAS_SKY 1
