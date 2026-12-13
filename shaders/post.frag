#version 330 core

// ----------------------------------------------------------------------------
// 后期处理片元着色器：色调映射 -> 轻微降低饱和度 -> 暗角 -> 胶片颗粒。
// 目的是"老录像 / 监控探头"的画面质感，而不是任何刺眼的效果：
//   * 暗角强度变化得很慢（uVignette 由 CPU 每帧平滑给出），不会突然闪一下；
//   * 颗粒是固定幅度的细噪点，并且每秒只换 12 次，不会全屏闪烁。
// ----------------------------------------------------------------------------
in vec2 vUv;

out vec4 fragColor;

uniform sampler2D uScene;
uniform vec2  uResolution;
uniform float uExposure;
uniform float uVignette;      // 暗角强度 0..1
uniform float uGrain;         // 颗粒强度
uniform float uGrainFrame;    // 颗粒的时间片（每秒更新 12 次）
uniform float uDesaturate;    // 降低饱和度的程度 0..1
uniform vec3  uTint;          // 整体色调
uniform float uFade;          // 画面亮度 0..1（开场时从黑慢慢亮起来）

// ACES 近似色调映射：把高亮压回可显示范围，并保留一点对比
vec3 acesToneMap(vec3 x)
{
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

float hash12(vec2 p)
{
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main()
{
    // 1) 读出线性 HDR 颜色，曝光后做色调映射，再转到 sRGB
    vec3 color = texture(uScene, vUv).rgb * uExposure;
    color = acesToneMap(color);
    color = pow(color, vec3(1.0 / 2.2));

    // 2) 轻微降低饱和度
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = mix(vec3(luma), color, 1.0 - uDesaturate);
    color *= uTint;

    // 3) 暗角：四角变暗，中心不变
    vec2 q = vUv - 0.5;
    q.x *= uResolution.x / max(uResolution.y, 1.0);
    float r = length(q) * 1.25;
    color *= 1.0 - uVignette * smoothstep(0.30, 1.10, r);

    // 4) 胶片颗粒：暗处更明显一些
    float g = hash12(vUv * uResolution + vec2(uGrainFrame * 17.0, uGrainFrame * 31.0)) - 0.5;
    color += g * uGrain * (1.0 - 0.65 * luma);

    color *= uFade;
    fragColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
