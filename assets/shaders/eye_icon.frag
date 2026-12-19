layout (location = 0) in vec3 v_position;
layout (location = 1) flat in int v_batchID;
layout (location = 2) in vec4 v_color;

#include "common/instance.frag.glsl"

layout (location = 0) out vec4 fragColor;

// SDF 基元：圆与线段
float sdCircle(vec2 p, vec2 c, float r) {
    return length(p - c) - r;
}

float sdSegment(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}

void main() {
    // 归一化到 [-0.5, 0.5]（中心原点、Y 向上），图标随控件短边等比缩放
    vec2 displaySize = max(instanceDisplaySize(), vec2(1.0));
    float unit = min(displaySize.x, displaySize.y);
    vec2 p = v_position.xy / unit;
    float aa = 1.25 / unit;
    // 眼睑杏仁形 = 上下两圆的交集（宽 1.0、高 0.6），描边取边界带
    float lens = max(sdCircle(p, vec2(0.0, 0.2667), 0.567), sdCircle(p, vec2(0.0, -0.2667), 0.567));
    float shape = abs(lens) - 0.045;
    if (instanceState().x < 0.5) {
        // 睁眼：实心瞳孔
        shape = min(shape, length(p) - 0.15);
    } else {
        // 闭眼：斜杠
        shape = min(shape, sdSegment(p, vec2(-0.30, 0.24), vec2(0.30, -0.24)) - 0.045);
    }
    float coverage = clamp(0.5 - shape / aa, 0.0, 1.0);
    fragColor = instanceColor();
    fragColor.a *= coverage * instanceAlpha();
}
