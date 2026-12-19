#pragma morrow ssbo
layout (location = 0) in vec3 a_position;   // xy = 位置；z = 字形所在图集页号
layout (location = 1) in float a_batch;
layout (location = 2) in vec2 a_texCoord;

layout (location = 0) out vec2 v_texCoord;
layout (location = 1) flat out int v_batchID;
layout (location = 2) flat out int v_page;

#include "common/instance.vert.glsl"

void main() {
    // a_position.z 只携带图集页号，必须置 0 后再变换：
    // 否则同一 Label 内跨页字形深度不同，排序错乱。
    vec3 localPosition = vec3(a_position.xy, 0.0);
    gl_Position = projectionView * instanceModel() * vec4(localPosition, 1.0);
    v_batchID = instanceBatchID();
    v_page = int(a_position.z + 0.5);
    v_texCoord = a_texCoord;
}
