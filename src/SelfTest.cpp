#include "SelfTest.h"
#include "Level.h"
#include "Rng.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <sstream>

using namespace lvl;

namespace {

struct Checker
{
    long checks = 0;
    long failed = 0;
    std::vector<std::string> errors;   // 最多保留若干条，避免刷屏

    bool check(bool cond, const std::string& what)
    {
        ++checks;
        if (cond) return true;
        ++failed;
        if (errors.size() < 40) errors.push_back(what);
        return false;
    }
};

// 一个玩家碰撞圆（圆心 p、半径 r）是否处于合法状态：在可行走格内、不嵌进任何墙、地面高度有效
bool pointValid(const Level& L, glm::vec2 p, float r)
{
    const glm::ivec2 c = L.worldToCell(p);
    if (!L.walkable(c.x, c.y)) return false;
    if (L.distanceToWall(p) < r - 1.0e-3f) return false;
    float h = 0.0f;
    return L.floorHeightAt(p, &h) && std::isfinite(h);
}

// 把 p 当作位于格子 (cx, cz) 内时，该格地面函数在 p 处的高度
float heightIn(const Level& L, int cx, int cz, glm::vec2 p)
{
    const glm::vec2 mn = L.cellMin(cx, cz);
    glm::vec2 l = p - mn;
    l.x = std::min(kCell, std::max(0.0f, l.x));
    l.y = std::min(kCell, std::max(0.0f, l.y));
    return L.cellFloorHeight(L.at(cx, cz), l.x, l.y);
}

// 独立再做一次广度优先搜索，返回从 start 可达的格子数
int bfsReachable(const Level& L, glm::ivec2 start)
{
    std::vector<uint8_t> seen(size_t(kGrid) * kGrid, 0);
    std::queue<glm::ivec2> q;
    seen[start.y * kGrid + start.x] = 1;
    q.push(start);
    int reached = 0;
    while (!q.empty()) {
        const glm::ivec2 c = q.front();
        q.pop();
        ++reached;
        for (int d = 0; d < 4; ++d) {
            if (!L.isOpen(c.x, c.y, d)) continue;
            const glm::ivec2 n = c + dv(d);
            if (seen[n.y * kGrid + n.x]) continue;
            seen[n.y * kGrid + n.x] = 1;
            q.push(n);
        }
    }
    return reached;
}

} // namespace

