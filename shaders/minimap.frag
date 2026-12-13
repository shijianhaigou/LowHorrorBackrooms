#version 330 core

// ----------------------------------------------------------------------------
// 俯视小地图 片元着色器：画一块半透明的圆角底板，并把其它图元裁剪在底板里面。
// ----------------------------------------------------------------------------
in vec4 vColor;
in vec2 vLocal;

out vec4 fragColor;

uniform int   uMode;
uniform vec2  uPanelHalf;
uniform float uRadius;

// 点 p 到圆角矩形的带符号距离（内部为负）
float roundRectSdf(vec2 p, vec2 halfSize, float r)
{
    vec2 q = abs(p) - halfSize + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void main()
{
    if (uMode == 4) {
        // 底板：接近不透明的深色，带一圈淡黄色的细边
        float d = roundRectSdf(vLocal, uPanelHalf, uRadius);
        float aa = max(fwidth(d), 1e-4);
        float inside = 1.0 - smoothstep(-aa, aa, d);
        float edge = 1.0 - smoothstep(0.6, 1.8, abs(d + 1.2));
        vec4 background = vec4(0.035, 0.033, 0.026, 0.76);
        vec4 border = vec4(0.86, 0.79, 0.46, 0.75);
        vec4 c = mix(background, border, edge);
        c.a *= inside;
        if (c.a <= 0.003) discard;
        fragColor = c;
        return;
    }

    if (uMode == 2) {
        // 把方点裁成圆点
        if (length(gl_PointCoord - 0.5) > 0.5) discard;
    }

    // 其它图元一律裁剪在底板内部
    if (roundRectSdf(vLocal, uPanelHalf - vec2(6.0), max(uRadius - 5.0, 1.0)) > 0.0) discard;
    fragColor = vColor;
}
