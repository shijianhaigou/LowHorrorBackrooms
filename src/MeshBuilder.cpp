#include "MeshBuilder.h"
#include "Rng.h"

#include <algorithm>
#include <cmath>

namespace mesh {

namespace {

constexpr int kSubFloor = 4;    // 地面 / 天花板每格细分数（2m / 4 = 0.5m）
constexpr int kSubWallU = 4;    // 墙面沿墙方向细分数
constexpr int kSubWallV = 6;    // 墙面竖直方向细分数（3m / 6 = 0.5m）

// 荧光灯具尺寸（米）
constexpr float kPanelHalfU = 0.60f;   // 灯板长边一半（1.2m）
constexpr float kPanelHalfV = 0.30f;   // 灯板短边一半（0.6m）
constexpr float kFrameHalfU = 0.66f;
constexpr float kFrameHalfV = 0.36f;
constexpr float kFrameDrop  = 0.012f;  // 边框离天花板的距离
constexpr float kPanelDrop  = 0.050f;  // 灯板凹陷深度

inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float smooth01(float x) { x = clamp01(x); return x * x * (3.0f - 2.0f * x); }

class Builder
{
public:
    explicit Builder(Mesh& m) : mMesh(m) {}

    uint32_t add(const Vertex& v)
    {
        mMesh.vertices.push_back(v);
        return uint32_t(mMesh.vertices.size() - 1);
    }

    void tri(uint32_t a, uint32_t b, uint32_t c)
    {
        mMesh.indices.push_back(a);
        mMesh.indices.push_back(b);
        mMesh.indices.push_back(c);
    }

    // 双线性曲面片：c00 (s=0,t=0)、c10 (s=1,t=0)、c11 (s=1,t=1)、c01 (s=0,t=1)，
    // 细分成 ns x nt 个小四边形。fill 负责根据位置和 (s,t) 填写顶点的其余属性。
    // 三角形绕序会被自动调整为"从法线那一侧看是逆时针"（正面朝向法线方向），
    // 这样就可以开启背面剔除：两面都画了的墙（两侧都是可行走区域的墙）不会深度冲突。
    template <class Fill>
    void patch(glm::vec3 c00, glm::vec3 c10, glm::vec3 c11, glm::vec3 c01, glm::vec3 n, int ns, int nt, Fill&& fill)
    {
        const bool flip = glm::dot(glm::cross(c10 - c00, c01 - c00), n) < 0.0f;
        std::vector<uint32_t> idx(size_t(ns + 1) * size_t(nt + 1));
        for (int j = 0; j <= nt; ++j) {
            for (int i = 0; i <= ns; ++i) {
                const float s = float(i) / float(ns);
                const float t = float(j) / float(nt);
                const glm::vec3 a = c00 + (c10 - c00) * s;
                const glm::vec3 b = c01 + (c11 - c01) * s;
                Vertex v;
                v.pos = a + (b - a) * t;
                v.normal = n;
                fill(v, s, t);
                idx[size_t(j) * size_t(ns + 1) + size_t(i)] = add(v);
            }
        }
        for (int j = 0; j < nt; ++j) {
            for (int i = 0; i < ns; ++i) {
                const uint32_t a = idx[size_t(j) * size_t(ns + 1) + size_t(i)];
                const uint32_t b = a + 1;
                const uint32_t d = idx[size_t(j + 1) * size_t(ns + 1) + size_t(i)];
                const uint32_t c = d + 1;
                if (flip) {
                    tri(a, c, b);
                    tri(a, d, c);
                } else {
                    tri(a, b, c);
                    tri(a, c, d);
                }
            }
        }
        mMesh.quads += ns * nt;
    }

