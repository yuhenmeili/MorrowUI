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
// 距离场可表示的最大外距（图集 px）= onedge / SDF_PX_PER_UNIT ≈ 8.03，
// 对应 DynamicFont.h 的 SDF_SPREAD；quad = 字形框 ± 8 图集 px，
// 缩放到控件像素后外扩余量 = 8 × sdfScale——描边超出即被 quad 边界硬切成方块。
const float SDF_SPREAD_PX = 128.0 / SDF_PX_PER_UNIT;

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
    float softness = state.z > 0.0 ? state.z : 0.5; // 描边边缘过渡带宽（px）
    float s = max(softness, 0.02);
    // 外扩 + 过渡带必须落在距离场表示范围内（8 × sdfScale 控件像素），否则
    // quad 边缘 alpha 截断出方块状光晕。请求超出时收窄到可用余量。
    float outlineWidth = clamp(state.y, 0.0, SDF_SPREAD_PX * sdfScale - s);
    float d = (sampleSdf(v_texCoord.st) - SDF_EDGE) * SDF_PX_PER_UNIT * sdfScale;
    // 填充边缘恒 0.5px 抗锯齿：柔化只作用于描边边缘——细笔画汉字（26px 字号
    // 笔画仅 2~3px）若过渡带同样放大，整笔会半透明化糊成一团。
    float fill = smoothstep(-0.5, 0.5, d);
    if (outlineWidth <= 0.0) {
        fragColor = vec4(fontColor.rgb, fill * fontColor.a * alpha);
        return;
    }
    // 描边 = 字形外扩 outlineWidth 的覆盖带；字形内部用本色覆盖描边色。
    // 柔化只作用于描边边缘——同色半透明描边即柔光 / 光晕效果。
    vec4 outlineColor = instanceColor1();
    float outline = smoothstep(-s, s, d + outlineWidth);
    vec3 rgb = mix(outlineColor.rgb, fontColor.rgb, fill);
    float a = max(fill * fontColor.a, outline * outlineColor.a);
    fragColor = vec4(rgb, a * alpha);
}
