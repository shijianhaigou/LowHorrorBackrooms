#include "Level.h"
#include "Rng.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <queue>
#include <sstream>

namespace lvl {

namespace {

constexpr float kEps = 1.0e-3f;   // 判断两面地面"等高"的容差（米）

struct GenParams
{
    float turnProb = 0.72f;   // 一段走完后转弯（带转角块）的概率
    float rampProb = 0.46f;   // 一段做成坡道的概率
    float slopeMin = 0.10f;   // 坡度范围（升高 / 水平距离）
    float slopeMax = 0.17f;
    int   minLen   = 3;       // 每段的列数范围（每列 2 米）
    int   maxLen   = 7;
};

inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float smooth01(float x) { x = clamp01(x); return x * x * (3.0f - 2.0f * x); }

// 与 Camera.h 的约定一致：front.xz = (cos yaw, sin yaw)
inline float yawOf(int d) { return std::atan2(float(kDirZ[d]), float(kDirX[d])) * 57.295779513f; }

// 某种氛围下灯的基础亮度
inline float moodBaseLevel(Mood m)
{
    switch (m) {
        case Mood::Normal:  return 1.00f;
        case Mood::Dim:     return 0.34f;
        case Mood::Flicker: return 1.00f;
        case Mood::Dead:    return 0.00f;
        case Mood::Cold:    return 0.82f;
    }
    return 1.0f;
}

// 每盏灯的亮度有细微差别（由位置决定，保证可复现）
inline float lightVariation(const Light& L)
{
    float s = std::sin(L.center.x * 12.9898f + L.center.z * 78.233f) * 43758.5453f;
    return 0.95f + 0.08f * (s - std::floor(s));
}

inline float distPointSegment(glm::vec2 p, glm::vec2 a, glm::vec2 b)
{
    glm::vec2 ab = b - a;
    float len2 = glm::dot(ab, ab);
    float t = (len2 > 0.0f) ? clamp01(glm::dot(p - a, ab) / len2) : 0.0f;
    return glm::length(p - (a + ab * t));
}

// 把圆心 p 推到线段 ab 之外，使半径 r 的圆不与该线段相交（圆心在哪一侧就推向哪一侧）
inline void pushOut(glm::vec2& p, float r, glm::vec2 a, glm::vec2 b, bool& moved)
{
    glm::vec2 ab = b - a;
    float len2 = glm::dot(ab, ab);
    float t = (len2 > 0.0f) ? clamp01(glm::dot(p - a, ab) / len2) : 0.0f;
    glm::vec2 q = a + ab * t;
    glm::vec2 d = p - q;
    float dist2 = glm::dot(d, d);
    if (dist2 >= r * r) return;
    float dist = std::sqrt(dist2);
    if (dist < 1.0e-6f) {
        // 圆心正好落在墙线上：沿墙的左法线推开
        glm::vec2 n(-ab.y, ab.x);
        n = glm::normalize(n);
        p = q + n * r;
    } else {
        p = q + d * (r / dist);
    }
    moved = true;
}

// 单侧墙（另一侧是实体）：无论圆心目前在墙的哪一侧，都把它推到 inside 方向、离墙 r 的位置。
// 这样即使一帧之内跨过了墙（隧穿），也会被拉回可行走的一侧，而不会被推到墙外。
inline void pushOutSide(glm::vec2& p, float r, glm::vec2 a, glm::vec2 b, glm::vec2 inside, bool& moved)
{
    const glm::vec2 ab = b - a;
    const float len = std::sqrt(glm::dot(ab, ab));
    if (len < 1.0e-6f) return;
    const glm::vec2 u = ab / len;
    const float signedDist = glm::dot(p - a, inside);      // 到墙线的有符号距离，inside 方向为正
    if (signedDist >= r) return;                            // 已经在可行走一侧足够远
    const float t = glm::dot(p - a, u);                     // 投影点在线段上的位置
    if (t < 0.0f || t > len) {
        // 投影落在线段端点之外：按端点做圆角推开（绕过柱子等凸角）
        const glm::vec2 e = (t < 0.0f) ? a : b;
        const glm::vec2 d = p - e;
        const float dist = std::sqrt(glm::dot(d, d));
        if (dist < r && dist > 1.0e-6f) {
            p = e + d * (r / dist);
            moved = true;
        }
        return;
    }
    p = p - inside * (signedDist - r);
    moved = true;
}

// 遍历以 (cx, cz) 为中心、radius 格范围内的所有墙段，回调 fn(a, b, 所属格, 方向)
// 只用到 Level 的公开接口
template <class F>
void forEachWall(const Level& L, int cx, int cz, int radius, F&& fn)
{
    for (int dz = -radius; dz <= radius; ++dz) {
        for (int dx = -radius; dx <= radius; ++dx) {
            glm::ivec2 cc(cx + dx, cz + dz);
            if (!L.walkable(cc.x, cc.y)) continue;
            glm::vec2 mn = L.cellMin(cc.x, cc.y);
            glm::vec2 mx = mn + kCell;
            if (L.isWall(cc.x, cc.y, PX)) fn(glm::vec2(mx.x, mn.y), glm::vec2(mx.x, mx.y), cc, PX);
            if (L.isWall(cc.x, cc.y, NX)) fn(glm::vec2(mn.x, mn.y), glm::vec2(mn.x, mx.y), cc, NX);
            if (L.isWall(cc.x, cc.y, PZ)) fn(glm::vec2(mn.x, mx.y), glm::vec2(mx.x, mx.y), cc, PZ);
            if (L.isWall(cc.x, cc.y, NZ)) fn(glm::vec2(mn.x, mn.y), glm::vec2(mx.x, mn.y), cc, NZ);
        }
    }
}

// 离 p 最近的可行走格子的中心
glm::vec2 nearestWalkableCenter(const Level& L, glm::vec2 p)
{
    glm::ivec2 c = L.worldToCell(p);
    for (int rad = 0; rad < 8; ++rad) {
        for (int dz = -rad; dz <= rad; ++dz) {
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::abs(dx) != rad && std::abs(dz) != rad) continue;
                if (L.walkable(c.x + dx, c.y + dz)) {
                    glm::vec2 mn = L.cellMin(c.x + dx, c.y + dz);
                    return mn + kCell * 0.5f;
                }
            }
        }
    }
    return p;
}

} // namespace

const char* moodName(Mood m)
{
    switch (m) {
        case Mood::Normal:  return "normal";
        case Mood::Dim:     return "dim";
        case Mood::Flicker: return "flicker";
        case Mood::Dead:    return "dead";
        case Mood::Cold:    return "cold";
    }
    return "?";
}

const char* poiKindName(int kind)
{
    static const char* names[] = {
        "spawn", "corridor", "room", "ramp_up", "ramp_down", "corner",
        "flicker", "dead", "dim", "cold", "dead_end", "branch", "exit"
    };
    if (kind < 0 || kind >= Poi::kCount) return "?";
    return names[kind];
}

// ============================================================================
// 查询
// ============================================================================
float Level::cellFloorHeight(const Cell& c, float lx, float lz) const
{
    if (c.ramp == 4) return c.h0;
    float t;
    switch (c.ramp) {
        case PX: t = lx / kCell;          break;
        case NX: t = 1.0f - lx / kCell;   break;
        case PZ: t = lz / kCell;          break;
        default: t = 1.0f - lz / kCell;   break;
    }
    return c.h0 + (c.h1 - c.h0) * t;
}

glm::vec2 Level::cellMin(int cx, int cz) const
{
    return glm::vec2((float(cx) - kGrid * 0.5f) * kCell, (float(cz) - kGrid * 0.5f) * kCell);
}

glm::ivec2 Level::worldToCell(glm::vec2 p) const
{
    return glm::ivec2(int(std::floor(p.x / kCell + kGrid * 0.5f)),
                      int(std::floor(p.y / kCell + kGrid * 0.5f)));
}

glm::vec2 Level::columnCenter(glm::ivec2 base, int dir, int width, int k) const
{
    const glm::ivec2 c0 = base + dv(dir) * k;                           // 宽度方向 j = 0
    const glm::ivec2 c1 = c0 + dv(dirRight(dir)) * (width - 1);         // 宽度方向 j = width-1
    const glm::vec2 a = cellMin(std::min(c0.x, c1.x), std::min(c0.y, c1.y));
    const glm::vec2 b = cellMin(std::max(c0.x, c1.x), std::max(c0.y, c1.y)) + kCell;
    return (a + b) * 0.5f;
}

glm::vec2 Level::blockCenter(glm::ivec2 base, int dir, int width) const
{
    const int r = dirRight(dir);
    const glm::vec2 mn = cellMin(base.x, base.y);
    return mn + glm::vec2(float(kDirX[dir] + kDirX[r]), float(kDirZ[dir] + kDirZ[r])) * (kCell * 0.5f * float(width));
}

void Level::edgeEndpoints(int cx, int cz, int dir, glm::vec2& pa, glm::vec2& pb) const
{
    glm::vec2 mn = cellMin(cx, cz);
    glm::vec2 mx = mn + kCell;
    switch (dir) {
        case PX: pa = glm::vec2(mx.x, mn.y); pb = glm::vec2(mx.x, mx.y); break;
        case NX: pa = glm::vec2(mn.x, mn.y); pb = glm::vec2(mn.x, mx.y); break;
        case PZ: pa = glm::vec2(mn.x, mx.y); pb = glm::vec2(mx.x, mx.y); break;
        default: pa = glm::vec2(mn.x, mn.y); pb = glm::vec2(mx.x, mn.y); break;
    }
}

float Level::floorAtCell(int cx, int cz, glm::vec2 worldXZ) const
{
    glm::vec2 mn = cellMin(cx, cz);
    return cellFloorHeight(at(cx, cz), worldXZ.x - mn.x, worldXZ.y - mn.y);
}