int runLevelSelfTest(int seeds, uint64_t seedBase, std::string* report)
{
    std::ostringstream out;
    Checker ck;

    // 汇总统计，便于观察随机布局的分布
    int minCorr = 999, maxCorr = 0, minBranch = 999, minCorner = 999, minLights = 999, maxLights = 0;
    int minUp = 999, minDown = 999, minRooms = 999, minDead = 999, minFlick = 999, minDim = 999;
    int minDeadEnds = 999, minPillars = 999;
    long totalCells = 0;
    int genFailures = 0;

    const float kRadius = 0.30f;      // 与 Player 使用相同的碰撞半径

    for (int s = 0; s < seeds; ++s) {
        const uint64_t seed = seedBase + uint64_t(s);
        Level L;
        std::string err;
        if (!L.generate(seed, &err)) {
            ++genFailures;
            ck.check(false, "seed " + std::to_string(seed) + ": generate failed: " + err);
            continue;
        }
        const Stats& S = L.stats();
        const std::string tag = "seed " + std::to_string(seed) + ": ";

        // ---------- 1. 布局硬性约束 ----------
        ck.check(S.corridors >= 6, tag + "corridors(" + std::to_string(S.corridors) + ") < 6");
        ck.check(S.branches >= 1, tag + "no branch");
        ck.check(S.corners >= 2, tag + "corners(" + std::to_string(S.corners) + ") < 2");
        ck.check(S.rampCells >= 2, tag + "no slope");
        ck.check(S.upRampCells >= 1 && S.downRampCells >= 1, tag + "needs both an up and a down slope");
        ck.check(S.flatCells >= 10, tag + "not enough flat ground");
        ck.check(S.rooms >= 1, tag + "no room");
        ck.check(S.lights >= 2, tag + "fewer than 2 lights");
        ck.check(S.litLights >= 2, tag + "fewer than 2 lit lights");
        ck.check(L.moodCount(Mood::Dead) >= 1 && L.moodCount(Mood::Flicker) >= 1 && L.moodCount(Mood::Dim) >= 1,
                 tag + "missing horror mood zone");

        minCorr = std::min(minCorr, S.corridors);   maxCorr = std::max(maxCorr, S.corridors);
        minBranch = std::min(minBranch, S.branches);
        minCorner = std::min(minCorner, S.corners);
        minLights = std::min(minLights, S.lights); maxLights = std::max(maxLights, S.lights);
        minUp = std::min(minUp, S.upRampCells);     minDown = std::min(minDown, S.downRampCells);
        minRooms = std::min(minRooms, S.rooms);
        minDead = std::min(minDead, L.moodCount(Mood::Dead));
        minFlick = std::min(minFlick, L.moodCount(Mood::Flicker));
        minDim = std::min(minDim, L.moodCount(Mood::Dim));
        minDeadEnds = std::min(minDeadEnds, S.deadEnds);
        minPillars = std::min(minPillars, S.pillarCells);
        totalCells += S.floorCells;

        // ---------- 2. 空间连通：所有可行走格子都能从出生点走到 ----------
        {
            const glm::ivec2 sp = L.worldToCell(glm::vec2(L.spawnPos().x, L.spawnPos().z));
            ck.check(L.walkable(sp.x, sp.y), tag + "spawn cell is not walkable");
            const int reached = bfsReachable(L, sp);
            ck.check(reached == S.floorCells,
                     tag + "unreachable cells: reached " + std::to_string(reached) + " of " + std::to_string(S.floorCells));
        }

        // ---------- 3. 地面 / 天花板 / 墙的几何自洽 ----------
        for (const glm::ivec2& cc : L.floorCells()) {
            const Cell& cell = L.at(cc.x, cc.y);
            ck.check(std::isfinite(cell.h0) && std::isfinite(cell.h1), tag + "non-finite floor height");
            for (int d = 0; d < 4; ++d) {
                const glm::ivec2 n = cc + dv(d);
                const bool neighbourWalkable = L.walkable(n.x, n.y);
                if (!L.isOpen(cc.x, cc.y, d)) {
                    // 不连通的一侧必须是墙（isWall 为真），渲染时会在这生成一堵落地到顶的墙
                    ck.check(L.isWall(cc.x, cc.y, d), tag + "closed side is not a wall");
                    continue;
                }
                // 连通：公共边上取 9 个采样点，两侧地面高度必须一致（否则会出现台阶缝或悬空）
                ck.check(neighbourWalkable, tag + "open edge leads into solid");
                const glm::vec2 mn = L.cellMin(cc.x, cc.y);
                const glm::vec2 mx = mn + kCell;
                for (int k = 0; k <= 8; ++k) {
                    const float t = float(k) / 8.0f;
                    glm::vec2 p;
                    if (d == PX)      p = glm::vec2(mx.x, mn.y + kCell * t);
                    else if (d == NX) p = glm::vec2(mn.x, mn.y + kCell * t);
                    else if (d == PZ) p = glm::vec2(mn.x + kCell * t, mx.y);
                    else              p = glm::vec2(mn.x + kCell * t, mn.y);
                    const float ha = heightIn(L, cc.x, cc.y, p);
                    const float hb = heightIn(L, n.x, n.y, p);
                    ck.check(std::fabs(ha - hb) < 1.0e-3f, tag + "floor discontinuity across an open edge");
                }
            }
        }
        // 出生点：站在高度 0 的平地上，离墙足够远
        {
            const glm::vec2 sp(L.spawnPos().x, L.spawnPos().z);
            float h = 0.0f;
            ck.check(L.floorHeightAt(sp, &h), tag + "spawn not on floor");
            ck.check(std::fabs(h) < 1.0e-3f, tag + "spawn not at height 0");
            ck.check(L.distanceToWall(sp) > 0.5f, tag + "spawn too close to a wall");
        }

        // ---------- 4. 碰撞：从每个格子中心朝 16 个方向持续把玩家往外推 ----------
        for (const glm::ivec2& cc : L.floorCells()) {
            const glm::vec2 mn = L.cellMin(cc.x, cc.y);
            const glm::vec2 center = mn + kCell * 0.5f;
            ck.check(pointValid(L, center, kRadius), tag + "cell center is not a valid standing position");
            for (int a = 0; a < 16; ++a) {
                const float ang = float(a) * 0.3926990817f;   // 22.5 度
                const glm::vec2 dir(std::cos(ang), std::sin(ang));
                glm::vec2 p = center;
                for (int step = 0; step < 80; ++step) {      // 共推进 4 米
                    p += dir * 0.05f;
                    L.resolveCircle(p, kRadius);
                    if (!ck.check(pointValid(L, p, kRadius), tag + "player pushed through a wall")) break;
                }
            }
        }

        // ---------- 5. 随机游走：模拟长时间乱走 ----------
        {
            Rng rng(seed ^ 0xA5A5A5A5A5A5A5A5ULL);
            glm::vec2 p(L.spawnPos().x, L.spawnPos().z);
            float lastH = 0.0f;
            L.floorHeightAt(p, &lastH);
            for (int step = 0; step < 4000; ++step) {
                const float ang = rng.range(0.0f, 6.2831853f);
                const float len = rng.range(0.0f, 0.50f);        // 单帧位移可以很大（卡顿时）
                // 与游戏完全相同的移动入口：内部分小步做碰撞解算，不会穿墙
                L.moveCircle(p, glm::vec2(std::cos(ang), std::sin(ang)) * len, kRadius);
                if (!ck.check(pointValid(L, p, kRadius),
                              tag + "random walker left the walkable area at step " + std::to_string(step)
                              + " p=(" + std::to_string(p.x) + "," + std::to_string(p.y) + ")"
                              + " distToWall=" + std::to_string(L.distanceToWall(p)))) break;
                float h = 0.0f;
                L.floorHeightAt(p, &h);
                // 单步高度变化不能超过沿最陡坡道走 0.5m 的升幅（说明不会瞬移到别的楼层）
                if (!ck.check(std::fabs(h - lastH) < 0.50f * 0.20f + 0.02f,
                              tag + "floor height jumps while walking: " + std::to_string(lastH) + " -> "
                              + std::to_string(h) + " at step " + std::to_string(step))) break;
                lastH = h;
            }
        }

        // ---------- 6. 每一段都能沿中线走通，坡道高度连续且与解析值一致 ----------
        for (size_t si = 0; si < L.segments().size(); ++si) {
            const Segment& seg = L.segments()[si];
            if (seg.kind != Segment::Corridor) continue;
            const float startH = L.at(seg.base.x, seg.base.y).h0;
            const glm::vec2 org = L.columnCenter(seg.base, seg.dir, seg.width, 0);   // 第 0 列的中心
            const glm::vec2 along = glm::vec2(float(kDirX[seg.dir]), float(kDirZ[seg.dir]));
            const float totalLen = kCell * float(seg.columns);
            const std::string stag = tag + "segment " + std::to_string(si) + " (region " + std::to_string(seg.region)
                                   + ", dir " + std::to_string(seg.dir) + ", width " + std::to_string(seg.width) + ")";
            // 顺带检查：这段的所有格子都确实存在且属于本区域
            for (int k = 0; k < seg.columns; ++k) {
                for (int j = 0; j < seg.width; ++j) {
                    const glm::ivec2 c = seg.base + dv(seg.dir) * k + dv(dirRight(seg.dir)) * j;
                    ck.check(L.walkable(c.x, c.y) && int(L.at(c.x, c.y).region) == seg.region,
                             stag + ": segment cell is missing or belongs to another region");
                }
            }
            float prevH = 0.0f;
            bool first = true;
            // 起点是第 0 列的中心：离段的起点和终点各有 1 米，两端各留 0.4 米余量
            const float maxDist = totalLen - 1.0f - 0.4f;
            for (float dist = -0.6f; dist < maxDist; dist += 0.05f) {
                const glm::vec2 p = org + along * dist;
                if (!ck.check(pointValid(L, p, kRadius),
                              stag + ": centre line blocked at dist " + std::to_string(dist)
                              + " p=(" + std::to_string(p.x) + "," + std::to_string(p.y) + ")"
                              + " distToWall=" + std::to_string(L.distanceToWall(p)))) break;
                float h = 0.0f;
                L.floorHeightAt(p, &h);
                // 起点是第 0 列的中心，即距坡道起点半格
                const float expect = startH + seg.delta * ((dist + kCell * 0.5f) / kCell);
                if (!ck.check(std::fabs(h - expect) < 1.0e-3f,
                              stag + ": ramp height " + std::to_string(h) + " differs from expected "
                              + std::to_string(expect) + " at dist " + std::to_string(dist))) break;
                if (!first && std::fabs(h - prevH) > std::fabs(seg.delta) * (0.05f / kCell) + 1.0e-4f) {
                    ck.check(false, tag + "ramp height not continuous");
                    break;
                }
                prevH = h;
                first = false;
            }
        }

        // ---------- 7. 光照网格 ----------
        {
            std::vector<uint8_t> idx, vis, ind;
            L.buildLightGrid(idx, vis, ind);
            const int n = kGrid * kSub;
            ck.check(idx.size() == size_t(n) * size_t(n) * kLightSlots, tag + "light grid size mismatch");
            ck.check(vis.size() == idx.size() && ind.size() == idx.size(), tag + "light grid size mismatch");
            ck.check(int(L.lights().size()) < 255, tag + "too many lights for 8-bit indices");
            long covered = 0;
            for (const glm::ivec2& cc : L.floorCells()) {
                for (int sy = 0; sy < kSub; ++sy) {
                    for (int sx = 0; sx < kSub; ++sx) {
                        const int tx = cc.x * kSub + sx;
                        const int ty = cc.y * kSub + sy;
                        int valid = 0;
                        for (int sl = 0; sl < kLightSlots; ++sl) {
                            const size_t o = (size_t(sl) * size_t(n) + size_t(ty)) * size_t(n) + size_t(tx);
                            ck.check(idx[o] == 255 || idx[o] < L.lights().size(), tag + "light index out of range");
                            ck.check(ind[o] <= 46, tag + "indirect light out of range");      // 最大 0.18 * 255
                            if (idx[o] != 255) ++valid;
                            else ck.check(vis[o] == 0 && ind[o] == 0, tag + "empty slot carries light");
                        }
                        if (valid > 0) ++covered;
                    }
                }
            }
            ck.check(covered == long(S.floorCells) * kSub * kSub, tag + "some floor area has no light information");
            // 至少有一部分子格是被墙挡住的（说明确实做了遮挡判断，而不是全部可见）
            size_t hidden = 0;
            for (size_t i = 0; i < idx.size(); ++i) {
                if (idx[i] != 255 && vis[i] == 0) ++hidden;
            }
            ck.check(hidden > 0, tag + "light grid has no occluded samples");
        }

        // ---------- 8. 出口标志（补充内容） ----------
        ck.check(L.hasExit(), tag + "no exit sign");
        if (L.hasExit()) {
            const glm::vec2 stand = L.exitStand();
            float h = 0.0f;
            ck.check(L.floorHeightAt(stand, &h), tag + "exit stand position is not on the floor");
            ck.check(L.distanceToWall(stand) > 0.30f, tag + "exit stand position is too close to a wall");
            ck.check(L.exitLight() >= 0 && size_t(L.exitLight()) < L.lights().size(), tag + "exit light index invalid");
            // 标志正前方的位置从出生点走得过去
            bool unreachable = false;
            for (const glm::ivec2& u : L.unreachableCells()) {
                if (u == L.worldToCell(stand)) unreachable = true;
            }
            ck.check(!unreachable, tag + "exit cannot be reached from the spawn point");
            // 标志中心在它那面墙的前方 0~5cm、离该处地面 2.15m
            const glm::vec3 c = L.exitCenter();
            const glm::vec3 n = L.exitNormal();
            float hw = 0.0f;
            L.floorHeightAt(glm::vec2(c.x - n.x * 0.02f, c.z - n.z * 0.02f), &hw);
            ck.check(std::fabs(c.y - hw - 2.15f) < 0.05f, tag + "exit sign height is wrong");
            ck.check(L.distanceToWall(glm::vec2(c.x, c.z)) < 0.05f, tag + "exit sign is not on a wall");
        }

        // ---------- 9. 视线判断：与一个独立的"小步采样"实现对照 ----------
        // 光照网格和小地图的探索都依赖 lineOfSight，它用的是网格 DDA。这里用完全不同的办法
        // （沿线段每 1 厘米走一步，格子一变就检查那条边通不通）算一遍标准答案。
        {
            Rng rng(seed ^ 0x13579BDF2468ACEULL);
            const auto walkablePoint = [&]() {
                for (int tries = 0; tries < 10000; ++tries) {
                    const glm::ivec2 c = L.floorCells()[size_t(rng.nextInt(int(L.floorCells().size())))];
                    const glm::vec2 p = L.cellMin(c.x, c.y)
                                      + glm::vec2(rng.range(0.08f, kCell - 0.08f), rng.range(0.08f, kCell - 0.08f));
                    return p;
                }
                return glm::vec2(0.0f);
            };
            // 返回 1 = 通，0 = 被挡住，2 = 判断不了（线段正好擦着一个格子角过去，采样法分不出先后）
            const auto reference = [&](glm::vec2 a, glm::vec2 b) -> int {
                glm::ivec2 c = L.worldToCell(a);
                if (!L.walkable(c.x, c.y)) return 0;
                const glm::vec2 d = b - a;
                const int steps = std::max(1, int(glm::length(d) / 0.002f) + 1);
                for (int i = 1; i <= steps; ++i) {
                    const glm::ivec2 nc = L.worldToCell(a + d * (float(i) / float(steps)));
                    if (nc == c) continue;
                    if (nc.x != c.x && nc.y != c.y) return 2;         // 一步同时跨过两个方向：正好踩在格角附近
                    const int dir = (nc.x != c.x) ? (nc.x > c.x ? lvl::PX : lvl::NX) : (nc.y > c.y ? lvl::PZ : lvl::NZ);
                    if (!L.isOpen(c.x, c.y, dir)) return 0;
                    c = nc;
                }
                return 1;
            };
            // 灯的位置都在可行走区域里，可以作为视线终点
            for (int i = 0; i < 300 && !L.lights().empty(); ++i) {
                const glm::vec2 a = walkablePoint();
                const glm::vec3 lp = L.lights()[size_t(rng.nextInt(int(L.lights().size())))].pos;
                const glm::vec2 b(lp.x, lp.z);
                const bool fast = L.lineOfSight(a, b);
                const int slow = reference(a, b);
                if (slow == 2) continue;                           // 擦着格子角：采样法没有发言权
                ck.check(fast == (slow == 1), tag + "lineOfSight (" + std::to_string(a.x) + "," + std::to_string(a.y) + ")->("
                                      + std::to_string(b.x) + "," + std::to_string(b.y) + ") says "
                                      + (fast ? "visible" : "blocked") + " but the reference says "
                                      + (slow == 1 ? "visible" : "blocked"));
            }
            // 同一个格子里的两个点：中间不可能有墙
            for (int i = 0; i < 100; ++i) {
                const glm::ivec2 c = L.floorCells()[size_t(rng.nextInt(int(L.floorCells().size())))];
                const glm::vec2 mn = L.cellMin(c.x, c.y);
                const glm::vec2 a = mn + glm::vec2(rng.range(0.08f, kCell - 0.08f), rng.range(0.08f, kCell - 0.08f));
                const glm::vec2 b = mn + glm::vec2(rng.range(0.08f, kCell - 0.08f), rng.range(0.08f, kCell - 0.08f));
                ck.check(L.lineOfSight(a, b), tag + "lineOfSight inside one cell should always be clear");
            }
        }
    }

    const int ok = std::max(1, seeds - genFailures);
    out << "==================== level self-test ====================\n";
    out << "seeds tested      : " << seeds << " (base seed " << seedBase << ")\n";
    out << "generate failures : " << genFailures << "\n";
    out << "corridors         : " << minCorr << " .. " << maxCorr << "   (requirement: >= 6)\n";
    out << "branches  (min)   : " << minBranch << "\n";
    out << "corners   (min)   : " << minCorner << "\n";
    out << "dead ends (min)   : " << minDeadEnds << "\n";
    out << "rooms     (min)   : " << minRooms << "   pillars (min): " << minPillars << "\n";
    out << "up/down ramp cells (min): " << minUp << " / " << minDown << "\n";
    out << "lights           : " << minLights << " .. " << maxLights << "\n";
    out << "dead/flicker/dim zones (min): " << minDead << " / " << minFlick << " / " << minDim << "\n";
    out << "avg floor cells  : " << (totalCells / ok) << "\n";
    out << "checks           : " << ck.checks << "\n";
    out << "failed           : " << ck.failed << "\n";
    for (const std::string& e : ck.errors) out << "  FAIL: " << e << "\n";
    out << "==========================================================\n";
    out << ((ck.failed == 0 && genFailures == 0) ? "RESULT: ALL PASSED" : "RESULT: FAILED");
    if (report) *report = out.str();
    return (ck.failed == 0 && genFailures == 0) ? 0 : (ck.failed > 0 ? int(std::min<long>(ck.failed, 1000000)) : 1);
}

