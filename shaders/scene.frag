#version 330 core

// ----------------------------------------------------------------------------
// 场景片元着色器
//
// 材质：
//   基础颜色来自程序启动时由算法生成的贴图（墙纸 / 地毯 / 吊顶 / 灯板）。
//   大尺度的污渍、水痕、霉斑、踢脚线等细节在这里用"世界坐标下的值噪声 /
//   分形噪声"再叠加一层，既是运行时程序化生成，也避免了贴图平铺的重复感。
//
// 光照：
//   每个 0.125m 的子格预先记录了它"看得见哪几盏灯"（CPU 上对灯板的 5 个采样点做过视线判断）。
//   片元着色器只对这些灯逐盏计算漫反射 + 高光，并按距离衰减；
//   被墙或柱子挡住的灯可见性为 0，所以光不会穿墙；另有一项按格子求得的间接光近似，
//   让拐角后面呈暗褐色而不是死黑。
//
// 雾：指数平方雾 / 指数雾 / 线性雾三选一（uFogMode）。
// ----------------------------------------------------------------------------
in vec3  vWorldPos;
in vec3  vNormal;
in vec2  vUv;
flat in float vMat;
in float vAo;
in float vFloorY;
flat in float vExtra;

layout (location = 0) out vec4 fragColor;

uniform sampler2DArray  uTex;          // 材质贴图数组：0 墙纸 1 地毯 2 吊顶 3 灯板 4 出口指示灯
uniform usampler2DArray uLightIdx;     // 光照网格：每个子格最多 8 盏灯的编号（255 = 空）
uniform sampler2DArray  uLightVis;     // 光照网格：对应的可见性，双线性过滤得到柔和的阴影边缘
uniform sampler2DArray  uLightInd;     // 光照网格：对应的间接光强度（墙面漫反射漏过来的光）
uniform sampler2D       uLightData;    // 灯光数据：行 0 = 位置 + 范围，行 1 = 颜色 x 当前亮度

uniform vec3  uCamPos;
uniform float uTime;
uniform vec3  uFogColor;
uniform float uFogDensity;
uniform int   uFogMode;                // 0 指数平方雾 / 1 指数雾 / 2 线性雾
uniform vec2  uFogLinear;              // 线性雾的起始、结束距离
uniform vec3  uAmbient;
uniform vec3  uFlashPos;                 // 手电筒：位置（相机）
uniform vec3  uFlashDir;                 // 手电筒：照射方向（相机朝向）
uniform float uFlashOn;                  // 手电筒：强度 0..1（0 = 关闭）
uniform vec2  uGridOrigin;             // 光照网格覆盖范围的最小角（世界 XZ）
uniform float uGridExtent;             // 覆盖范围的边长（米）
uniform float uGridSize;               // 每边的子格数

const float kCeil  = 3.0;              // 层高
const int   kSlots = 8;                // 每个子格最多记录的灯数

