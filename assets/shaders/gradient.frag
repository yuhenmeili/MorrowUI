layout (location = 0) in vec3 v_position;
layout (location = 1) flat in int v_batchID;
layout (location = 2) in vec4 v_color;

#include "common/instance.frag.glsl"
#include "common/rounded_clip.glsl"

layout (location = 0) out vec4 fragColor;

// HSV → RGB（h/s/v ∈ [0,1]），与 C++ 侧 hsvToRgb 同一公式
vec3 hsv2rgb(vec3 c) {
    vec3 p = abs(fract(c.xxx + vec3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0);
    return c.z * mix(vec3(1.0), clamp(p - 1.0, 0.0, 1.0), c.y);
}

void main() {
    applyRoundedClip(instanceDisplaySize(), instanceRounding(), v_position);
    vec2 size = max(instanceDisplaySize(), vec2(1.0));
    vec4 state = instanceState();
    float mode = state.x;
    float param = state.z;
    vec4 color = instanceColor();
    vec4 color1 = instanceColor1();
    // uv：左下 (0,0) → 右上 (1,1)（局部系 Y 向上）
    vec2 uv = (v_position.xy + size * 0.5) / size;
    float aa = 1.25 / max(max(size.x, size.y), 1.0);

    if (mode < 0.5) {
        // 0：双色线性渐变；state.y = 0 左→右 / 1 下→上
        fragColor = mix(color, color1, mix(uv.x, uv.y, state.y));
    } else if (mode < 1.5) {
        // 1：色相条（全饱和、全明度）
        fragColor = vec4(hsv2rgb(vec3(mix(uv.x, uv.y, state.y), 1.0, 1.0)), 1.0);
    } else if (mode < 2.5) {
        // 2：SV 面板；color = 当前色相的纯色：左白 → 右色相，上全亮 → 下全黑
        fragColor = vec4(mix(vec3(1.0), color.rgb, uv.x) * uv.y, 1.0);
    } else if (mode < 3.5) {
        // 3：透明度渐变：棋盘底（param = 格边长像素）→ color
        vec2 cell = floor(v_position.xy / max(param, 1.0));
        float checker = mod(cell.x + cell.y, 2.0);
        vec3 board = mix(vec3(0.30), vec3(0.62), checker);
        fragColor = vec4(mix(board, color.rgb, mix(uv.x, uv.y, state.y)), 1.0);
    } else {
        // 4：圆环光标；param = 环半径（像素），state.w = 环线宽（像素）
        float ringDistance = abs(length(v_position.xy) - param) - state.w * 0.5;
        fragColor = vec4(color.rgb, color.a * clamp(0.5 - ringDistance / aa, 0.0, 1.0));
    }
    fragColor.a *= instanceAlpha();
}