std::string levelAsciiMap(const Level& L)
{
    // 只打印可行走区域的包围盒
    int mnX = kGrid, mnZ = kGrid, mxX = -1, mxZ = -1;
    for (const glm::ivec2& c : L.floorCells()) {
        mnX = std::min(mnX, c.x); mnZ = std::min(mnZ, c.y);
        mxX = std::max(mxX, c.x); mxZ = std::max(mxZ, c.y);
    }
    if (mxX < 0) return "(empty level)\n";
    std::ostringstream o;
    const int x0 = std::max(0, mnX - 1), x1 = std::min(kGrid - 1, mxX + 1);
    const int z0 = std::max(0, mnZ - 1), z1 = std::min(kGrid - 1, mxZ + 1);
    for (int z = z0; z <= z1; ++z) {
        for (int x = x0; x <= x1; ++x) {
            if (!L.walkable(x, z)) {
                // 四面都是可行走格的实体 = 柱子
                const bool pillar = L.walkable(x - 1, z) && L.walkable(x + 1, z)
                                  && L.walkable(x, z - 1) && L.walkable(x, z + 1);
                o << (pillar ? 'O' : '#');
                continue;
            }
            const Cell& c = L.at(x, z);
            if (c.region == 0) { o << 'S'; continue; }
            char ch = '.';
            if (c.ramp == PX) ch = (c.h1 > c.h0) ? '>' : '<';
            else if (c.ramp == NX) ch = (c.h1 > c.h0) ? '<' : '>';
            else if (c.ramp == PZ) ch = (c.h1 > c.h0) ? 'v' : '^';
            else if (c.ramp == NZ) ch = (c.h1 > c.h0) ? '^' : 'v';
            o << ch;
        }
        o << '\n';
    }
    return o.str();
}
