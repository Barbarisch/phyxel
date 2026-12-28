#version 450
//
// kinematic_voxel.vert — Procedural face shader for KinematicVoxelObjects.
//
// Each INSTANCE represents one face of one voxel. The CPU uploads 6 face
// instances per voxel (all faces — back-face culling handles occlusion).
// gl_VertexIndex (0-5) selects the two triangles that form the quad.
//
// Push constant:  mat4 modelMatrix  (one per draw call = one KinematicVoxelObject)
// Instance attrs: localPosition, scale, uvOffset, textureIndex, faceId
// UBO:            shared set-0 UBO (view, proj, lighting — same as voxel.frag)
// Fragment:       voxel.frag (unchanged)
//
// Winding: CW triangles survive (cullMode=CULL_FRONT, frontFace=CCW)
// matching the dynamic_voxel pipeline convention.
//

// Per-instance attributes (one per face)
layout(location = 0) in vec3  inLocalPosition;  // voxel center in hinge-local space
layout(location = 1) in vec3  inScale;           // per-axis scale: (1,1,1) = full cube, (1,1,0.125) = thin
layout(location = 2) in vec2  inUvOffset;        // UV min of this face's sub-rectangle
layout(location = 5) in vec2  inUvScale;         // per-axis UV span (sub-tile = voxel scale; projected = object fraction)
layout(location = 3) in uint  inTextureIndex;    // atlas texture index
layout(location = 4) in uint  inFaceId;          // 0=+Z  1=-Z  2=+X  3=-X  4=+Y  5=-Y

layout(push_constant) uniform PushConstants {
    mat4 modelMatrix;
    vec4 bakedLight; // x = skylight (0..1), yzw = block light RGB (0..1) — sampled per object
    vec4 motion;     // x = 1 while the object is moving (or stopped within the last two frames), else 0
} pc;

layout(set = 0, binding = 0) uniform UniformBufferObject {
    mat4  view;
    mat4  proj;
    mat4  lightSpaceMatrix;
    vec3  sunDirection;
    vec3  sunColor;
    uint  numInstances;
    float ambientLight;
    float emissiveMultiplier;
    vec3  cameraPosition;
    mat4  reflectedViewProj;
    float elapsedTime;
    mat4  viewProj;          // proj*view, precombined once per frame on CPU
    mat4  biasedLightSpace;  // shadow bias * lightSpaceMatrix, precombined on CPU
} ubo;

// Outputs matching voxel.frag inputs exactly
layout(location = 0) out flat uint textureIndex;
layout(location = 1) out vec2      texCoord;
layout(location = 2) out vec4      shadowCoord;
layout(location = 3) out flat uint flags;
layout(location = 4) out vec3      outNormal;
layout(location = 5) out vec3      outWorldPos;
layout(location = 6) out float vSkyLight;          // baked skylight (must match voxel.frag: non-flat)
layout(location = 8) out vec3  vTint;              // per-voxel tint (decoded from inFaceId high bits)
layout(location = 9) out flat uint vState;         // per-voxel state — not carried on the kinematic path yet (always 0)
layout(location = 10) out flat vec3 vChunkBaseAbs; // varied-hash seed — unused (flags=0 disables varied here)
layout(location = 11) out flat vec3 vChunkBaseRel; // varied-hash seed — unused (flags=0 disables varied here)

