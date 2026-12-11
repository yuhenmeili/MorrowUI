layout (location = 0) in vec3 a_position;   // xy = 位置；z = 字形所在图集页号
layout (location = 1) in vec2 a_texCoord;

layout (location = 0) out vec2 v_texCoord;
layout (location = 1) flat out int v_page;

uniform mat4 u_mvp;
uniform vec2 u_shadowOffset;    //对象空间偏移（px），由组件做屏幕方向换算

void main() {
    // a_position.z 只携带图集页号：变换必须用 0，否则阴影字形深度不一致排序错乱
    gl_Position = u_mvp * vec4(a_position.xy + u_shadowOffset, 0.0, 1.0);
    v_page = int(a_position.z + 0.5);
    v_texCoord = a_texCoord;
}