void Level::buildOpenMask()
{
    mOpenMask.assign(size_t(kGrid) * size_t(kGrid), 0);
    for (int cz = 0; cz < kGrid; ++cz) {
        for (int cx = 0; cx < kGrid; ++cx) {
            if (!walkable(cx, cz)) continue;
            uint8_t bits = 0;
            for (int d = 0; d < 4; ++d) {
                if (isOpenSlow(cx, cz, d)) bits |= uint8_t(1u << (2 * d));
            }
            mOpenMask[size_t(cz) * kGrid + size_t(cx)] = bits;
        }
    }
}

bool Level::isOpenSlow(int cx, int cz, int dir) const
{
    if (!walkable(cx, cz)) return false;
    const int nx = cx + kDirX[dir];
    const int nz = cz + kDirZ[dir];
    if (!walkable(nx, nz)) return false;
    // 公共边两端的地面高度都必须一致，才算连通
    glm::vec2 pa, pb;
    edgeEndpoints(cx, cz, dir, pa, pb);
    if (std::fabs(floorAtCell(cx, cz, pa) - floorAtCell(nx, nz, pa)) > kEps) return false;
    if (std::fabs(floorAtCell(cx, cz, pb) - floorAtCell(nx, nz, pb)) > kEps) return false;
    return true;
}

bool Level::floorHeightAt(glm::vec2 worldXZ, float* outHeight) const
{
    glm::ivec2 c = worldToCell(worldXZ);
    if (!walkable(c.x, c.y)) return false;
    if (outHeight) *outHeight = floorAtCell(c.x, c.y, worldXZ);
    return true;
}

bool Level::ceilHeightAt(glm::vec2 worldXZ, float* outHeight) const
{
    if (!floorHeightAt(worldXZ, outHeight)) return false;
    *outHeight += kCeil;
    return true;
}

void Level::resolveCircle(glm::vec2& p, float radius) const
{
    glm::ivec2 c = worldToCell(p);
    for (int iter = 0; iter < 4; ++iter) {
        bool moved = false;
        forEachWall(*this, c.x, c.y, 1, [&](glm::vec2 a, glm::vec2 b, glm::ivec2 cell, int dir) {
            const glm::ivec2 n = cell + dv(dir);
            if (walkable(n.x, n.y)) {
                // 两侧都是地面、只是高度不同（高差墙）：圆心在哪侧就推回哪侧
                pushOut(p, radius, a, b, moved);
            } else {
                // 另一侧是实体：始终推回可行走的一侧，防止一帧跨过墙体
                const glm::vec2 inside(-float(kDirX[dir]), -float(kDirZ[dir]));
                pushOutSide(p, radius, a, b, inside, moved);
            }
        });
        if (!moved) break;
    }
}

void Level::moveCircle(glm::vec2& p, glm::vec2 delta, float radius) const
{
    // 每个小步的位移必须明显小于碰撞半径：这样圆心在一步之内不可能跨过任何一面墙
    const float len = std::sqrt(glm::dot(delta, delta));
    const float maxStep = radius * 0.4f;
    const int steps = std::max(1, int(std::ceil(len / maxStep)));
    const glm::vec2 step = delta / float(steps);
    for (int i = 0; i < steps; ++i) {
        p += step;
        resolveCircle(p, radius);
    }
}

float Level::distanceToWall(glm::vec2 p) const
{
    glm::ivec2 c = worldToCell(p);
    float best = 1.0e9f;
    forEachWall(*this, c.x, c.y, 1, [&](glm::vec2 a, glm::vec2 b, glm::ivec2, int) {
        best = std::min(best, distPointSegment(p, a, b));
    });
    return best;
}

bool Level::lineOfSight(glm::vec2 a, glm::vec2 b) const
{
    glm::vec2 dir = b - a;
    const float len = std::sqrt(glm::dot(dir, dir));
    glm::ivec2 c = worldToCell(a);
    if (!walkable(c.x, c.y)) return false;
    if (len < 1.0e-5f) return true;
    dir /= len;

    glm::vec2 mn = cellMin(c.x, c.y);
    const float inf = 1.0e9f;
    int stepX = 1, stepZ = 1;
    float tMaxX = inf, tMaxZ = inf, tDeltaX = inf, tDeltaZ = inf;
    if (std::fabs(dir.x) > 1.0e-7f) {
        stepX = dir.x > 0.0f ? 1 : -1;
        tMaxX = ((dir.x > 0.0f ? mn.x + kCell : mn.x) - a.x) / dir.x;
        tDeltaX = kCell / std::fabs(dir.x);
    }
    if (std::fabs(dir.y) > 1.0e-7f) {
        stepZ = dir.y > 0.0f ? 1 : -1;
        tMaxZ = ((dir.y > 0.0f ? mn.y + kCell : mn.y) - a.y) / dir.y;
        tDeltaZ = kCell / std::fabs(dir.y);
    }

    // 逐格步进：每跨过一条格边就检查这条边是否连通。
    // 注意先判断"终点是不是已经在这一格里"：终点附近朝着墙的方向，下一条格边可能就是墙，
    // 但线段并没有真的穿过去，不能因此判成被挡住。
    for (int guard = 0; guard < 8 * kGrid; ++guard) {
        float t;
        if (tMaxX <= tMaxZ) {
            if (tMaxX > len) return true;
            if (!isOpen(c.x, c.y, stepX > 0 ? PX : NX)) return false;
            c.x += stepX;
            t = tMaxX;
            tMaxX += tDeltaX;
        } else {
            if (tMaxZ > len) return true;
            if (!isOpen(c.x, c.y, stepZ > 0 ? PZ : NZ)) return false;
            c.y += stepZ;
            t = tMaxZ;
            tMaxZ += tDeltaZ;
        }
        (void)t;
    }
    return false;
}

float Level::sightDistance(glm::vec2 p, glm::vec2 dir) const
{
    glm::ivec2 c = worldToCell(p);
    if (!walkable(c.x, c.y)) return 0.0f;
    const float len = std::sqrt(glm::dot(dir, dir));
    if (len < 1.0e-6f) return 0.0f;
    dir /= len;

    // 与 lineOfSight 相同的网格步进，只是遇到第一堵不通的边就返回距离
    glm::vec2 mn = cellMin(c.x, c.y);
    const float inf = 1.0e9f;
    int stepX = 1, stepZ = 1;
    float tMaxX = inf, tMaxZ = inf, tDeltaX = inf, tDeltaZ = inf;
    if (std::fabs(dir.x) > 1.0e-7f) {
        stepX = dir.x > 0.0f ? 1 : -1;
        tMaxX = ((dir.x > 0.0f ? mn.x + kCell : mn.x) - p.x) / dir.x;
        tDeltaX = kCell / std::fabs(dir.x);
    }
    if (std::fabs(dir.y) > 1.0e-7f) {
        stepZ = dir.y > 0.0f ? 1 : -1;
        tMaxZ = ((dir.y > 0.0f ? mn.y + kCell : mn.y) - p.y) / dir.y;
        tDeltaZ = kCell / std::fabs(dir.y);
    }
    for (int guard = 0; guard < 8 * kGrid; ++guard) {
        float t;
        if (tMaxX <= tMaxZ) {
            if (!isOpen(c.x, c.y, stepX > 0 ? PX : NX)) return tMaxX;
            c.x += stepX;
            t = tMaxX;
            tMaxX += tDeltaX;
        } else {
            if (!isOpen(c.x, c.y, stepZ > 0 ? PZ : NZ)) return tMaxZ;
            c.y += stepZ;
            t = tMaxZ;
            tMaxZ += tDeltaZ;
        }
        if (!walkable(c.x, c.y)) return t;
    }
    return 1000.0f;
}

float Level::wallOcclusion(glm::vec2 p, int ignoreCx, int ignoreCz, int ignoreDir) const
{
    glm::ivec2 c = worldToCell(p);
    // 把被忽略的那面墙规范化到 +x / +z 方向的格边
    int icx = ignoreCx, icz = ignoreCz, idir = ignoreDir;
    if (idir == NX) { icx += 1; idir = PX; }
    else if (idir == NZ) { icz += 1; idir = PZ; }

    constexpr float kR = 1.35f;      // 墙脚遮蔽的影响半径（米）
    float occ = 0.0f;
    forEachWall(*this, c.x, c.y, 1, [&](glm::vec2 a, glm::vec2 b, glm::ivec2 cell, int dir) {
        int ecx = cell.x, ecz = cell.y, edir = dir;
        if (dir == NX) { ecx += 1; edir = PX; }
        else if (dir == NZ) { ecz += 1; edir = PZ; }
        if (icx >= 0 && icx == ecx && icz == ecz && idir == edir) return;
        const float d = distPointSegment(p, a, b);
        const float f = 1.0f - smooth01(d / kR);
        occ += f * f;
    });
    return occ;
}

