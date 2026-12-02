layout (location = 0) in vec3 v_position;
layout (location = 1) flat in int v_batchID;
layout (location = 2) in vec4 v_color;

#include "common/instance.frag.glsl"

layout (location = 0) out vec4 fragColor;

// 点到线段的最短距离（SDF 基元）
float sdSegment(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}

void main() {
    // 归一化到 [-0.5, 0.5]（中心原点、Y 向上），钩子形状随控件尺寸等比缩放
    vec2 displaySize = max(instanceDisplaySize(), vec2(1.0));
    vec2 p = v_position.xy / displaySize;
    // Godot 风格对勾：两段折线，圆头与圆角由两段 SDF 取最小值自然得到
    const vec2 a = vec2(-0.27, 0.02);
    const vec2 b = vec2(-0.085, -0.175);
    const vec2 c = vec2(0.285, 0.215);
    const float halfWidth = 0.062;
    float markDistance = min(sdSegment(p, a, b), sdSegment(p, b, c)) - halfWidth;
    // 边缘抗锯齿：约 1.25 像素的过渡带
    float aa = 1.25 / max(max(displaySize.x, displaySize.y), 1.0);
    float coverage = clamp(0.5 - markDistance / aa, 0.0, 1.0);
    fragColor = instanceColor();
    fragColor.a *= coverage * instanceAlpha();
}
