#pragma morrow ssbo
#pragma morrow instanced_quad
layout (location = 0) in vec3 a_position;
layout (location = 1) in float a_batch;
layout (location = 2) in vec4 a_color;
layout (location = 3) in vec2 a_texCoord;

layout (location = 0) out vec3 v_position;
layout (location = 1) flat out int v_batchID;
layout (location = 2) out vec4 v_color;
layout (location = 3) out vec2 v_texCoord;

#include "common/instance.vert.glsl"

void main() {
    vec3 localPosition = instanceQuadPosition(a_position);
    gl_Position = projectionView * instanceModel() * vec4(localPosition, 1.0);
    v_batchID = instanceBatchID();
    v_position = localPosition;
#ifdef MORROW_INSTANCED_QUAD
    v_color = vec4(1.0);
#else
    v_color = a_color;
#endif
    v_texCoord = instanceQuadTexCoord(a_texCoord, instanceState());
}
