#version 330 core

// ----------------------------------------------------------------------------
// 灯光光晕 / 天花板亮斑 的片元着色器。
// 光晕贴图（柔和的径向渐变）是启动时由算法生成的；颜色和亮度取这盏灯"此刻"
// 的值，所以灯一闪烁、熄灭，光晕和天花板上的亮斑也跟着变化。
// 采用加法混合叠在场景上（只会提亮，不会遮挡或变暗）。
// ----------------------------------------------------------------------------
in vec2 vUv;
flat in int vLight;
flat in int vKind;
in vec3 vWorld;

layout (location = 0) out vec4 fragColor;

uniform sampler2D uHaloTex;
uniform sampler2D uLightData;

uniform vec3  uCamPos;
uniform vec3  uFogColor;
uniform float uFogDensity;
uniform int   uFogMode;
uniform vec2  uFogLinear;
uniform float uHaloDebug;    // 调试：> 0.5 时把光晕画成纯色，用来看清它的几何形状

float fogFactor(float dist)
{
    if (uFogMode == 2) {
        return clamp((dist - uFogLinear.x) / max(uFogLinear.y - uFogLinear.x, 0.001), 0.0, 1.0);
    }
    if (uFogMode == 1) {
        return 1.0 - exp(-dist * uFogDensity);
    }
    float x = dist * uFogDensity;
    return 1.0 - exp(-x * x);
}

void main()
{
    if (uHaloDebug > 0.5) {
        // 调试：品红 = 天花板亮斑，青色 = 相机光晕；此时用普通 alpha 混合
        vec3 dbg = (vKind == 0) ? vec3(1.0, 0.0, 1.0) : vec3(0.0, 1.0, 1.0);
        fragColor = vec4(dbg, 0.6);
        return;
    }

    vec4 lc = texelFetch(uLightData, ivec2(vLight, 1), 0);   // rgb = 颜色 x 亮度, a = 亮度
    if (lc.a < 0.002) discard;                                      // 灯是灭的：没有光晕

    float halo = texture(uHaloTex, vUv * 0.5 + 0.5).r;
    float dist = length(uCamPos - vWorld);

    // 天花板亮斑弱一些，相机光晕稍强；远处被雾吞掉
    float strength = (vKind == 0) ? 0.40 : 0.30;
    vec3 color = lc.rgb * (strength * halo * (1.0 - fogFactor(dist)));

    fragColor = vec4(color, 1.0);
}
