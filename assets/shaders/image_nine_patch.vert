#pragma morrow ssbo
#pragma morrow instanced_quad
precision highp float;
precision highp int;

layout (location = 0) in vec3 a_position;
layout (location = 1) in float a_batch;
layout (location = 2) in vec4 a_color;
layout (location = 3) in vec2 a_texCoord;

layout (location = 0) out vec3 v_position;
layout (location = 1) flat out int v_batchID;
layout (location = 4) out highp vec2 v_npPixel;

#include "common/instance.vert.glsl"

void main() {
    vec3 localPosition = instanceQuadPosition(a_position);
    gl_Position = projectionView * instanceModel() * vec4(localPosition, 1.0);
    v_batchID = instanceBatchID();
    v_position = localPosition;
    // 控件局部坐标（中心原点、+y 朝上）→ 控件内像素坐标（左上原点、y 向下），
    // 与源图 v 轴同向。九宫格坐标计算全程 highp（见方案 §4.2）。
    vec2 drawSize = instanceDisplaySize();
    v_npPixel = vec2(localPosition.x + drawSize.x * 0.5, drawSize.y * 0.5 - localPosition.y);
}