void main() {
    // Remap 6 vertex IDs to 4 quad corners.
    // CW winding from outside: triangles (0,2,1) and (1,2,3).
    const uint cornerRemap[6] = uint[6](0u, 2u, 1u, 1u, 2u, 3u);
    uint cornerID = cornerRemap[uint(gl_VertexIndex)];

    // inFaceId packs faceId in bits 0-2, an RGB888 tint in bits 3-26, and the
    // whole-face emissive material flag in bit 27 (see KinematicVoxelManager::buildFaces).
    // Decode them. Default tint
    // 0xFFFFFF -> (1,1,1) -> no color change, so untinted objects are unaffected.
    uint faceID = inFaceId & 0x7u;
    uint tpk    = (inFaceId >> 3) & 0xFFFFFFu;
    vTint = vec3(float((tpk >> 16) & 0xFFu),
                 float((tpk >>  8) & 0xFFu),
                 float( tpk        & 0xFFu)) / 255.0;
    vState = 0u;   // per-voxel state not carried on the kinematic path yet

    // Generate face vertex offset in [0,1]^3 space
    vec3 faceOffset = vec3(0.0);
    if      (faceID == 0u) faceOffset = vec3(float((cornerID >> 0) & 1u), float((cornerID >> 1) & 1u), 1.0);
    else if (faceID == 1u) faceOffset = vec3(1.0 - float((cornerID >> 0) & 1u), float((cornerID >> 1) & 1u), 0.0);
    else if (faceID == 2u) faceOffset = vec3(1.0, float((cornerID >> 1) & 1u), 1.0 - float((cornerID >> 0) & 1u));
    else if (faceID == 3u) faceOffset = vec3(0.0, float((cornerID >> 1) & 1u), float((cornerID >> 0) & 1u));
    else if (faceID == 4u) faceOffset = vec3(float((cornerID >> 0) & 1u), 1.0, 1.0 - float((cornerID >> 1) & 1u));
    else                     faceOffset = vec3(float((cornerID >> 0) & 1u), 0.0, float((cornerID >> 1) & 1u));

    // Vertex in local space: center voxel at inLocalPosition, scale to [-0.5, 0.5]*scale
    vec3 localPos = inLocalPosition + (faceOffset - 0.5) * inScale;

    // World position via pivot/object transform
    vec3 worldPos = (pc.modelMatrix * vec4(localPos, 1.0)).xyz;

    // Base UV coordinates (0-1 range for a full face)
    vec2 baseUV = vec2(0.0);
    if      (faceID == 0u) baseUV = vec2(float((cornerID >> 0) & 1u), 1.0 - float((cornerID >> 1) & 1u));
    else if (faceID == 1u) baseUV = vec2(1.0 - float((cornerID >> 0) & 1u), float((cornerID >> 1) & 1u));
    else if (faceID == 2u) baseUV = vec2(float((cornerID >> 0) & 1u), 1.0 - float((cornerID >> 1) & 1u));
    else if (faceID == 3u) baseUV = vec2(float((cornerID >> 0) & 1u), 1.0 - float((cornerID >> 1) & 1u));
    else if (faceID == 4u) baseUV = vec2(1.0 - float((cornerID >> 0) & 1u), float((cornerID >> 1) & 1u));
    else                     baseUV = vec2(float((cornerID >> 0) & 1u), 1.0 - float((cornerID >> 1) & 1u));

    // Map the face quad into its sub-rectangle of the texture. uvScale/uvOffset
    // are CPU-computed (KinematicVoxelManager::buildFaces): per-cube sub-tile
    // slice for material tiling, or the object-extent fraction for a planar
    // projected surface (rug/painting). Full cubes: uvScale=1, uvOffset=0 (no-op).
    vec2 uv = baseUV * inUvScale + inUvOffset;

    // Face normal in local space, rotated into world space by the model matrix
    // (mat3 upper-left is correct for uniform-scale rotations; doors only rotate)
    vec3 localNormal = vec3(0.0);
    if      (faceID == 0u) localNormal = vec3( 0.0,  0.0,  1.0);
    else if (faceID == 1u) localNormal = vec3( 0.0,  0.0, -1.0);
    else if (faceID == 2u) localNormal = vec3( 1.0,  0.0,  0.0);
    else if (faceID == 3u) localNormal = vec3(-1.0,  0.0,  0.0);
    else if (faceID == 4u) localNormal = vec3( 0.0,  1.0,  0.0);
    else                     localNormal = vec3( 0.0, -1.0,  0.0);

    outNormal = normalize(mat3(pc.modelMatrix) * localNormal);

    // Shadow coordinate (bias * lightSpace precombined on CPU).
    // NORMAL-OFFSET sampling, ported from static_voxel.vert (same constant): nudge the
    // receiver along its surface normal before the light-space transform, so depth-compare
    // ties on faces parallel to the light (worst at a high sun) stop speckling. Without this,
    // animated characters/furniture show crawling shadow acne that static terrain doesn't.
    const float kShadowNormalOffset = 0.15;
    shadowCoord = ubo.biasedLightSpace * vec4(worldPos + outNormal * kShadowNormalOffset, 1.0);

    // bit 30 = a surface that is moving by itself this frame (temporal resolve: see voxel.frag's last
    // line). An object at rest is not marked: reprojection by the camera alone is exact for it.
    flags        = (((inFaceId & (1u << 27)) != 0u) ? 1u : 0u) | ((pc.motion.x > 0.5) ? (1u << 30) : 0u);
    // bits 28-31: see-through coverage in sixteenths (KinematicVoxelManager.h). Set = the static faces'
    // transparent bit (1) + 8-bit alpha (bits 2-9): voxel.frag discards the face, transparent_voxel.frag draws it.
    uint alpha4 = (inFaceId >> 28u) & 0xFu;
    if (alpha4 != 0u) flags |= 2u | ((alpha4 * 17u) << 2u);
    vChunkBaseAbs = vec3(0.0);  // varied remains disabled on this path
    vChunkBaseRel = vec3(0.0);
    textureIndex = inTextureIndex;
    texCoord     = uv;
    outWorldPos  = worldPos;
    vSkyLight    = pc.bakedLight.x;    // Phase 4: baked skylight sampled at the object's position

    gl_Position = ubo.viewProj * vec4(worldPos, 1.0);
}