void Level::buildLightGrid(std::vector<uint8_t>& idx, std::vector<uint8_t>& vis, std::vector<uint8_t>& ind) const
{
    const int n = kGrid * kSub;
    const size_t total = size_t(n) * size_t(n) * kLightSlots;
    idx.assign(total, 255);
    vis.assign(total, 0);
    ind.assign(total, 0);
    // 第 s 层、第 ty 行、第 tx 列
    const auto texel = [n](int tx, int ty, int s) -> size_t {
        return (size_t(s) * size_t(n) + size_t(ty)) * size_t(n) + size_t(tx);
    };

    constexpr int   kKeep        = 12;    // 每个格子先按重要程度保留的灯数（每个子格最多用到 8 盏）
    constexpr float kIndirect    = 0.18f; // 间接光相对直接光的最大比例
    constexpr float kBounceDecay = 0.55f; // 沿着可行走区域每多绕过一个格子的衰减
    constexpr float kIndirectWeight = 0.5f; // 挑选灯时间接光相当于同样强度直接光的几成

    const int lightCount = int(mLights.size());
    const int cellCount  = kGrid * kGrid;
    const float reach    = kLightRange + kCell;

    // ---- 每盏灯的"间接光"分布 ----
    // 灯照亮了周围的墙面、地面和天花板，它们会把光漫反射到隔着一堵墙或一个拐角的地方。
    // 这里在可行走格子上做广度优先搜索，用"绕过去的格数 g"来近似：
    // 与灯同格的格子拿到 kIndirect，每多绕一格乘 kBounceDecay。
    std::vector<std::vector<uint8_t>> bounce{ size_t(lightCount) };
    std::vector<uint8_t> dist(size_t(cellCount), uint8_t(255));
    std::vector<int>     queue;
    const auto bounceMap = [&](int li) -> const std::vector<uint8_t>& {
        std::vector<uint8_t>& map = bounce[size_t(li)];
        if (!map.empty()) return map;
        map.assign(size_t(cellCount), 0);
        const Light& L = mLights[size_t(li)];
        const glm::ivec2 lc = worldToCell(glm::vec2(L.pos.x, L.pos.z));
        if (walkable(lc.x, lc.y)) {
            std::fill(dist.begin(), dist.end(), uint8_t(255));
            queue.clear();
            queue.push_back(indexOf(lc));
            dist[size_t(queue[0])] = 0;
            float weight = kIndirect;
            size_t head = 0;
            while (head < queue.size()) {
                const size_t layerStart = head;
                const size_t layerEnd   = queue.size();
                const uint8_t q = uint8_t(255.0f * weight + 0.5f);
                for (size_t i = layerStart; i < layerEnd; ++i) map[size_t(queue[i])] = q;
                if (q == 0) break;                       // 已经弱到存不下了
                weight *= kBounceDecay;
                for (size_t i = layerStart; i < layerEnd; ++i) {
                    const int ci = queue[i];
                    const int cx = ci % kGrid, cz = ci / kGrid;
                    for (int d = 0; d < 4; ++d) {
                        if (!isOpen(cx, cz, d)) continue;
                        const int ni = indexOf(glm::ivec2(cx + kDirX[d], cz + kDirZ[d]));
                        if (dist[size_t(ni)] != 255) continue;
                        dist[size_t(ni)] = 1;
                        queue.push_back(ni);
                    }
                }
                head = queue.size();
            }
        }
        // 向实体格子外扩两圈：贴墙的位置做插值时才有值可用
        for (int pass = 0; pass < 2; ++pass) {
            const std::vector<uint8_t> prev = map;
            for (int cz = 0; cz < kGrid; ++cz) {
                for (int cx = 0; cx < kGrid; ++cx) {
                    if (walkable(cx, cz)) continue;
                    int best = 0;
                    for (int dz = -1; dz <= 1; ++dz) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int nx = cx + dx, nz = cz + dz;
                            if (nx < 0 || nz < 0 || nx >= kGrid || nz >= kGrid) continue;
                            best = std::max(best, int(prev[size_t(nz) * kGrid + size_t(nx)]));
                        }
                    }
                    map[size_t(cz) * kGrid + size_t(cx)] = uint8_t(best);
                }
            }
        }
        return map;
    };

    // 间接光在格子中心处取值，格子之间双线性插值。
    // 注意 map 是按"格子下标"存的，世界坐标要先加上原点偏移再除以格长才是格子下标
    //（曾经漏了偏移，结果所有位置取到的都是地图角上的 0，间接光整项失效）。
    const auto bounceAt = [&](const std::vector<uint8_t>& map, glm::vec2 p) -> int {
        const float fx = (p.x + kHalf) / kCell - 0.5f;
        const float fz = (p.y + kHalf) / kCell - 0.5f;
        const int   x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
        const float tx = fx - float(x0), tz = fz - float(z0);
        const auto at = [&](int cx, int cz) -> int {
            cx = std::max(0, std::min(kGrid - 1, cx));
            cz = std::max(0, std::min(kGrid - 1, cz));
            return map[size_t(cz) * kGrid + size_t(cx)];
        };
        const float a = float(at(x0, z0)),     b = float(at(x0 + 1, z0));
        const float c = float(at(x0, z0 + 1)), d = float(at(x0 + 1, z0 + 1));
        const float top = a + (b - a) * tx;
        const float bot = c + (d - c) * tx;
        return int(top + (bot - top) * tz + 0.5f);
    };

    // ---- 软阴影用的采样点 ----
    // 采样点不只在灯板（长 1.2m）上，还沿长边方向散到 ±1.2m、沿短边方向散到 ±0.9m，
    // 相当于把灯板四周被照亮的墙面和天花板也当成发光面：阴影边缘有宽度随距离增长的半影。
    // 两个方向都要有采样点，否则遮挡的墙角正好落在长边方向上时没有半影。
    // 短边方向 = down x axis（水平）。
    // 采样点必须留在可行走区域里：灯离墙很近时（走廊尽头、路口旁边），偏得太远的点会落进墙体，
    // 那样这盏灯对所有位置的可见性都会凭空打折，所以越界的点要往回收到灯板附近。
    std::vector<std::array<glm::vec2, 5>> sampleCache(size_t(lightCount) == 0 ? 1 : size_t(lightCount));
    std::vector<uint8_t> sampleReady(size_t(lightCount) == 0 ? 1 : size_t(lightCount), 0);
    const auto lampSamples = [&](int li) -> const std::array<glm::vec2, 5>& {
        if (sampleReady[size_t(li)]) return sampleCache[size_t(li)];
        sampleReady[size_t(li)] = 1;
        std::array<glm::vec2, 5>& sp = sampleCache[size_t(li)];
        const Light& L = mLights[size_t(li)];
        const glm::vec2 lp(L.pos.x, L.pos.z);
        const glm::vec2 ax(L.axis.x, L.axis.z);
        const glm::vec2 bs = glm::normalize(glm::vec2(L.down.y * L.axis.z - L.down.z * L.axis.y,
                                                      L.down.z * L.axis.x - L.down.x * L.axis.z));
        sp[0] = lp;
        const glm::vec2 offsets[4] = { ax * 1.2f, -ax * 1.2f, bs * 0.9f, -bs * 0.9f };
        for (int k = 0; k < 4; ++k) {
            sp[size_t(k) + 1] = lp;
            for (float scale : { 1.0f, 0.75f, 0.5f, 0.3f }) {
                const glm::vec2 q = lp + offsets[k] * scale;
                const glm::ivec2 qc = worldToCell(q);
                if (walkable(qc.x, qc.y) && distanceToWall(q) > 0.20f) { sp[size_t(k) + 1] = q; break; }
            }
        }
        return sp;
    };

    struct Cand {
        float pot;        // 贡献 = 距离衰减 × (可见性 + 权重的间接光)，用来排序和选槽位
        float reach;      // 只有距离衰减，用来判断后面的灯是否已经不可能更亮
        int li;
        uint8_t visV;
        uint8_t indV;
    };
    const auto byPot = [](const Cand& a, const Cand& b) {
        return a.pot != b.pot ? a.pot > b.pot : a.li < b.li;
    };
    std::vector<Cand> ranked;
    std::vector<Cand> chosen;

    for (const glm::ivec2& cc : mFloorCells) {
        const Cell& cell = at(cc.x, cc.y);
        const glm::vec2 mn = cellMin(cc.x, cc.y);
        const glm::vec2 center = mn + kCell * 0.5f;
        const float fhC = cellFloorHeight(cell, kCell * 0.5f, kCell * 0.5f);

        // 这个格子附近的候选灯（对整格只筛一次）
        ranked.clear();
        for (int li = 0; li < lightCount; ++li) {
            const Light& L = mLights[size_t(li)];
            const glm::vec3 d = L.pos - glm::vec3(center.x, fhC, center.y);
            if (glm::dot(d, d) > reach * reach) continue;
            const float de = std::sqrt(glm::dot(d, d) + 0.25f);
            Cand c;
            // 与着色器里相同的距离衰减曲线，用来衡量一盏灯在这里有多重要；熄灭的灯排在最后
            c.pot = c.reach = 6.0f / (1.0f + 0.35f * de + 0.12f * de * de)
                  * (Mood(L.mood) == Mood::Dead ? 0.12f : 1.0f);
            c.li = li;
            c.visV = 0;
            c.indV = 0;
            ranked.push_back(c);
        }
        std::sort(ranked.begin(), ranked.end(), byPot);
        if (int(ranked.size()) > kKeep) ranked.resize(size_t(kKeep));
        if (ranked.empty()) continue;

        for (int sy = 0; sy < kSub; ++sy) {
            for (int sx = 0; sx < kSub; ++sx) {
                const glm::vec2 p = mn + glm::vec2((float(sx) + 0.5f) * kCell / float(kSub),
                                                   (float(sy) + 0.5f) * kCell / float(kSub));
                const float fh = cellFloorHeight(cell, p.x - mn.x, p.y - mn.y);

                // 在这个子格的位置上逐盏算出"实际能照到这里多少"，再保留贡献最大的 kLightSlots 盏。
                // 候选灯已经按距离衰减从大到小排好：被墙挡住、也不漏光的灯贡献是 0，不占槽位，
                // 位置让给更远、但照得到这里的灯（例如柱子背光的那一面，或者拐角后面）。
                chosen.clear();
                for (const Cand& raw : ranked) {
                    // 已选满 8 盏，而剩下这盏即使完全可见也只能达到已选最后一盏的 1/1.2：
                    // 候选灯是按距离衰减排好的，后面的只会更暗，可以直接不看
                    if (int(chosen.size()) == kLightSlots && raw.reach * 1.2f <= chosen.back().pot) break;
                    Cand cd = raw;
                    {
                        const Light& L = mLights[size_t(cd.li)];
                        const glm::vec3 d = L.pos - glm::vec3(p.x, fh, p.y);
                        const float de = std::sqrt(glm::dot(d, d) + 0.25f);
                        // 与着色器里相同的距离衰减曲线；熄灭的灯排在最后
                        cd.reach = 6.0f / (1.0f + 0.35f * de + 0.12f * de * de)
                                 * (Mood(L.mood) == Mood::Dead ? 0.12f : 1.0f);
                    }
                    // 软阴影：对这盏灯的 5 个采样点分别做视线判断后取平均（采样点的选取见 lampSamples）
                    const std::array<glm::vec2, 5>& sp = lampSamples(cd.li);
                    int seen = 0;
                    for (const glm::vec2& s : sp) seen += lineOfSight(p, s) ? 1 : 0;
                    cd.visV = uint8_t(seen * 51);
                    cd.indV = uint8_t(bounceAt(bounceMap(cd.li), p));
                    cd.pot = cd.reach * (float(cd.visV) + kIndirectWeight * float(cd.indV)) / 255.0f;
                    if (cd.pot <= 0.0f) continue;          // 这盏灯照不到这里
                    // 按贡献从大到小插进已选列表，超过 8 盏就丢掉最后一盏
                    chosen.insert(std::lower_bound(chosen.begin(), chosen.end(), cd, byPot), cd);
                    if (int(chosen.size()) > kLightSlots) chosen.pop_back();
                }
                // 一盏灯都照不到（完全被墙围住的死角）：仍然记下最近的一盏，
                // 让这个子格在着色器里有一条可用记录（可见性为 0，只靠环境光）。
                if (chosen.empty()) {
                    Cand cd = ranked.front();
                    const glm::vec2 s0 = lampSamples(cd.li)[0];
                    cd.visV = lineOfSight(p, s0) ? 255 : 0;
                    cd.indV = 0;
                    cd.pot = cd.reach * float(cd.visV) / 255.0f;
                    chosen.push_back(cd);
                }

                // 槽位分配：每盏灯有一个"首选槽位"（编号 mod 8）。按重要程度从高到低依次占用，
                // 首选槽位已经被占就顺延到下一个空位。相邻子格只要灯的集合相同，分配结果就完全
                // 一致，着色器对同一层做双线性插值时不会把不同的灯混在一起；集合只在末位（最不
                // 重要的那盏）变化时，其余灯的槽位也不受影响。
                const int tx = cc.x * kSub + sx;
                const int ty = cc.y * kSub + sy;
                bool used[kLightSlots] = {};
                for (const Cand& cd : chosen) {
                    int slot = cd.li % kLightSlots;
                    while (used[slot]) slot = (slot + 1) % kLightSlots;
                    used[slot] = true;
                    idx[texel(tx, ty, slot)] = uint8_t(cd.li);
                    vis[texel(tx, ty, slot)] = cd.visV;
                    ind[texel(tx, ty, slot)] = cd.indV;
                }
            }
        }
    }

    // ---- 3x3 平滑 ----
    // 贴着遮挡物的位置半影很窄，单个子格的台阶仍看得出来；在"同一层放的是同一盏灯"的
    // 相邻纹元之间取平均，边缘至少有 3 个子格（约 0.375m）的过渡。
    {
        std::vector<uint8_t> smoothVis(vis.size(), 0);
        std::vector<uint8_t> smoothInd(ind.size(), 0);
        for (const glm::ivec2& cc : mFloorCells) {
            for (int sy = 0; sy < kSub; ++sy) {
                for (int sx = 0; sx < kSub; ++sx) {
                    const int tx = cc.x * kSub + sx;
                    const int ty = cc.y * kSub + sy;
                    for (int s = 0; s < kLightSlots; ++s) {
                        const int li = idx[texel(tx, ty, s)];
                        if (li == 255) continue;
                        int sumV = 0, sumI = 0, cnt = 0;
                        for (int dz = -1; dz <= 1; ++dz) {
                            for (int dx = -1; dx <= 1; ++dx) {
                                const int nx = tx + dx, ny = ty + dz;
                                if (nx < 0 || ny < 0 || nx >= n || ny >= n) continue;
                                if (idx[texel(nx, ny, s)] != li) continue;       // 这一层放的是别的灯
                                sumV += vis[texel(nx, ny, s)];
                                sumI += ind[texel(nx, ny, s)];
                                ++cnt;
                            }
                        }
                        smoothVis[texel(tx, ty, s)] = uint8_t((sumV + cnt / 2) / cnt);
                        smoothInd[texel(tx, ty, s)] = uint8_t((sumI + cnt / 2) / cnt);
                    }
                }
            }
        }
        vis.swap(smoothVis);
        ind.swap(smoothInd);
    }

    // ---- 外扩：紧贴可行走区域的实体格子也填上旁边子格的数据 ----
    // 可见性是双线性插值的，如果墙那边的纹元是"空"的，贴墙的一圈就会被拉暗。
    std::vector<uint8_t> done(size_t(cellCount), 0);
    for (const glm::ivec2& cc : mFloorCells) {
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dz == 0) continue;
                const glm::ivec2 e(cc.x + dx, cc.y + dz);
                if (walkable(e.x, e.y) || !inBounds(e.x, e.y)) continue;
                if (done[indexOf(e)]) continue;
                done[indexOf(e)] = 1;
                for (int sy = 0; sy < kSub; ++sy) {
                    for (int sx = 0; sx < kSub; ++sx) {
                        const int tx = e.x * kSub + sx;
                        const int ty = e.y * kSub + sy;
                        // 找到相邻 8 个纹元里第一个有数据的，整组照搬
                        for (int ndz = -1; ndz <= 1; ++ndz) {
                            for (int ndx = -1; ndx <= 1; ++ndx) {
                                const int ntx = tx + ndx;
                                const int nty = ty + ndz;
                                if (ntx < 0 || nty < 0 || ntx >= n || nty >= n) continue;
                                if (idx[texel(ntx, nty, 0)] == 255) continue;
                                for (int s = 0; s < kLightSlots; ++s) {
                                    idx[texel(tx, ty, s)] = idx[texel(ntx, nty, s)];
                                    vis[texel(tx, ty, s)] = vis[texel(ntx, nty, s)];
                                    ind[texel(tx, ty, s)] = ind[texel(ntx, nty, s)];
                                }
                                ndz = 2;      // 跳出两层循环
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
}

// ============================================================================
// 生成
// ============================================================================
void Level::setCell(glm::ivec2 c, int rampDir, float h0, float h1, int region, Mood mood)
{
    Cell& cell = mutableAt(c.x, c.y);
    cell.floor  = 1;
    cell.ramp   = uint8_t(rampDir);
    cell.region = uint8_t(region);
    cell.mood   = uint8_t(mood);
    cell.h0     = h0;
    cell.h1     = h1;
    mFloorCells.push_back(c);
    mOpenMask.clear();       // 布局变了，连通性缓存作废
}

void Level::clearCell(glm::ivec2 c)
{
    mutableAt(c.x, c.y) = Cell();
    mOpenMask.clear();
}

Level::CarveResult Level::carveColumn(glm::ivec2 base, int dir, int width, int rampDir,
                                      float h0, float h1, int region, Mood mood)
{
    const int r = dirRight(dir);
    int empty = 0, same = 0;
    for (int j = 0; j < width; ++j) {
        const glm::ivec2 c = base + dv(r) * j;
        if (!inBounds(c.x, c.y)) return CarveResult::Blocked;
        const Cell& cell = at(c.x, c.y);
        if (cell.floor == 0) {
            ++empty;
        } else if (cell.ramp == 4 && std::fabs(cell.h0 - h0) < kEps && std::fabs(cell.h1 - h0) < kEps) {
            ++same;      // 已有的同高平地：可以接上
        } else {
            return CarveResult::Blocked;
        }
    }
    if (same == width) return CarveResult::Merged;   // 整列都是同高平地：直接并入已有走廊
    if (empty != width) return CarveResult::Blocked; // 与已有走廊部分重叠：放弃，避免半连接
    for (int j = 0; j < width; ++j) {
        setCell(base + dv(r) * j, rampDir, h0, h1, region, mood);
    }
    return CarveResult::Carved;
}

bool Level::columnEmpty(glm::ivec2 base, int dir, int width) const
{
    const int r = dirRight(dir);
    for (int j = 0; j < width; ++j) {
        const glm::ivec2 c = base + dv(r) * j;
        if (!inBounds(c.x, c.y) || at(c.x, c.y).floor != 0) return false;
    }
    return true;
}

bool Level::canCarveBlock(glm::ivec2 base, int dir, int width) const
{
    const int r = dirRight(dir);
    for (int k = 0; k < width; ++k) {
        for (int j = 0; j < width; ++j) {
            const glm::ivec2 c = base + dv(dir) * k + dv(r) * j;
            if (!inBounds(c.x, c.y) || at(c.x, c.y).floor != 0) return false;
        }
    }
    return true;
}

void Level::carveBlock(glm::ivec2 base, int dir, int width, float h, int region, Mood mood)
{
    const int r = dirRight(dir);
    for (int k = 0; k < width; ++k) {
        for (int j = 0; j < width; ++j) {
            setCell(base + dv(dir) * k + dv(r) * j, 4, h, h, region, mood);
        }
    }
}

void Level::addCellLight(glm::vec2 center, float floorH, float slope, int slopeDir, int axisDir,
                         int region, Mood mood)
{
    if (int(mLights.size()) >= kMaxLights) return;
    Light L;
    glm::vec3 g(0.0f);   // 地面高度梯度（每米升降）
    if (slope != 0.0f) {
        g = glm::vec3(float(kDirX[slopeDir]), 0.0f, float(kDirZ[slopeDir])) * slope;
    }
    // 轻微偏移，避免灯正好落在网格线上
    L.center = glm::vec3(center.x + 0.0137f, floorH + kCeil, center.y + 0.0091f);
    L.down   = glm::normalize(glm::vec3(g.x, -1.0f, g.z));           // 坡道上的天花板带倾角
    L.axis   = glm::vec3(float(kDirX[axisDir]), 0.0f, float(kDirZ[axisDir]));
    L.pos    = L.center + L.down * 0.25f;
    L.mood   = uint8_t(mood);
    L.region = uint8_t(region);
    L.base   = moodBaseLevel(mood) * lightVariation(L);
    mLights.push_back(L);
}

void Level::addColumnLight(glm::ivec2 base, int dir, int width, int k, float ha, float hb,
                           int rampDir, int region, Mood mood)
{
    const glm::vec2 center = columnCenter(base, dir, width, k);
    const float floorH = (rampDir == 4) ? ha : 0.5f * (ha + hb);            // 列中心 (t = 0.5)
    const float slope  = (rampDir == 4) ? 0.0f : (hb - ha) / kCell;         // 每米升降
    addCellLight(center, floorH, slope, rampDir, dir, region, mood);
}

void Level::addBlockLight(glm::ivec2 base, int dir, int width, float h, int region, Mood mood)
{
    addCellLight(blockCenter(base, dir, width), h, 0.0f, 4, dir, region, mood);
}

Mood Level::pickMood(Rng& rng, bool forceNormal) const
{
    if (forceNormal) return Mood::Normal;
    const float x = rng.nextFloat();
    if (x < 0.50f) return Mood::Normal;
    if (x < 0.63f) return Mood::Dim;
    if (x < 0.79f) return Mood::Flicker;
    if (x < 0.91f) return Mood::Dead;
    return Mood::Cold;
}

bool Level::pickSite(Rng& rng, int width, glm::ivec2* host, int* dir, glm::ivec2* base) const
{
    if (mFloorCells.empty()) return false;
    for (int tries = 0; tries < 40; ++tries) {
        const glm::ivec2 A = mFloorCells[rng.nextInt(int(mFloorCells.size()))];
        const Cell& ca = at(A.x, A.y);
        if (ca.floor == 0 || ca.ramp != 4) continue;            // 只从平地格子分叉
        if (mAttach[indexOf(A)] >= 2) continue;                 // 同一个格子最多长 2 个分支
        const int u = rng.nextInt(4);
        const int off = rng.nextInt(width);
        const glm::ivec2 b = A + dv(u) - dv(dirRight(u)) * off; // 第 0 列里正对 A 的那一格是 j = off
        if (!columnEmpty(b, u, width)) continue;
        if (!columnEmpty(b + dv(u), u, width)) continue;        // 至少能笔直走出 2 列
        *host = A;
        *dir = u;
        *base = b;
        return true;
    }
    return false;
}

bool Level::buildCorridor(Rng& rng, int regionId, glm::ivec2 firstBase, int dir, int width,
                          float startH, bool isBranch, int hostRegion,
                          int minSegs, int maxSegs, int forceRampAt)
{
    const GenParams P;

    mRegions.push_back(Region());
    Region& R = mRegions.back();
    R.kind       = Region::Corridor;
    R.id         = regionId;
    R.isBranch   = isBranch;
    R.hostRegion = hostRegion;
    R.grime      = rng.range(0.20f, 1.00f);

    glm::ivec2 base = firstBase;
    int d = dir;
    const int w = width;
    float h = startH;

    const int nSeg = minSegs + rng.nextInt(maxSegs - minSegs + 1);
    const size_t floorBefore   = mFloorCells.size();
    const size_t lightsBefore  = mLights.size();
    const size_t segmentsBefore = mSegments.size();
    bool ok = true;

    for (int s = 0; s < nSeg; ++s) {
        // ---- 这一段是平地还是坡道 ----
        bool isRamp = rng.chance(P.rampProb);
        if (s == forceRampAt) isRamp = true;
        if (s == 0 && !isBranch) isRamp = false;                // 主走廊第一段保持平地（出生后的视野）
        if (s == 0 && isBranch && !rng.chance(0.6f)) isRamp = false;
        if (std::fabs(h) > 3.2f) isRamp = rng.chance(0.7f);
        float delta = 0.0f;                                      // 每列的高度变化
        if (isRamp) {
            bool up = (h > 1.5f) ? rng.chance(0.15f) : (h < -1.5f) ? rng.chance(0.85f) : rng.chance(0.5f);
            if (std::fabs(h) > 3.2f) up = (h < 0.0f);            // 太高 / 太低时只往回走
            delta = rng.range(P.slopeMin, P.slopeMax) * kCell * (up ? 1.0f : -1.0f);
        }
        const int rampDir = isRamp ? d : 4;
        const int L = P.minLen + rng.nextInt(P.maxLen - P.minLen + 1);
        const Mood mood = pickMood(rng, s == 0 && !isBranch);

        // ---- 逐列挖 ----
        int carved = 0;
        CarveResult last = CarveResult::Carved;
        for (int k = 0; k < L; ++k) {
            last = carveColumn(base + dv(d) * k, d, w, rampDir,
                               h + float(k) * delta, h + float(k + 1) * delta, regionId, mood);
            if (last != CarveResult::Carved) break;
            ++carved;
        }
        if (s == 0 && carved < 2) { ok = false; break; }        // 第一步就撞墙：这个起点不行
        if (carved == 0) { R.deadEnd = true; break; }

        // ---- 记录这一段 ----
        Segment seg;
        seg.kind   = Segment::Corridor;
        seg.region = regionId;
        seg.mood   = mood;
        seg.ramp   = isRamp;
        seg.delta  = delta;
        seg.dir    = d;
        seg.width  = w;
        seg.base   = base;
        seg.columns = carved;
        R.columns += carved;
        if (isRamp) R.rampColumns += carved; else R.flatColumns += carved;
        ++mMoodCount[int(mood)];
        for (int k = 0; k < carved; k += 2) {
            addColumnLight(base, d, w, k, h + float(k) * delta, h + float(k + 1) * delta, rampDir, regionId, mood);
            if (int(mLights.size()) > int(lightsBefore)) {
                seg.lights.push_back(int(mLights.size()) - 1);
            }
        }
        mSegments.push_back(seg);
        const int segIndex = int(mSegments.size()) - 1;
        if (segIndex < 255) {
            for (int li : mSegments.back().lights) mLights[size_t(li)].seg = uint8_t(segIndex);
        }

        h    = h + float(carved) * delta;
        base = base + dv(d) * carved;                            // 指向下一段的第 0 列

        if (last != CarveResult::Carved) {
            if (last == CarveResult::Merged) R.merged = true;    // 接上了别的走廊，形成环路
            else                             R.deadEnd = true;
            break;
        }
        if (s == nSeg - 1) { R.deadEnd = true; break; }          // 计划内的最后一段：到此为止

        // ---- 段末：转弯（带转角块）或直行 ----
        if (rng.chance(P.turnProb)) {
            const int r = dirRight(d);
            int order[2] = { 0, 1 };
            if (rng.chance(0.5f)) std::swap(order[0], order[1]);
            bool turned = false;
            for (int t = 0; t < 2 && !turned; ++t) {
                if (!canCarveBlock(base, d, w)) break;          // 转角块放不下：两个方向都不用试了
                const bool toRight = (order[t] == 0);
                const int nd = toRight ? r : dirLeft(d);
                // 新一段的第 0 列要紧贴转角块的侧面，并且和转角块在前进方向上完全对齐
                const glm::ivec2 nb = toRight ? (base + dv(r) * w + dv(d) * (w - 1)) : (base - dv(r));
                if (!columnEmpty(nb, nd, w)) continue;
                if (!columnEmpty(nb + dv(nd), nd, w)) continue;  // 转过去之后至少还能走 2 列

                carveBlock(base, d, w, h, regionId, mood);
                addBlockLight(base, d, w, h, regionId, mood);
                if (int(mLights.size()) > int(lightsBefore)) {
                    const int li = int(mLights.size()) - 1;
                    mSegments.back().lights.push_back(li);
                    if (segIndex < 255) mLights[size_t(li)].seg = uint8_t(segIndex);
                }
                mSegments.back().hasBlock  = true;
                mSegments.back().blockBase = base;
                ++R.corners;
                d = nd;
                base = nb;
                turned = true;
            }
            if (!turned) { R.deadEnd = true; break; }
        }
        // 直行：base 已经指向下一列，直接进入下一段
    }

    if (!mSegments.empty() && mSegments.size() > segmentsBefore) {
        R.mood = mSegments[segmentsBefore].mood;
    }

    if (!ok) {
        // 回滚这次挖出来的所有东西
        while (mFloorCells.size() > floorBefore) {
            clearCell(mFloorCells.back());
            mFloorCells.pop_back();
        }
        for (size_t i = segmentsBefore; i < mSegments.size(); ++i) --mMoodCount[int(mSegments[i].mood)];
        mSegments.resize(segmentsBefore);
        mLights.resize(lightsBefore);
        mRegions.pop_back();
        return false;
    }
    return true;
}

bool Level::tryBuildCorridor(Rng& rng, int regionId)
{
    for (int attempt = 0; attempt < 80; ++attempt) {
        const float x = rng.nextFloat();
        const int width = (x < 0.12f) ? 1 : (x < 0.86f) ? 2 : 3;   // 多数 2 格宽，少量 1 格 / 3 格
        glm::ivec2 host, baseCell;
        int dir = 0;
        if (!pickSite(rng, width, &host, &dir, &baseCell)) continue;

        const int nSeg = 2 + rng.nextInt(3);                        // 2..4 段
        const int forceRampAt = rng.chance(0.7f) ? 1 + rng.nextInt(nSeg - 1) : -1;
        const Cell& hc = at(host.x, host.y);
        const size_t segmentsBefore = mSegments.size();
        if (buildCorridor(rng, regionId, baseCell, dir, width, hc.h0, true, int(hc.region),
                          nSeg, nSeg, forceRampAt)) {
            ++mAttach[indexOf(host)];
            // 记住分叉口（记在这条走廊的第一段上），供取景使用
            if (mSegments.size() > segmentsBefore) {
                mSegments[segmentsBefore].host    = host;
                mSegments[segmentsBefore].hostDir = dir;
            }
            return true;
        }
    }
    return false;
}

bool Level::tryBuildRoom(Rng& rng, int regionId)
{
    if (mFloorCells.empty()) return false;
    for (int attempt = 0; attempt < 120; ++attempt) {
        const glm::ivec2 A = mFloorCells[rng.nextInt(int(mFloorCells.size()))];
        const Cell& ca = at(A.x, A.y);
        if (ca.floor == 0 || ca.ramp != 4) continue;
        if (mAttach[indexOf(A)] >= 2) continue;

        const int u = rng.nextInt(4);
        const int r = dirRight(u);
        const int W = 5 + rng.nextInt(5);        // 宽 5..9 格（10..18 米）
        const int D = 4 + rng.nextInt(4);        // 深 4..7 格
        const int off = rng.nextInt(W);          // 入口在宽向上的位置
        const glm::ivec2 origin = A + dv(u) - dv(r) * off;

        bool free = true;
        for (int i = 0; i < D && free; ++i) {
            for (int j = 0; j < W; ++j) {
                const glm::ivec2 c = origin + dv(u) * i + dv(r) * j;
                if (!inBounds(c.x, c.y) || at(c.x, c.y).floor != 0) { free = false; break; }
            }
        }
        if (!free) continue;

        const float h = ca.h0;
        const Mood mood = pickMood(rng, false);

        mRegions.push_back(Region());
        Region& R = mRegions.back();
        R.kind       = Region::Room;
        R.id         = regionId;
        R.isBranch   = true;
        R.hostRegion = int(ca.region);
        R.grime      = rng.range(0.15f, 0.80f);
        R.mood       = mood;

        Segment seg;
        seg.kind   = Segment::Room;
        seg.region = regionId;
        seg.mood   = mood;
        seg.dir    = u;
        seg.width  = W;
        seg.base   = origin;
        seg.columns = D;
        seg.host   = A;
        seg.hostDir = u;

        for (int i = 0; i < D; ++i) {
            for (int j = 0; j < W; ++j) {
                const glm::ivec2 c = origin + dv(u) * i + dv(r) * j;
                // 柱子：每隔 3 格一根，离墙 1 格；入口正前方的那根去掉
                const bool pillar = (i >= 1 && i <= D - 2 && j >= 1 && j <= W - 2)
                                  && ((i - 1) % 3 == 0) && ((j - 1) % 3 == 0)
                                  && !(i == 1 && std::abs(j - off) <= 1);
                if (!pillar) setCell(c, 4, h, h, regionId, mood);
            }
        }
        // 灯：每 2 格一盏，落在格子中心
        for (int i = 1; i < D; i += 2) {
            for (int j = 1; j < W; j += 2) {
                const glm::ivec2 c = origin + dv(u) * i + dv(r) * j;
                if (at(c.x, c.y).floor == 0) continue;
                const glm::vec2 center = cellMin(c.x, c.y) + kCell * 0.5f;
                addCellLight(center, h, 0.0f, 4, u, regionId, mood);
                if (int(mLights.size()) < kMaxLights) seg.lights.push_back(int(mLights.size()) - 1);
            }
        }
        mSegments.push_back(seg);
        const int segIndex = int(mSegments.size()) - 1;
        if (segIndex < 255) {
            for (int li : mSegments.back().lights) mLights[size_t(li)].seg = uint8_t(segIndex);
        }
        ++mMoodCount[int(mood)];
        ++mAttach[indexOf(A)];
        return true;
    }
    return false;
}

void Level::setSegmentMood(int segIndex, Mood mood)
{
    Segment& s = mSegments[size_t(segIndex)];
    if (s.mood == mood) return;
    --mMoodCount[int(s.mood)];
    ++mMoodCount[int(mood)];
    s.mood = mood;
    for (int li : s.lights) {
        Light& L = mLights[size_t(li)];
        L.mood = uint8_t(mood);
        L.base = moodBaseLevel(mood) * lightVariation(L);
    }
    forEachSegmentCell(s, [&](glm::ivec2 c) {
        Cell& cell = mutableAt(c.x, c.y);
        if (cell.floor != 0 && int(cell.region) == s.region) cell.mood = uint8_t(mood);
    });
}

void Level::ensureMoodVariety(Rng& rng)
{
    // 低恐氛围需要：至少各有一段 熄灭 / 故障闪烁 / 昏暗 的区域
    const Mood wanted[3] = { Mood::Dead, Mood::Flicker, Mood::Dim };
    for (Mood m : wanted) {
        if (mMoodCount[int(m)] > 0) continue;
        std::vector<int> cands, longCands;
        for (size_t i = 0; i < mSegments.size(); ++i) {
            const Segment& s = mSegments[i];
            if (s.kind != Segment::Corridor || s.mood != Mood::Normal) continue;
            if (s.region == 1 && i == 0) continue;          // 出生后看到的第一段保持明亮
            cands.push_back(int(i));
            if (s.columns >= 4) longCands.push_back(int(i));
        }
        if (cands.empty()) continue;
        if (!longCands.empty()) cands = longCands;
        setSegmentMood(cands[rng.nextInt(int(cands.size()))], m);
    }
}

void Level::forEachSegmentCell(const Segment& s, const std::function<void(glm::ivec2)>& fn) const
{
    if (s.kind == Segment::Room) {
        const int r = dirRight(s.dir);
        for (int i = 0; i < s.columns; ++i) {
            for (int j = 0; j < s.width; ++j) fn(s.base + dv(s.dir) * i + dv(r) * j);
        }
        return;
    }
    const int r = dirRight(s.dir);
    for (int k = 0; k < s.columns; ++k) {
        for (int j = 0; j < s.width; ++j) fn(s.base + dv(s.dir) * k + dv(r) * j);
    }
    if (s.hasBlock) {
        for (int k = 0; k < s.width; ++k) {
            for (int j = 0; j < s.width; ++j) fn(s.blockBase + dv(s.dir) * k + dv(r) * j);
        }
    }
}

bool Level::generate(uint64_t seed, std::string* err, bool strict)
{
    mSeed = seed;
    mCells.assign(size_t(kGrid) * kGrid, Cell());
    mAttach.assign(size_t(kGrid) * kGrid, 0);
    mRegions.clear();
    mSegments.clear();
    mLights.clear();
    mFloorCells.clear();
    for (int i = 0; i < kMoodCount; ++i) mMoodCount[i] = 0;
    mStats = Stats();
    mBounds = Bounds();
    mExit = Exit();
    mExitLight = -1;

    Rng rng(seed * 0x9E3779B97F4A7C15ULL + 0xD1B54A32D192ED03ULL);

    // ---- 出生点：网格正中央的一小块平地 ----
    mRegions.push_back(Region());
    mRegions.back().kind = Region::Spawn;
    mRegions.back().id   = 0;
    mRegions.back().grime = rng.range(0.10f, 0.40f);

    const int w0 = rng.chance(0.5f) ? 2 : 3;
    mSpawnW = w0;
    mSpawnBlock = glm::ivec2(kGrid / 2 - w0 / 2, kGrid / 2 - w0 / 2);
    carveBlock(mSpawnBlock, PX, w0, 0.0f, 0, Mood::Normal);
    addBlockLight(mSpawnBlock, PX, w0, 0.0f, 0, Mood::Normal);
    ++mMoodCount[int(Mood::Normal)];

    // ---- 主走廊：从出生块一侧出发，第二段强制是坡道 ----
    const int d0 = rng.nextInt(4);
    mSpawnYaw = yawOf(d0);
    // 第 0 列紧贴出生块、并和出生块在宽度方向对齐（注意负方向的右手边是负轴）
    const int r0 = dirRight(d0);
    const int step = (d0 == PX || d0 == PZ) ? w0 : 1;
    glm::ivec2 firstBase = mSpawnBlock + dv(d0) * step;
    if (r0 == NX || r0 == NZ) firstBase -= dv(r0) * (w0 - 1);
    if (!buildCorridor(rng, 1, firstBase, d0, w0, 0.0f, false, 0, 3, 5, 1)) {
        if (err) *err = "main corridor could not be built";
        return false;
    }

    // ---- 其余走廊与房间：随机交错地从已有空间侧面长出来 ----
    const int nRooms = 2 + rng.nextInt(2);      // 2..3 个房间
    const int nBranch = 8 + rng.nextInt(4);     // 8..11 条分支走廊
    std::vector<int> tasks;
    for (int i = 0; i < nRooms; ++i)  tasks.push_back(0);
    for (int i = 0; i < nBranch; ++i) tasks.push_back(1);
    // Fisher-Yates 洗牌（使用项目自己的可复现随机数发生器）
    for (int i = int(tasks.size()) - 1; i > 0; --i) {
        std::swap(tasks[i], tasks[rng.nextInt(i + 1)]);
    }

    int nextRegion = 2;
    for (int t : tasks) {
        if (t == 0) {
            if (tryBuildRoom(rng, nextRegion)) ++nextRegion;
        } else {
            if (tryBuildCorridor(rng, nextRegion)) ++nextRegion;
        }
    }

    ensureMoodVariety(rng);
    placeExit();
    computeStats();
    buildOpenMask();

    if (int(mLights.size()) > kMaxLights) {
        if (err) *err = "too many lights";
        return false;
    }
    return !strict || validate(err);
}

// ============================================================================
// 出口：离出生点"要走步数最多"的格子尽头，墙上挂一块 EXIT 标志
// ============================================================================
void Level::placeExit()
{
    mExit = Exit();
    mExitLight = -1;

    // 从出生点出发在可行走格子上做广度优先搜索，得到每个格子要走多少步
    const int cellCount = kGrid * kGrid;
    std::vector<int> dist(size_t(cellCount), -1);
    std::vector<int> queue;
    const glm::vec2 sp(spawnPos().x, spawnPos().z);
    const glm::ivec2 sc = worldToCell(sp);
    if (!walkable(sc.x, sc.y)) return;
    queue.push_back(indexOf(sc));
    dist[size_t(queue[0])] = 0;
    for (size_t head = 0; head < queue.size(); ++head) {
        const int ci = queue[head];
        const int cx = ci % kGrid, cz = ci / kGrid;
        for (int d = 0; d < 4; ++d) {
            // 这里布局还没定型，连通性缓存也还没建，直接用未缓存的判断
            if (!isOpenSlow(cx, cz, d)) continue;
            const int ni = indexOf(glm::ivec2(cx + kDirX[d], cz + kDirZ[d]));
            if (dist[size_t(ni)] >= 0) continue;
            dist[size_t(ni)] = dist[size_t(ci)] + 1;
            queue.push_back(ni);
        }
    }
    // 步数最多的格子。优先选平地：标志挂在一面竖直的墙上，离地高度处处一致；
    // 并列时取先搜到的，同一个种子的结果始终一致。
    int bestCell = -1, bestDist = -1;
    for (int pass = 0; pass < 2 && bestCell < 0; ++pass) {
        for (int ci : queue) {
            if (pass == 0 && at(ci % kGrid, ci / kGrid).ramp != 4) continue;
            if (dist[size_t(ci)] > bestDist) { bestDist = dist[size_t(ci)]; bestCell = ci; }
        }
    }
    if (bestCell < 0) return;
    const int bx = bestCell % kGrid, bz = bestCell / kGrid;
    const glm::vec2 center = cellMin(bx, bz) + kCell * 0.5f;

    // 选一面墙挂标志：优先选"背对出生点"的那一面，也就是走到尽头正对着的那堵墙
    int   bestDir = -1;
    float bestDot = 1.0e9f;
    for (int d = 0; d < 4; ++d) {
        if (!isWall(bx, bz, d)) continue;
        const glm::vec2 n(-float(kDirX[d]), -float(kDirZ[d]));        // 指向格子内部
        const float dot = n.x * (center.x - sp.x) + n.y * (center.y - sp.y);
        if (dot < bestDot) { bestDot = dot; bestDir = d; }
    }
    if (bestDir < 0) return;

    const glm::vec3 n(-float(kDirX[bestDir]), 0.0f, -float(kDirZ[bestDir]));
    glm::vec2 a, b;
    edgeEndpoints(bx, bz, bestDir, a, b);
    const glm::vec2 mid = 0.5f * (a + b);
    const float floorH = floorAtCell(bx, bz, mid);

    mExit.valid  = true;
    mExit.normal = n;
    mExit.right  = glm::vec3(n.z, 0.0f, -n.x);
    mExit.center = glm::vec3(mid.x, floorH + 2.15f, mid.y) + n * 0.025f;
    mExit.stand  = mid + glm::vec2(n.x, n.z) * 0.8f;

    // 标志自带一盏常亮的绿色小光源（挂在标志前下方一点，把周围的墙照出一圈绿光）
    if (int(mLights.size()) < kMaxLights) {
        Light L;
        L.pos     = mExit.center + n * 0.30f - glm::vec3(0.0f, 0.20f, 0.0f);
        L.center  = mExit.center;
        L.down    = n;
        L.axis    = mExit.right;
        L.base    = 0.22f;
        L.mood    = uint8_t(Mood::Normal);
        L.region  = at(bx, bz).region;
        L.seg     = 255;
        L.special = 1;
        mLights.push_back(L);
        mExitLight = int(mLights.size()) - 1;
    }
}

// ============================================================================
// 统计 / 校验 / 取景
// ============================================================================
void Level::computeStats()
{
    Stats S;
    glm::ivec2 mn(kGrid, kGrid), mx(-1, -1);
    S.minH = 1.0e9f;
    S.maxH = -1.0e9f;
    for (const glm::ivec2& c : mFloorCells) {
        const Cell& cell = at(c.x, c.y);
        ++S.floorCells;
        if (cell.ramp == 4) {
            ++S.flatCells;
        } else {
            ++S.rampCells;
            if (cell.h1 > cell.h0 + kEps) ++S.upRampCells; else ++S.downRampCells;
        }
        S.minH = std::min(S.minH, std::min(cell.h0, cell.h1));
        S.maxH = std::max(S.maxH, std::max(cell.h0, cell.h1));
        mn.x = std::min(mn.x, c.x); mn.y = std::min(mn.y, c.y);
        mx.x = std::max(mx.x, c.x); mx.y = std::max(mx.y, c.y);
    }
    // 柱子：被房间矩形包住、但没有挖通的格子
    for (const Segment& s : mSegments) {
        if (s.kind != Segment::Room) continue;
        forEachSegmentCell(s, [&](glm::ivec2 c) {
            if (inBounds(c.x, c.y) && at(c.x, c.y).floor == 0) ++S.pillarCells;
        });
    }
    for (const Region& R : mRegions) {
        if (R.kind == Region::Corridor && R.columns >= 2) {
            ++S.corridors;
            if (R.isBranch) ++S.branches;
            if (R.deadEnd) ++S.deadEnds;
            if (R.merged) ++S.merges;
        }
        S.corners += R.corners;
        if (R.kind == Region::Room) ++S.rooms;
    }
    S.lights = int(mLights.size());
    for (const Light& L : mLights) {
        if (Mood(L.mood) != Mood::Dead) ++S.litLights;
    }
    mBounds.min = cellMin(mn.x - 1, mn.y - 1);
    mBounds.max = cellMin(mx.x + 2, mx.y + 2);
    mStats = S;
}

bool Level::validate(std::string* err) const
{
    auto fail = [&](const char* msg) {
        if (err) *err = msg;
        return false;
    };
    if (mStats.corridors < 6)    return fail("fewer than 6 corridors");
    if (mStats.branches < 1)     return fail("no branch");
    if (mStats.corners < 2)      return fail("too few corners");
    if (mStats.rampCells < 2)    return fail("no slope");
    if (mStats.flatCells < 10)   return fail("not enough flat ground");
    if (mLights.size() < 2)      return fail("fewer than 2 lights");
    if (!unreachableCells().empty()) return fail("unreachable cells");
    return true;
}

std::vector<glm::ivec2> Level::unreachableCells() const
{
    std::vector<uint8_t> seen(size_t(kGrid) * kGrid, 0);
    std::queue<glm::ivec2> q;
    seen[indexOf(mSpawnBlock)] = 1;
    q.push(mSpawnBlock);
    while (!q.empty()) {
        const glm::ivec2 c = q.front();
        q.pop();
        for (int d = 0; d < 4; ++d) {
            if (!isOpen(c.x, c.y, d)) continue;
            const glm::ivec2 n = c + dv(d);
            if (seen[indexOf(n)]) continue;
            seen[indexOf(n)] = 1;
            q.push(n);
        }
    }
    std::vector<glm::ivec2> out;
    for (const glm::ivec2& c : mFloorCells) {
        if (!seen[indexOf(c)]) out.push_back(c);
    }
    return out;
}

glm::vec3 Level::spawnPos() const
{
    const glm::vec2 mn = cellMin(mSpawnBlock.x, mSpawnBlock.y);
    const glm::vec2 c = mn + kCell * 0.5f * float(mSpawnW);
    return glm::vec3(c.x, kEyeHeight, c.y);
}

void Level::segmentPose(const Segment& s, float frac, bool forward, glm::vec3* eye, float* yaw) const
{
    if (s.kind == Segment::Room) {
        const glm::vec2 raw = cellMin(s.base.x, s.base.y)
                            + glm::vec2(kCell * 0.5f * float(s.width), kCell * 0.5f * float(s.columns));
        const glm::vec2 c = nearestWalkableCenter(*this, raw);
        float h = 0.0f;
        floorHeightAt(c, &h);
        *eye = glm::vec3(c.x, h + kEyeHeight, c.y);
        // 房间里四面都是墙，朝"能看出去最远"的方向取景（16 个方向里挑视线最长的）
        // 房间里四面都是墙：16 个方向 × 沿视线反方向退让站位，联合挑
        // "看得远 + 四周有空隙"的取景，避免半幅画面被柱子/侧墙挡住。
        float bestScore = -1.0f;
        float bestYaw  = yawOf(forward ? s.dir : dirOpp(s.dir));
        glm::vec2 bestEye = c;
        float bestH = h;
        for (int k = 0; k < 16; ++k) {
            const float a = 6.2831853f * float(k) / 16.0f;
            const glm::vec2 view(std::cos(a), std::sin(a));
            const float d = sightDistance(c, view);
            glm::vec2 ec = c;
            float eh = h;
            for (int step = 0; step < 8; ++step) {
                if (distanceToWall(ec) >= 0.55f) break;
                const glm::vec2 back = ec - view * 0.25f;
                float bh = 0.0f;
                if (!floorHeightAt(back, &bh)) break;
                ec = back;
                eh = bh;
            }
            const float score = std::min(d, 14.0f) + std::min(distanceToWall(ec), 1.5f) * 4.0f;
            if (score > bestScore) { bestScore = score; bestYaw = a * 57.295779513f; bestEye = ec; bestH = eh; }
        }
        *yaw = bestYaw;
        *eye = glm::vec3(bestEye.x, bestH + kEyeHeight, bestEye.y);
        return;
    }
    const int last = std::max(1, s.columns) - 1;
    // frac >= 0：按段长的比例取位置；frac < 0：表示"段前面第几列"（-1 = 紧挨着起点的前一列），
    // 用来站在段外朝里看（例如站在亮处看向熄灭的区段）
    int k = (frac < 0.0f) ? int(std::lround(frac)) : int(std::lround(frac * float(last)));
    k = std::max(-3, std::min(last, k));
    glm::vec2 c = columnCenter(s.base, s.dir, s.width, k);
    if (k < 0) c = nearestWalkableCenter(*this, c);
    float h = 0.0f;
    if (!floorHeightAt(c, &h)) h = 0.0f;
    *eye = glm::vec3(c.x, h + kEyeHeight, c.y);
    *yaw = yawOf(forward ? s.dir : dirOpp(s.dir));
}

std::vector<Poi> Level::allPois() const
{
    std::vector<Poi> out;
    {
        Poi p;
        p.kind = Poi::Spawn;
        p.name = "spawn";
        p.pos  = spawnPos();
        p.yaw  = mSpawnYaw;
        out.push_back(p);
    }
    for (size_t i = 0; i < mSegments.size(); ++i) {
        const Segment& s = mSegments[i];
        auto add = [&](int kind, const char* name, float frac, bool fwd, float pitch) {
            Poi p;
            p.kind  = kind;
            p.name  = name;
            p.pitch = pitch;
            segmentPose(s, frac, fwd, &p.pos, &p.yaw);
            out.push_back(p);
        };
        if (s.kind == Segment::Room) {
            add(Poi::Room, "room", 0.5f, true, 0.0f);
            continue;
        }
        const bool firstOfMain = (i == 0);
        if (firstOfMain) add(Poi::Corridor, "corridor", 0.0f, true, 0.0f);
        if (!firstOfMain) {
            if (s.ramp) {
                if (s.delta > 0.0f) add(Poi::RampUp, "ramp_up", -1.0f, true, 2.0f);
                else                add(Poi::RampDown, "ramp_down", -1.0f, true, -4.0f);
            }
            // 氛围区段都站在它前面一格朝里看：画面里既有亮处也有暗处，看得出对比
            switch (s.mood) {
                case Mood::Flicker: add(Poi::FlickerZone, "flicker", -1.0f, true, 2.0f); break;
                case Mood::Dead:    add(Poi::DeadZone, "dead", -1.0f, true, 0.0f); break;
                case Mood::Dim:     add(Poi::DimZone, "dim", -1.0f, true, 1.0f); break;
                case Mood::Cold:    add(Poi::ColdZone, "cold", -1.0f, true, 0.0f); break;
                default: break;
            }
        }
        // 转角：站在转角块中心，朝转弯后的方向看
        if (s.hasBlock && i + 1 < mSegments.size() && mSegments[i + 1].region == s.region) {
            glm::vec2 c = blockCenter(s.blockBase, s.dir, s.width);
            c = nearestWalkableCenter(*this, c);
            float h = 0.0f;
            floorHeightAt(c, &h);
            Poi p;
            p.kind = Poi::Corner;
            p.name = "corner";
            p.pos  = glm::vec3(c.x, h + kEyeHeight, c.y);
            p.yaw  = yawOf(mSegments[i + 1].dir);
            out.push_back(p);
        }
        // 死路：走到尽头回头看
        if (s.region >= 0 && s.region < int(mRegions.size())) {
            const Region& R = mRegions[size_t(s.region)];
            const bool lastOfRegion = (i + 1 >= mSegments.size()) || (mSegments[i + 1].region != s.region);
            if (R.kind == Region::Corridor && R.deadEnd && lastOfRegion && !firstOfMain) {
                add(Poi::DeadEnd, "dead_end", 1.0f, false, 0.0f);
            }
        }
        // 分叉口：站在主走廊里、分叉口前面一点，斜着看向侧面长出来的走廊
        const bool firstOfRegion = (i == 0) || (mSegments[i - 1].region != s.region);
        if (firstOfRegion && s.kind == Segment::Corridor && s.region >= 2 && s.host.x >= 0 && s.hostDir < 4) {
            const int hsi = findSegmentOfCell(s.host, -1);
            if (hsi >= 0) {
                const Segment& hs = mSegments[size_t(hsi)];
            const glm::vec2 hc = cellMin(s.host.x, s.host.y) + kCell * 0.5f;
            glm::vec2 c = hc - glm::vec2(float(kDirX[hs.dir]), float(kDirZ[hs.dir])) * (kCell * 1.5f);
                float h = 0.0f;
                if (!floorHeightAt(c, &h)) { c = hc; floorHeightAt(c, &h); }
                // 取景修正：走廊另一侧的墙可能紧贴镜头，往分叉口方向挪
                // 直到留出 0.7m 空间，避免镜头几乎贴着墙面。
                for (int step = 0; step < 6 && distanceToWall(c) < 0.7f; ++step) {
                    glm::vec2 fwd = hc - c;
                    const float len = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y);
                    if (len < 1.0e-4f) break;
                    const glm::vec2 nc = c + fwd / len * 0.25f;
                    float nh = 0.0f;
                    if (!floorHeightAt(nc, &nh)) break;
                    c = nc;
                    h = nh;
                }
                Poi p;
                p.kind = Poi::Branch;
                p.name = "branch";
                p.pos  = glm::vec3(c.x, h + kEyeHeight, c.y);
                // 直接瞄准分叉口里面 3m 处保证开口在画面中央
                // 瞄准分叉口的"门口"（沿分叉方向 1m 处）保证开口在画面中央；
                // 3m 深处转弯后可能是墙，瞄太深反而会对着墙。门口被挡住时
                // 回退到原来的走廊方向偏 52 度启发式。
                const glm::vec2 mouth = hc + glm::vec2(float(kDirX[s.hostDir]), float(kDirZ[s.hostDir])) * 1.0f;
                const glm::vec2 toM = mouth - c;
                const bool mouthVisible = toM.x * toM.x + toM.y * toM.y > 1.0e-6f && lineOfSight(c, mouth);
                if (mouthVisible) {
                    p.yaw = std::atan2(toM.y, toM.x) * 57.295779513f;
                } else {
                    const bool onRight = (s.hostDir == dirRight(hs.dir));
                    p.yaw = yawOf(hs.dir) + (onRight ? 52.0f : -52.0f);
                }
                out.push_back(p);
            }
        }
    }
    // 出口：站在标志正前方，正对着看。先试着站远一点（2.6 米）把周围也拍进去，
    // 位置不在地面上或被墙挡住就往前挪。
    if (mExit.valid) {
        const glm::vec2 signXZ(mExit.center.x, mExit.center.z);
        const glm::vec2 outDir(mExit.normal.x, mExit.normal.z);
        // 视线终点取标志前方 10cm 处（标志本身贴在墙面上，瞄准墙面会被判成"被墙挡住"）
        const glm::vec2 aim = signXZ + outDir * 0.10f;
        glm::vec2 c = mExit.stand;
        float h = 0.0f;
        for (float back : { 2.6f, 2.0f, 1.4f, 0.9f }) {
            const glm::vec2 trial = signXZ + outDir * back;
            float th = 0.0f;
            if (floorHeightAt(trial, &th) && distanceToWall(trial) > 0.35f && lineOfSight(trial, aim)) {
                c = trial;
                h = th;
                break;
            }
        }
        floorHeightAt(c, &h);
        Poi p;
        p.kind  = Poi::Exit;
        p.name  = "exit";
        p.pos   = glm::vec3(c.x, h + kEyeHeight, c.y);
        p.yaw   = std::atan2(-mExit.normal.z, -mExit.normal.x) * 57.295779513f;
        p.pitch = 8.0f;
        out.push_back(p);
    }
    return out;
}

int Level::findSegmentOfCell(glm::ivec2 c, int regionHint) const
{
    for (size_t i = 0; i < mSegments.size(); ++i) {
        const Segment& s = mSegments[i];
        if (s.kind != Segment::Corridor) continue;
        if (regionHint >= 0 && s.region != regionHint) continue;
        int hit = 0;
        forEachSegmentCell(s, [&](glm::ivec2 cc) { if (cc == c) hit = 1; });
        if (hit) return int(i);
    }
    return -1;
}

bool Level::findPoi(int kind, Rng* pick, Poi* out) const
{
    std::vector<Poi> all = allPois();
    std::vector<const Poi*> cands;
    for (const Poi& p : all) {
        if (p.kind == kind) cands.push_back(&p);
    }
    if (cands.empty()) return false;
    *out = *cands[pick ? pick->nextInt(int(cands.size())) : 0];
    return true;
}

std::string Level::describe() const
{
    const Stats& S = mStats;
    std::ostringstream o;
    o << "seed=" << mSeed
      << " | corridors=" << S.corridors << " (branches=" << S.branches << ", dead ends=" << S.deadEnds
      << ", loops=" << S.merges << ", corners=" << S.corners << ")"
      << " | rooms=" << S.rooms << " (pillars=" << S.pillarCells << ")"
      << " | cells=" << S.floorCells << " flat=" << S.flatCells << " ramp(up/down)=" << S.upRampCells << "/" << S.downRampCells
      << " | height " << S.minH << ".." << S.maxH
      << " | lights=" << S.lights << " lit=" << S.litLights
      << " | moods normal/dim/flicker/dead/cold="
      << mMoodCount[0] << "/" << mMoodCount[1] << "/" << mMoodCount[2] << "/" << mMoodCount[3] << "/" << mMoodCount[4];
    return o.str();
}

} // namespace lvl
