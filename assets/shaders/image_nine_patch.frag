precision highp float;
precision highp int;

layout (location = 0) in vec3 v_position;
layout (location = 1) flat in int v_batchID;
layout (location = 4) in highp vec2 v_npPixel;

#include "common/instance.frag.glsl"
#include "common/rounded_clip.glsl"
#include "common/nine_patch.glsl"

uniform sampler2D u_texture;

layout (location = 0) out vec4 fragColor;

void main() {
    applyRoundedClip(instanceDisplaySize(), instanceRounding(), v_position);

    vec4 margins = instanceColor1();   // patchMargins: L, T, R, B（源图像素，未缩放）
    vec4 region = instanceState();     // patchRegion: u0, v0, du, dv
    vec4 params = instanceExtra();     // patchParams: srcW, srcH, axisModes, drawCenter
    vec2 drawSize = instanceDisplaySize();

    // 控件小于边框之和时四角等比压缩（绘制侧边框 = 源边框 × 缩放系数）
    float scaleH = min(1.0, drawSize.x / max(margins.x + margins.z, 1.0));
    float scaleV = min(1.0, drawSize.y / max(margins.y + margins.w, 1.0));
    int modeH = int(mod(params.z, 4.0) + 0.5);
    int modeV = int(floor(params.z / 4.0) + 0.5);

    // drawCenter 关闭时中心区不绘制：采样之前丢弃（评审结论，方案 §0.2）
    if (params.w < 0.5 &&
        v_npPixel.x >= margins.x * scaleH && v_npPixel.x < drawSize.x - margins.z * scaleH &&
        v_npPixel.y >= margins.y * scaleV && v_npPixel.y < drawSize.y - margins.w * scaleV) {
        discard;
    }

    vec2 uv = vec2(
        mapNinePatchAxis(v_npPixel.x, drawSize.x, params.x, margins.x, margins.z, scaleH, modeH),
        mapNinePatchAxis(v_npPixel.y, drawSize.y, params.y, margins.y, margins.w, scaleV, modeV));
    // color0 乘法：普通图片绑定默认值 (1,1,1,1)（无变化）；按钮九宫格背景绑定
    // 状态底色做染色（ButtonNinePatchSSBOLayout）。
    fragColor = texture(u_texture, region.xy + uv * region.zw) * instanceColor();
    fragColor.a *= instanceAlpha();
}
