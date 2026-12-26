#version 450

// Mover velocity pass (LookQualityPlan P2b): draws each opaque character again, with this frame's and
// last frame's bone matrices, into the image the temporal resolve reads to follow a moving surface
// back to where it was. The reference engine does the same from each grid's previous pose
// (frame.wgsl previous_position); ours needs a pass because nothing else records which bone a pixel
// belongs to.
//
// The bone buffer holds, for this frame: [0, n) the current matrices, [prevOffset, prevOffset + n)
// last frame's (relative to last frame's camera), and two rows of frame data at metaIndex.

layout(push_constant) uniform PushConstants {
    mat4 viewProj;      // this frame's, jittered (the one the scene pass used)
    uint boneBase;
    uint prevOffset;
    uint metaIndex;     // boneModels[metaIndex] = last frame's jittered viewProj;
                        // boneModels[metaIndex + 1] columns: (jitter, prevJitter), (extent, 0, 0)
} pc;

layout(std430, set = 0, binding = 8) readonly buffer CharacterBones {
    mat4 boneModels[];
};

layout(location = 0) in vec3 inOffset;
layout(location = 1) in vec3 inScale;
layout(location = 3) in uint inBoneIndex;

layout(location = 0) out vec4 vCurClip;
layout(location = 1) out vec4 vPrevClip;
layout(location = 2) out flat vec4 vJitters;   // this frame's jitter, last frame's (clip units)
layout(location = 3) out flat vec2 vExtent;    // image size in pixels

const vec3 positions[36] = vec3[36](
    vec3(-0.5, -0.5,  0.5), vec3( 0.5, -0.5,  0.5), vec3( 0.5,  0.5,  0.5),
    vec3( 0.5,  0.5,  0.5), vec3(-0.5,  0.5,  0.5), vec3(-0.5, -0.5,  0.5),
    vec3( 0.5, -0.5, -0.5), vec3(-0.5, -0.5, -0.5), vec3(-0.5,  0.5, -0.5),
    vec3(-0.5,  0.5, -0.5), vec3( 0.5,  0.5, -0.5), vec3( 0.5, -0.5, -0.5),
    vec3(-0.5,  0.5,  0.5), vec3( 0.5,  0.5,  0.5), vec3( 0.5,  0.5, -0.5),
    vec3( 0.5,  0.5, -0.5), vec3(-0.5,  0.5, -0.5), vec3(-0.5,  0.5,  0.5),
    vec3(-0.5, -0.5, -0.5), vec3( 0.5, -0.5, -0.5), vec3( 0.5, -0.5,  0.5),
    vec3( 0.5, -0.5,  0.5), vec3(-0.5, -0.5,  0.5), vec3(-0.5, -0.5, -0.5),
    vec3( 0.5, -0.5,  0.5), vec3( 0.5, -0.5, -0.5), vec3( 0.5,  0.5, -0.5),
    vec3( 0.5,  0.5, -0.5), vec3( 0.5,  0.5,  0.5), vec3( 0.5, -0.5,  0.5),
    vec3(-0.5, -0.5, -0.5), vec3(-0.5, -0.5,  0.5), vec3(-0.5,  0.5,  0.5),
    vec3(-0.5,  0.5,  0.5), vec3(-0.5,  0.5, -0.5), vec3(-0.5, -0.5, -0.5)
);

void main() {
    vec3 localPos = positions[gl_VertexIndex] * inScale + inOffset;
    // The same expression as character_instanced.vert, so the depth matches the scene's.
    mat4 model = boneModels[pc.boneBase + inBoneIndex];
    vec4 worldPos = model * vec4(localPos, 1.0);
    vCurClip = pc.viewProj * worldPos;
    vPrevClip = boneModels[pc.metaIndex] * (boneModels[pc.prevOffset + pc.boneBase + inBoneIndex] * vec4(localPos, 1.0));
    mat4 meta = boneModels[pc.metaIndex + 1u];
    vJitters = meta[0];
    vExtent = meta[1].xy;
    gl_Position = vCurClip;
    // Reverse-Z: a larger depth is nearer. Nudge 0.05% toward the camera so the surface passes the
    // GREATER_OR_EQUAL test against its own depth whatever the rounding, and still fails behind an
    // occluder.
    gl_Position.z *= 1.0005;
}
