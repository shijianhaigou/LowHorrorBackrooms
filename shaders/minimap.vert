#version 330 core

// ----------------------------------------------------------------------------
// 俯视小地图 顶点着色器。同一套着色器用 uMode 区分几种图元：
//   0 : 地面格子      aPos.xy = 世界 XZ，aPos.z = 高度着色系数，aPos.w = 是否坡道
//   1 : 墙线          aPos.xy = 线段起点(世界 XZ)，aPos.zw = 线段终点
//                     aColor.r = 角点编号 0..3，用来把线段撑成约 1.6 像素宽的细条
//   2 : 灯            aPos.xy = 世界 XZ，画成小圆点
//   3 : 玩家箭头/视野 aPos.xy = 相对玩家的本地坐标（像素，y 轴朝前）
//   4 : 面板背景      aPos.xy = 相对面板中心的像素坐标
// 地图固定"北在上"（-z 方向朝上），玩家标记随朝向旋转。
// ----------------------------------------------------------------------------
layout (location = 0) in vec4 aPos;
layout (location = 1) in vec4 aColor;

uniform int   uMode;
uniform vec2  uViewport;       // 窗口大小（像素）
uniform vec2  uPanelCenter;    // 面板中心（像素，y 向上）
uniform vec2  uPanelHalf;      // 面板半宽、半高
uniform float uRadius;         // 面板圆角半径
uniform vec2  uMapCenter;      // 地图中心对应的世界 XZ
uniform float uPixelsPerMeter;
uniform vec2  uPlayerXZ;
uniform vec2  uForward;        // 玩家朝向在地图上的方向（x 向右，y 向上）
uniform float uExploredOnly;   // 1 = 只显示探索过的区域

out vec4 vColor;
out vec2 vLocal;               // 相对面板中心的像素坐标

// 世界 XZ -> 屏幕像素（北 = -z 朝上，所以 z 取负）
vec2 toMap(vec2 worldXZ)
{
    vec2 d = worldXZ - uMapCenter;
    return uPanelCenter + vec2(d.x, -d.y) * uPixelsPerMeter;
}

void main()
{
    vec2 px;
    vColor = aColor;

    if (uMode == 0) {
        // 地面格子：高度越高越亮；坡道颜色更饱和一些，能看出哪里在上下坡
        px = toMap(aPos.xy);
        float shade = 0.60 + 0.40 * aPos.z;
        vec3 base = (aPos.w > 0.5) ? vec3(0.95, 0.76, 0.36) : vec3(0.86, 0.79, 0.46);
        // aColor.a = 这个格子是否已探索；未探索的压暗（但轮廓仍看得出来）
        float show = mix(1.0, mix(0.42, 1.0, aColor.a), uExploredOnly);
        vColor = vec4(base * shade, ((aPos.w > 0.5) ? 1.0 : 0.86) * show);
    }
    else if (uMode == 1) {
        // 墙线：把线段向两侧各撑开一点。aColor.g = 所属格子是否已探索
        vec2 a = toMap(aPos.xy);
        vec2 b = toMap(aPos.zw);
        vec2 dir = b - a;
        float len = length(dir);
        dir = (len > 1e-5) ? dir / len : vec2(1.0, 0.0);
        vec2 n = vec2(-dir.y, dir.x) * 0.8;
        int c = int(aColor.r + 0.5);
        vec2 p = (c == 0 || c == 3) ? a : b;
        float s = (c == 0 || c == 1) ? -1.0 : 1.0;
        px = p + n * s;
        vColor = vec4(0.055, 0.052, 0.040, 0.95 * mix(1.0, mix(0.55, 1.0, aColor.g), uExploredOnly));
    }
    else if (uMode == 2) {
        px = toMap(aPos.xy);
        gl_PointSize = 3.5;
    }
    else if (uMode == 3) {
        // 玩家的箭头和视野：按朝向旋转
        vec2 f = uForward;
        f = (length(f) > 1e-5) ? normalize(f) : vec2(0.0, 1.0);
        vec2 r = vec2(f.y, -f.x);
        px = toMap(uPlayerXZ) + r * aPos.x + f * aPos.y;
    }
    else {
        px = uPanelCenter + aPos.xy;
    }

    vLocal = px - uPanelCenter;
    vec2 ndc = px / uViewport * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
}
