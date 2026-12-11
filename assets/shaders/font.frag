layout (location = 0) in vec2 v_texCoord;
layout (location = 1) flat in int v_batchID;
layout (location = 2) flat in int v_page;

#include "common/instance.frag.glsl"

// 图集页纹理：个数必须与 DynamicFont.h 的 FONT_MAX_PAGES 一致（8），
// 且不超过 kMaxTextureUnits。只绑定了已存在页的采样器，
// 未采样的页号不会命中对应 case，取默认单元即可。
uniform sampler2D u_texture;       // 页 0
uniform sampler2D u_texturePage1;  // 页 1
uniform sampler2D u_texturePage2;  // 页 2
uniform sampler2D u_texturePage3;  // 页 3
uniform sampler2D u_texturePage4;  // 页 4
uniform sampler2D u_texturePage5;  // 页 5
uniform sampler2D u_texturePage6;  // 页 6
uniform sampler2D u_texturePage7;  // 页 7

layout (location = 0) out vec4 fragColor;

// SDF 重建参数（必须与 DynamicFont.h 中 SDF_ONEDGE / SDF_PIXEL_DIST_SCALE 一致）
const float SDF_EDGE = 0.50196f;        // 128 / 255
const float SDF_PX_PER_UNIT = 15.9375f; // 255 / 16

float sampleSdf(vec2 uv) {
    switch (v_page) {
        case 1: return texture(u_texturePage1, uv).r;
        case 2: return texture(u_texturePage2, uv).r;
        case 3: return texture(u_texturePage3, uv).r;
        case 4: return texture(u_texturePage4, uv).r;
        case 5: return texture(u_texturePage5, uv).r;
        case 6: return texture(u_texturePage6, uv).r;
        case 7: return texture(u_texturePage7, uv).r;
        default: return texture(u_texture, uv).r;
    }
}

void main() {
    vec4 fontColor = instanceColor();
    vec4 state = instanceState();
    float alpha = instanceAlpha();
    // 缺省防护：材质未设置时绑定表读到 0——d×0 会把整个 quad 画成 50% 灰盒
    //（sdfScale），描边宽度 0 表示关闭。shader 侧兜底：缩放 1、无描边、
    // 过渡带 0.5px（与既有 AA 一致）。
    float sdfScale = state.x > 0.0 ? state.x : 1.0;
    float outlineWidth = max(state.y, 0.0);   // 描边宽度（px，控件像素）
    float softness = state.z > 0.0 ? state.z : 0.5; // 边缘过渡带宽（px）
    float d = (sampleSdf(v_texCoord.st) - SDF_EDGE) * SDF_PX_PER_UNIT * sdfScale;
    float s = max(softness, 0.02);
    float fill = smoothstep(-s, s, d);
    if (outlineWidth <= 0.0) {
        fragColor = vec4(fontColor.rgb, fill * fontColor.a * alpha);
        return;
    }
    // 描边 = 字形外扩 outlineWidth 的覆盖带；字形内部用本色覆盖描边色。
    // 柔化（softness）同时作用于填充与描边边缘——调大即柔光 / 光晕效果。
    vec4 outlineColor = instanceColor1();
    float outline = smoothstep(-s, s, d + outlineWidth);
    vec3 rgb = mix(outlineColor.rgb, fontColor.rgb, fill);
    float a = max(fill * fontColor.a, outline * outlineColor.a);
    fragColor = vec4(rgb, a * alpha);
}
