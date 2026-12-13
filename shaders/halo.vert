#version 330 core

// ----------------------------------------------------------------------------
// 灯光光晕 / 天花板亮斑 的顶点着色器。
// 每盏灯两个四边形，顶点只带一个 vec4：
//   xy = 角点 [-1,1]，z = 灯光编号，w = 类型（0 天花板亮斑，1 朝向相机的光晕）
// 四边形的实际位置由顶点着色器根据灯光数据纹理当场算出来。
// ----------------------------------------------------------------------------
layout (location = 0) in vec4 aQuad;

uniform sampler2D uLightData;   // 行 0 位置 + 范围，行 2 灯板中心，行 3 长边方向，行 4 天花板法线
uniform mat4 uView;
uniform mat4 uProj;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform int  uHaloMask;         // 调试：位 0 = 天花板亮斑，位 1 = 相机光晕
uniform float uHaloDrop;        // 天花板亮斑离天花板的距离（米）

out vec2 vUv;
flat out int vLight;
flat out int vKind;
out vec3 vWorld;

void main()
{
    int li   = int(aQuad.z + 0.5);
    int kind = int(aQuad.w + 0.5);
    vUv = aQuad.xy;
    vLight = li;
    vKind = kind;

    vec4 posRange = texelFetch(uLightData, ivec2(li, 0), 0);
    vec4 center   = texelFetch(uLightData, ivec2(li, 2), 0);
    vec4 axis     = texelFetch(uLightData, ivec2(li, 3), 0);
    vec4 down     = texelFetch(uLightData, ivec2(li, 4), 0);

    vec3 world;
    if (kind == 0) {
        // 贴着天花板的一圈亮斑（荧光灯把周围的天花板照亮），跟随天花板的倾角
        vec3 B = cross(down.xyz, axis.xyz);
        world = center.xyz + axis.xyz * (aQuad.x * 1.9) + B * (aQuad.y * 1.3) + down.xyz * uHaloDrop;
    } else {
        // 朝向相机的柔和光晕，挂在点光源的位置上
        world = posRange.xyz + uCamRight * (aQuad.x * 0.80) + uCamUp * (aQuad.y * 0.80);
    }

    vWorld = world;
    gl_Position = uProj * uView * vec4(world, 1.0);
    if ((uHaloMask & (1 << kind)) == 0) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);     // 调试：把这个四边形扔到屏幕外
    }
}
