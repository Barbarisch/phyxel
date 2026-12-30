#version 450
#extension GL_GOOGLE_include_directive : require
// decal_multiply.frag -- MULTIPLY decals (core/Decals.h "blend": "multiply"; feedback EndarSpire2 2026-12-27).
// Drawn by KinematicVoxelPipeline::renderMultiply inside the scene pass AFTER all opaque geometry, with blend
// colour = dst x src. The output is the multiplier, not a lit colour: mix(1, texture x tint, coverage), coverage =
// texture alpha x the decal's opacity (face word bits 2-9 when bit 1 is set, else 1). Multiplying the lit result
// equals multiplying the receiver's albedo under any lighting, so the decal takes the surface's own sun, shadow,
// ambient and texture -- no lighting is computed here (docs/LightingPipeline.md receiver matrix: not a receiver).
// Inputs: kinematic_voxel.vert's locations 0, 1, 3, 8.

layout(location = 0) in flat uint textureIndex;
layout(location = 1) in vec2      texCoord;
layout(location = 3) in flat uint flags;
layout(location = 8) in vec3      vTint;

layout(set = 0, binding = 1) uniform sampler2DArray textureArray;
layout(set = 0, binding = 5) uniform sampler2DArray textureArrayHi;
layout(std430, set = 0, binding = 4) readonly buffer AtlasUVBuffer {
    uint count512;
    uint fallbackIndex;
    uint count1024;
    uint _pad1;
    vec4 textureUVs[];
} atlasUVs;

#include "voxel_world.glsl"

layout(location = 0) out vec4 outColor;

void main() {
    vec4 t = phxSampleAlbedo(textureIndex, texCoord);
    float opacity = ((flags & 2u) != 0u) ? float((flags >> 2u) & 0xFFu) / 255.0 : 1.0;
    float k = clamp(t.a * opacity, 0.0, 1.0);
    outColor = vec4(mix(vec3(1.0), t.rgb * vTint, k), 1.0);
}