// ---------------- 哈希 / 值噪声 / 分形噪声（着色器里的程序化细节） ----------------
float hash12(vec2 p)
{
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float vnoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash12(i);
    float b = hash12(i + vec2(1.0, 0.0));
    float c = hash12(i + vec2(0.0, 1.0));
    float d = hash12(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float fbm3(vec2 p)
{
    float s = 0.0;
    float a = 0.5;
    for (int i = 0; i < 3; ++i) {
        s += a * vnoise(p);
        p = p * 2.07 + vec2(13.7, 7.1);
        a *= 0.5;
    }
    return s / 0.875;
}

// ---------------- 雾 ----------------
float fogFactor(float dist)
{
    if (uFogMode == 2) {
        return clamp((dist - uFogLinear.x) / max(uFogLinear.y - uFogLinear.x, 0.001), 0.0, 1.0);
    }
    if (uFogMode == 1) {
        return 1.0 - exp(-dist * uFogDensity);
    }
    float x = dist * uFogDensity;          // 指数平方雾
    return 1.0 - exp(-x * x);
}

// ---------------- 直接光照：只遍历这个子格看得见的灯 ----------------
vec3 directLighting(vec3 N, vec3 V, vec3 albedo, float rough, float ao)
{
    // 墙面片元把查询点往房间内侧挪一点，保证落在自己所在的格子里
    vec2 gridPos = vWorldPos.xz + N.xz * 0.06;
    vec2 uv = (gridPos - uGridOrigin) / uGridExtent;
    ivec2 tc = ivec2(clamp(floor(uv * uGridSize), vec2(0.0), vec2(uGridSize - 1.0)));

    vec3 diff = vec3(0.0);
    vec3 spec = vec3(0.0);
    float shininess = mix(160.0, 10.0, rough);
    float specK = (1.0 - rough) * 0.35;
    // 掠射角下的菲涅耳增强：墙面 / 地毯带一点点反光
    float fresnel = 0.04 + 0.96 * pow(1.0 - max(dot(N, V), 0.0), 5.0);

    for (int s = 0; s < kSlots; ++s) {
        int li = int(texelFetch(uLightIdx, ivec3(tc, s), 0).r);
        if (li == 255) continue;                           // 这个槽位没有灯
        // 注意：贴图数组的第三个坐标是"层号"本身（不归一化），直接写槽位序号。
        // （曾经误写成 (s + 0.5) / 8，取整后永远是第 0 层，结果所有灯都套用了 0 号槽那盏灯的阴影。）
        vec3 luv = vec3(uv, float(s));
        float vis = texture(uLightVis, luv).r;
        // 间接光：灯照亮了周围的墙面和天花板，它们把光漫反射到被挡住的地方。
        // 按"沿着可行走区域绕过去的格数"衰减，所以拐角后面是暗而不是死黑。
        float ind = texture(uLightInd, luv).r;
        if (vis < 0.004 && ind < 0.004) continue;          // 被墙挡住，也没有漏光
        vec4 lp = texelFetch(uLightData, ivec2(li, 0), 0);
        vec4 lc = texelFetch(uLightData, ivec2(li, 1), 0);
        if (lc.a < 0.0005) continue;                       // 灯是灭的

        vec3 L = lp.xyz - vWorldPos;
        float d2 = dot(L, L);
        float d = sqrt(d2);
        L /= d;

        // 距离衰减：反平方 + 线性项；近场用灯板的尺寸做软化，避免紧贴灯板时出现奇点
        float de = sqrt(d2 + 0.25);
        float att = 6.0 / (1.0 + 0.35 * de + 0.12 * de * de);
        att *= smoothstep(lp.w, lp.w * 0.6, d);            // 接近照明范围时平滑归零

        float ndl = max(dot(N, L), 0.0);
        vec3 contribution = lc.rgb * att;
        // 间接光来自四面八方，不随法线完全归零
        diff += contribution * (vis * ndl + ind * (0.35 + 0.65 * ndl));
        vec3 H = normalize(L + V);
        spec += contribution * vis * (specK * (0.5 + fresnel) * pow(max(dot(N, H), 0.0), shininess));
    }

    // 烘焙的环境光遮蔽：主要作用于间接光，直接光也略微受影响（墙角更沉）
    vec3 aoDirect = mix(vec3(1.0), vec3(ao), 0.75);
    return albedo * diff * aoDirect + spec * ao * ao;
}

void main()
{
    vec3 N = normalize(vNormal);
    vec3 V = normalize(uCamPos - vWorldPos);
    int m = int(vMat + 0.5);
    float grime = vExtra;                 // 这个区域有多脏、多潮（0..1）

    vec3 albedo = vec3(0.5);
    float rough = 0.9;
    vec3 emissive = vec3(0.0);
    vec4 t;

    if (m == 0) {
        // ================= 墙纸 =================
        t = texture(uTex, vec3(vUv, 0.0));
        albedo = t.rgb;
        rough = t.a;
        float localH = vWorldPos.y - vFloorY;                 // 离地高度

        // 踢脚线：深色的塑胶 / 木头，约 10cm 高
        float bb = 1.0 - smoothstep(0.095, 0.110, localH);
        float bbVar = 0.92 + 0.16 * hash12(vec2(vUv.x * 40.0, 1.0));
        albedo = mix(albedo, vec3(0.165, 0.120, 0.075) * bbVar, bb);
        rough = mix(rough, 0.42, bb);

        // 墙脚的潮气：越靠地面越暗越棕
        float damp = smoothstep(0.9, 0.0, localH) * (0.35 + 0.65 * fbm3(vec2(vUv.x * 2.5, 0.5)));
        albedo = mix(albedo, albedo * vec3(0.55, 0.50, 0.40), damp * 0.75 * grime);

        // 从上面淌下来的水痕
        float streak = vnoise(vec2(vUv.x * 9.0, 3.7)) * 0.6 + vnoise(vec2(vUv.x * 23.0, 11.0)) * 0.4;
        float drip = smoothstep(0.62, 0.86, streak) * (1.0 - smoothstep(0.3, 3.0, localH));
        albedo *= 1.0 - 0.30 * drip * grime;

        // 大面积的霉斑与变色
        float mold = fbm3(vec2(vUv.x * 1.3, vWorldPos.y * 0.9) + 5.0);
        albedo = mix(albedo, albedo * vec3(0.72, 0.70, 0.50), smoothstep(0.52, 0.80, mold) * grime);
    }
    else if (m == 1) {
        // ================= 地毯 =================
        t = texture(uTex, vec3(vUv, 1.0));
        albedo = t.rgb;
        rough = t.a;
        float damp = fbm3(vWorldPos.xz * 0.55 + 3.1);
        float wet = smoothstep(0.56, 0.76, damp) * grime;
        albedo = mix(albedo, albedo * vec3(0.58, 0.54, 0.44), wet * 0.8);
        rough = mix(rough, 0.55, wet);                         // 潮湿处略微反光
        // 大范围的不均匀褪色
        albedo *= 0.90 + 0.20 * vnoise(vWorldPos.xz * 0.045);
    }
    else if (m == 2) {
        // ================= 吊顶 =================
        t = texture(uTex, vec3(vUv, 2.0));
        albedo = t.rgb;
        rough = t.a;
        // 渗水形成的淡黄色水渍，边缘有一圈略深的印子（整体保持很淡，免得像黑斑）
        float stain = fbm3(vWorldPos.xz * 0.33 + 7.3);
        float patch = smoothstep(0.56, 0.88, stain);
        float ring  = smoothstep(0.52, 0.56, stain) * (1.0 - smoothstep(0.57, 0.64, stain));
        albedo = mix(albedo, albedo * vec3(0.86, 0.75, 0.54), patch * grime);
        albedo *= 1.0 - 0.14 * ring * grime;
    }
    else if (m == 3) {
        // ================= 荧光灯灯板 =================
        // 熄灭时只是一块灰白色的塑料；点亮时叠加自发光。亮度取这盏灯"此刻"的值，
        // 所以闪烁、熄灭都直接反映在灯板上。
        t = texture(uTex, vec3(vUv, 3.0));
        int li = int(vExtra + 0.5);
        vec4 lc = texelFetch(uLightData, ivec2(li, 1), 0);
        albedo = t.rgb * 0.70;
        rough = t.a;
        emissive = t.rgb * lc.rgb * 2.6;
    }
    else if (m == 5) {
        // ================= 吊顶缺失后露出的空腔 =================
        albedo = vec3(0.006, 0.005, 0.004);
        rough = 1.0;
    }
    else if (m == 6) {
        // ================= 出口指示灯 =================
        // 贴图是启动时用点阵字模画出来的绿色 EXIT；字母部分自发光，灯箱部分是深色外壳
        t = texture(uTex, vec3(vUv, 4.0));
        albedo = t.rgb * 0.5;
        rough = t.a;
        emissive = t.rgb * vec3(0.70, 1.00, 0.78) * 2.2;
    }
    else {
        // ================= 灯具边框 =================
        albedo = vec3(0.80, 0.79, 0.74) * (0.94 + 0.08 * hash12(floor(vUv * 50.0)));
        rough = 0.45;
    }

    vec3 color;
    if (m == 3) {
        color = albedo * uAmbient * 2.0 + emissive;
    } else if (m == 5) {
        color = albedo * uAmbient * 2.0;
    } else if (m == 6) {
        color = directLighting(N, V, albedo, rough, vAo) + albedo * uAmbient * vAo + emissive;
    } else {
        color = directLighting(N, V, albedo, rough, vAo) + albedo * uAmbient * vAo;
    }

    // ---- 应急手电筒（补充内容）：从相机出发的一束锥形聚光 ----
    // 锥形边缘用 smoothstep 过渡；距离衰减和荧光灯同量级；uFlashOn 是 0..1 的强度，
    // 由电量决定（电量低时光变暗并轻微抖动）。手电筒从相机射向可见的片元，中间不可能有遮挡，
    // 所以不需要做阴影判断。
    if (uFlashOn > 0.0 && m != 3 && m != 5 && m != 6) {
        vec3 FL = uFlashPos - vWorldPos;
        float flashDist = max(length(FL), 0.05);
        FL /= flashDist;
        float cone = smoothstep(0.905, 0.975, dot(FL, -uFlashDir));        // 约 25 度到 13 度之间过渡
        float fall = 9.0 / (1.0 + 0.35 * flashDist + 0.10 * flashDist * flashDist);
        float spot = cone * fall * uFlashOn;
        color += albedo * vec3(0.92, 0.96, 1.0) * spot
               * (0.25 + 0.75 * max(dot(N, FL), 0.0)) * mix(1.0, vAo, 0.5);
    }

    // 雾：离相机越远越溶进雾色里
    float dist = length(uCamPos - vWorldPos);
    color = mix(color, uFogColor, fogFactor(dist));

    fragColor = vec4(color, 1.0);
}