    // 平面四边形：a b c d 依次为四个角
    void quad(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n, int mat,
              const glm::vec2 uv[4], float ao, float floorY, float extra)
    {
        const glm::vec3 p[4] = { a, b, c, d };
        uint32_t ids[4];
        for (int i = 0; i < 4; ++i) {
            Vertex v;
            v.pos = p[i];
            v.normal = n;
            v.uv = uv[i];
            v.mat = float(mat);
            v.ao = ao;
            v.floorY = floorY;
            v.extra = extra;
            ids[i] = add(v);
        }
        if (glm::dot(glm::cross(b - a, c - a), n) < 0.0f) {
            tri(ids[0], ids[2], ids[1]);
            tri(ids[0], ids[3], ids[2]);
        } else {
            tri(ids[0], ids[1], ids[2]);
            tri(ids[0], ids[2], ids[3]);
        }
        ++mMesh.quads;
    }

    Mesh& mesh() { return mMesh; }

private:
    Mesh& mMesh;
};

// 把一盏灯的光晕四边形展开成顶点（定义在下面）
void pushHalo(Builder& b, int lightIndex, bool ceilingGlow);

// 一盏荧光灯的灯具：边框 + 凹陷的灯板 + 四个内侧壁
void addFixture(Builder& b, const lvl::Light& L, int lightIndex, float grime)
{
    const glm::vec3 T = L.axis;                                 // 长边方向
    const glm::vec3 D = L.down;                                 // 指向房间
    const glm::vec3 B = glm::normalize(glm::cross(D, T));       // 短边方向
    const auto P = [&](float u, float v, float w) { return L.center + T * u + B * v + D * w; };
    const float floorY = L.center.y - lvl::kCeil;

    const glm::vec2 uvFull[4] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
    const glm::vec2 uvZero[4] = { { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f } };

    // 外圈边框
    b.quad(P(-kFrameHalfU, -kFrameHalfV, kFrameDrop), P(kFrameHalfU, -kFrameHalfV, kFrameDrop),
           P(kFrameHalfU, kFrameHalfV, kFrameDrop), P(-kFrameHalfU, kFrameHalfV, kFrameDrop),
           D, MatFixture, uvZero, 1.0f, floorY, grime);

    // 灯板（自发光）。extra = 灯光编号，着色器据此查到这盏灯当前的亮度
    b.quad(P(-kPanelHalfU, -kPanelHalfV, kPanelDrop), P(kPanelHalfU, -kPanelHalfV, kPanelDrop),
           P(kPanelHalfU, kPanelHalfV, kPanelDrop), P(-kPanelHalfU, kPanelHalfV, kPanelDrop),
           D, MatLightPanel, uvFull, 1.0f, floorY, float(lightIndex));

    // 灯板四周的内侧壁：从边框内沿伸到凹陷的灯板边缘
    const float fu = kFrameHalfU, fv = kFrameHalfV, pu = kPanelHalfU, pv = kPanelHalfV;
    const float fd = kFrameDrop, pd = kPanelDrop;
    b.quad(P(-fu, -fv, fd), P(-fu, fv, fd), P(-pu, pv, pd), P(-pu, -pv, pd), T,  MatFixture, uvZero, 0.80f, floorY, grime);
    b.quad(P(fu, -fv, fd),  P(fu, fv, fd),  P(pu, pv, pd),  P(pu, -pv, pd),  -T, MatFixture, uvZero, 0.80f, floorY, grime);
    b.quad(P(-fu, -fv, fd), P(fu, -fv, fd), P(pu, -pv, pd), P(-pu, -pv, pd), B,  MatFixture, uvZero, 0.80f, floorY, grime);
    b.quad(P(-fu, fv, fd),  P(fu, fv, fd),  P(pu, pv, pd),  P(-pu, pv, pd),  -B, MatFixture, uvZero, 0.80f, floorY, grime);

    // 光晕：天花板上的亮斑 + 朝向相机的光晕。
    // 每个四边形直接展开成两个三角形（6 个顶点），按三角形列表绘制。
    pushHalo(b, lightIndex, true);
    ++b.mesh().fixtures;
}

// 把一盏灯的光晕四边形展开成顶点。ceilingGlow = 是否带天花板亮斑（荧光灯有，出口指示灯没有）
void pushHalo(Builder& b, int lightIndex, bool ceilingGlow)
{
    const glm::vec4 corners[4] = {
        glm::vec4(-1.0f, -1.0f, float(lightIndex), 0.0f),
        glm::vec4(1.0f, -1.0f, float(lightIndex), 0.0f),
        glm::vec4(1.0f, 1.0f, float(lightIndex), 0.0f),
        glm::vec4(-1.0f, 1.0f, float(lightIndex), 0.0f),
    };
    const int order[6] = { 0, 1, 2, 0, 2, 3 };
    const int kinds = ceilingGlow ? 2 : 1;
    for (int kind = 0; kind < kinds; ++kind) {
        for (int k = 0; k < 6; ++k) {
            glm::vec4 v = corners[order[k]];
            v.w = float(kind);           // 0 天花板亮斑，1 相机光晕
            b.mesh().haloQuads.push_back(v);
        }
    }
}

// 出口指示灯：深色灯箱 + 发绿的 EXIT 面，挂在走廊尽头的墙上（离墙约 2.5cm）。
// 发光面只用到贴图中间写着字的那一条。
void addExitSign(Builder& b, const lvl::Level& level, int lightIndex)
{
    const glm::vec3 C = level.exitCenter();
    const glm::vec3 N = level.exitNormal();     // 指向房间
    const glm::vec3 R = level.exitRight();      // 正对着看时的右手边
    const glm::vec3 U(0.0f, 1.0f, 0.0f);
    const float floorY = C.y - 2.15f;
    const glm::vec2 uvZero[4] = { { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f } };

    // 灯箱外壳：比发光面大一圈
    const glm::vec3 back = C - N * 0.012f;
    b.quad(back - R * 0.33f - U * 0.115f, back + R * 0.33f - U * 0.115f,
           back + R * 0.33f + U * 0.115f, back - R * 0.33f + U * 0.115f,
           N, MatVoid, uvZero, 1.0f, floorY, 0.0f);

    // 发光面
    const glm::vec2 uvSign[4] = { { 0.02f, 0.36f }, { 0.98f, 0.36f }, { 0.98f, 0.64f }, { 0.02f, 0.64f } };
    b.quad(C - R * 0.30f - U * 0.085f, C + R * 0.30f - U * 0.085f,
           C + R * 0.30f + U * 0.085f, C - R * 0.30f + U * 0.085f,
           N, MatExitSign, uvSign, 1.0f, floorY, float(lightIndex));

    // 绿色光晕：隔着走廊、转过拐角就能先看到一团绿光
    pushHalo(b, lightIndex, false);
    ++b.mesh().exitSigns;
}

} // namespace

Mesh buildMesh(const lvl::Level& level, uint64_t seed)
{
    Mesh m;
    Builder b(m);
    Rng rng(seed * 0x2545F4914F6CDD1DULL + 0x9E3779B9ULL);
    const glm::vec2 uvZero2[4] = { { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.0f } };

    for (const glm::ivec2& cc : level.floorCells()) {
        const lvl::Cell& cell = level.at(cc.x, cc.y);
        const glm::vec2 mn = level.cellMin(cc.x, cc.y);
        const glm::vec2 mx = mn + lvl::kCell;
        const auto H = [&](float x, float z) { return level.cellFloorHeight(cell, x - mn.x, z - mn.y); };

        const glm::vec3 p00(mn.x, H(mn.x, mn.y), mn.y);
        const glm::vec3 p10(mx.x, H(mx.x, mn.y), mn.y);
        const glm::vec3 p11(mx.x, H(mx.x, mx.y), mx.y);
        const glm::vec3 p01(mn.x, H(mn.x, mx.y), mx.y);
        glm::vec3 up = glm::normalize(glm::cross(p10 - p00, p01 - p00));
        if (up.y < 0.0f) up = -up;

        // 污渍程度：区域自身的"脏度" × 氛围加成（熄灭 / 昏暗 / 闪烁区更潮更脏）
        float grime = 0.5f;
        if (cell.region < level.regions().size()) grime = level.regions()[cell.region].grime;
        const lvl::Mood mood = lvl::Mood(cell.mood);
        if (mood == lvl::Mood::Dead || mood == lvl::Mood::Dim) grime = std::min(1.0f, grime + 0.35f);
        else if (mood == lvl::Mood::Flicker) grime = std::min(1.0f, grime + 0.15f);

        // ---------- 地面 ----------
        b.patch(p00, p10, p11, p01, up, kSubFloor, kSubFloor, [&](Vertex& v, float, float) {
            v.uv = glm::vec2(v.pos.x, v.pos.z) * 0.5f;
            v.mat = float(MatCarpet);
            v.floorY = v.pos.y;
            v.extra = grime;
            const float occ = level.wallOcclusion(glm::vec2(v.pos.x, v.pos.z), -1, -1, -1);
            v.ao = 1.0f - 0.55f * std::min(1.0f, occ);
        });

        // ---------- 天花板（与地面平行，竖直间距 = 层高） ----------
        const glm::vec3 lift(0.0f, lvl::kCeil, 0.0f);
        b.patch(p00 + lift, p10 + lift, p11 + lift, p01 + lift, -up, kSubFloor, kSubFloor, [&](Vertex& v, float, float) {
            v.uv = glm::vec2(v.pos.x, v.pos.z) * 0.5f;
            v.mat = float(MatCeiling);
            v.floorY = v.pos.y - lvl::kCeil;
            v.extra = grime;
            const float occ = level.wallOcclusion(glm::vec2(v.pos.x, v.pos.z), -1, -1, -1);
            v.ao = 1.0f - 0.28f * std::min(1.0f, occ);
        });

        // ---------- 四面墙（只画不连通的那一面） ----------
        for (int d = 0; d < 4; ++d) {
            if (!level.isWall(cc.x, cc.y, d)) continue;
            glm::vec2 a, bb;
            switch (d) {
                case lvl::PX: a = glm::vec2(mx.x, mn.y); bb = glm::vec2(mx.x, mx.y); break;
                case lvl::NX: a = glm::vec2(mn.x, mn.y); bb = glm::vec2(mn.x, mx.y); break;
                case lvl::PZ: a = glm::vec2(mn.x, mx.y); bb = glm::vec2(mx.x, mx.y); break;
                default:      a = glm::vec2(mn.x, mn.y); bb = glm::vec2(mx.x, mn.y); break;
            }
            const float ha = H(a.x, a.y);
            const float hb = H(bb.x, bb.y);
            const glm::vec3 w00(a.x, ha, a.y);
            const glm::vec3 w10(bb.x, hb, bb.y);
            const glm::vec3 n(-float(lvl::kDirX[d]), 0.0f, -float(lvl::kDirZ[d]));   // 指向格子内部
            b.patch(w00, w10, w10 + lift, w00 + lift, n, kSubWallU, kSubWallV, [&](Vertex& v, float s, float) {
                const float along = (d == lvl::PX || d == lvl::NX) ? v.pos.z : v.pos.x;
                v.uv = glm::vec2(along * 0.5f, v.pos.y * 0.5f);
                v.mat = float(MatWallpaper);
                v.extra = grime;
                v.floorY = ha + (hb - ha) * s;
                const float lh = v.pos.y - v.floorY;                 // 离地高度
                const float aoBase = 1.0f - 0.45f * (1.0f - smooth01(lh / 0.9f));          // 墙脚
                const float aoTop  = 1.0f - 0.18f * (1.0f - smooth01((lvl::kCeil - lh) / 0.6f));   // 墙顶
                const glm::vec2 q(v.pos.x + n.x * 0.05f, v.pos.z + n.z * 0.05f);
                const float occ = level.wallOcclusion(q, cc.x, cc.y, d);                    // 与别的墙相交的阴角
                v.ao = aoBase * aoTop * (1.0f - 0.40f * std::min(1.0f, occ));
            });
        }

        // ---------- 低恐细节：昏暗 / 熄灭区段里，偶尔有一块吊顶板脱落、悬垂着 ----------
        const bool gloomy = (mood == lvl::Mood::Dead || mood == lvl::Mood::Dim || mood == lvl::Mood::Flicker);
        if (gloomy && cell.ramp == 4 && rng.chance(0.11f)) {
            const float ceilY = cell.h0 + lvl::kCeil;
            const int tx = rng.nextInt(2), ty = rng.nextInt(2);             // 2x2 块 1m 板里选一块
            const float x0 = mn.x + float(tx), z0 = mn.y + float(ty);
            const int hinge = rng.nextInt(4);
            const float ang = rng.range(0.55f, 0.95f);                       // 下垂角度（弧度）
            // 铰链边的中点与方向
            glm::vec2 hingeA, hingeB;
            switch (hinge) {
                case 0: hingeA = glm::vec2(x0, z0);      hingeB = glm::vec2(x0 + 1.0f, z0); break;
                case 1: hingeA = glm::vec2(x0 + 1.0f, z0); hingeB = glm::vec2(x0 + 1.0f, z0 + 1.0f); break;
                case 2: hingeA = glm::vec2(x0, z0 + 1.0f); hingeB = glm::vec2(x0 + 1.0f, z0 + 1.0f); break;
                default: hingeA = glm::vec2(x0, z0);     hingeB = glm::vec2(x0, z0 + 1.0f); break;
            }
            // 从铰链指向板中心的方向
            const glm::vec2 mid(0.5f * (hingeA.x + hingeB.x), 0.5f * (hingeA.y + hingeB.y));
            const glm::vec2 center(x0 + 0.5f, z0 + 0.5f);
            glm::vec2 e = glm::normalize(center - mid);
            // 洞口：露出上面的黑暗空腔
            const glm::vec3 v00(x0, ceilY - 0.004f, z0), v10(x0 + 1.0f, ceilY - 0.004f, z0);
            const glm::vec3 v11(x0 + 1.0f, ceilY - 0.004f, z0 + 1.0f), v01(x0, ceilY - 0.004f, z0 + 1.0f);
            b.quad(v00, v10, v11, v01, glm::vec3(0.0f, -1.0f, 0.0f), MatVoid, uvZero2, 1.0f, cell.h0, grime);
            // 悬垂的板：绕铰链向下转 ang，朝向房间的面
            const glm::vec3 ha(hingeA.x, ceilY - 0.006f, hingeA.y);
            const glm::vec3 hb(hingeB.x, ceilY - 0.006f, hingeB.y);
            const glm::vec3 dir = glm::vec3(e.x * std::cos(ang), -std::sin(ang), e.y * std::cos(ang));
            const glm::vec3 tn = glm::normalize(glm::vec3(e.x * std::sin(ang), -std::cos(ang), e.y * std::sin(ang)));
            const glm::vec2 tuv[4] = { { ha.x * 0.5f, ha.z * 0.5f }, { hb.x * 0.5f, hb.z * 0.5f },
                                       { (hb.x + dir.x) * 0.5f, (hb.z + dir.z) * 0.5f }, { (ha.x + dir.x) * 0.5f, (ha.z + dir.z) * 0.5f } };
            b.quad(ha, hb, hb + dir, ha + dir, tn, MatCeiling, tuv, 0.85f, cell.h0, grime);
            ++m.looseTiles;
        }
    }

    // ---------- 灯具 ----------
    for (size_t i = 0; i < level.lights().size(); ++i) {
        const lvl::Light& L = level.lights()[i];
        float grime = 0.5f;
        if (L.region < level.regions().size()) grime = level.regions()[L.region].grime;
        if (L.special == 0) addFixture(b, L, int(i), grime);
        else                 addExitSign(b, level, int(i));
    }

    return m;
}

} // namespace mesh
