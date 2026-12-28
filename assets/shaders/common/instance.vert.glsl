// 顶点阶段入口 chunk：Global UBO + 实例模型矩阵 + 共享 accessor。
// 宿主 shader 需在使用前声明 a_batch 属性。
#include "common/global.glsl"
#include "common/instance.glsl"

#ifdef ENABLE_SSBO
#ifdef MORROW_INSTANCED_QUAD
int instanceBatchID() {
    return gl_InstanceID;
}
#else
int instanceBatchID() {
    return int(floor(a_batch + 0.1));
}
#endif
mat4 instanceModel() {
    return instances[instanceBatchID()].model;
}
#else
uniform mat4 u_model;
int instanceBatchID() {
    return 0;
}
mat4 instanceModel() {
    return u_model;
}
#endif

#include "common/instance_accessors.glsl"

// 共享单位四边形 + 硬件实例化（MORROW_INSTANCED_QUAD）路径：
// 顶点输入是 [-0.5,0.5] 单位四边形，按实例 displaySize 还原为控件局部像素坐标；
// 非实例化路径保持原样（网格已经是控件尺寸的局部坐标）。
#ifdef MORROW_INSTANCED_QUAD
vec3 instanceQuadPosition(vec3 unitPosition) {
    return vec3(unitPosition.xy * instanceDisplaySize(), unitPosition.z);
}
vec2 instanceQuadTexCoord(vec2 unitTexCoord, vec4 uvRect) {
    return uvRect.xy + unitTexCoord * uvRect.zw;
}
#else
vec3 instanceQuadPosition(vec3 position) {
    return position;
}
vec2 instanceQuadTexCoord(vec2 texCoord, vec4 uvRect) {
    return texCoord;
}
#endif
