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
    // SDF -> coverage：距边缘 ±0.5px 内线性过渡，等效抗锯齿。
    // sdfScale（目标字号 / 参考字号 44px）经实例槽位 stateAttr.x 逐实例传入，
    // 混合字号的同一批次内每个实例使用各自的缩放系数。
    float d = (sampleSdf(v_texCoord.st) - SDF_EDGE) * SDF_PX_PER_UNIT;
    float coverage = smoothstep(-0.5, 0.5, d * instanceState().x);
    fragColor = vec4(fontColor.rgb, coverage * fontColor.a * instanceAlpha());
}
