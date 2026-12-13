#include "Minimap.h"
#include "GlUtil.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

using lvl::kCell;
using lvl::kGrid;

// 小地图的顶点：位置（含义随模式而定）+ 颜色
struct MapVertex
{
    glm::vec4 pos;
    glm::vec4 col;
};

} // namespace

Minimap::~Minimap()
{
    shutdown();
}

void Minimap::shutdown()
{
    const auto del = [](Buffers& b) {
        if (b.ibo) glDeleteBuffers(1, &b.ibo);
        if (b.vbo) glDeleteBuffers(1, &b.vbo);
        if (b.vao) glDeleteVertexArrays(1, &b.vao);
        b = Buffers();
    };
    del(mCells);
    del(mWalls);
    del(mLights);
    del(mPlayer);
    del(mPanel);
    mShader.reset();
}

namespace {

// 创建一组 VAO / VBO /（可选）IBO。顶点格式：aPos(vec4) + aColor(vec4)
void createBuffers(const std::vector<MapVertex>& verts, const std::vector<uint32_t>& idx,
                   Minimap::Buffers& buf, GLenum usage)
{
    glGenVertexArrays(1, &buf.vao);
    glBindVertexArray(buf.vao);
    glGenBuffers(1, &buf.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, buf.vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(MapVertex)), verts.data(), usage);
    const GLsizei stride = GLsizei(sizeof(MapVertex));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, stride, nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(sizeof(glm::vec4)));
    buf.ibo = 0;
    if (!idx.empty()) {
        glGenBuffers(1, &buf.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buf.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint32_t)), idx.data(), GL_STATIC_DRAW);
    }
    glBindVertexArray(0);
}

} // namespace

bool Minimap::init(const lvl::Level& level, std::string* err)
{
    shutdown();
    mShader = glutil::loadShader("shaders/minimap.vert", "shaders/minimap.frag", err);
    if (!mShader) return false;

    const lvl::Bounds& b = level.bounds();
    mMapCenter = 0.5f * (b.min + b.max);
    mExtentX = std::max(1.0f, b.max.x - b.min.x);
    mExtentZ = std::max(1.0f, b.max.y - b.min.y);
    const float minH = level.stats().minH;
    const float maxH = level.stats().maxH;
    const float hSpan = std::max(1.0e-3f, maxH - minH);
    mExplored.assign(size_t(kGrid) * kGrid, 0);
    mExploredCount = 0;

    // ---------------- 地面格子：四个角各自按该处的地面高度着色 ----------------
    {
        std::vector<MapVertex> verts;
        std::vector<uint32_t> idx;
        mCellOfVertex.clear();
        for (const glm::ivec2& cc : level.floorCells()) {
            const lvl::Cell& cell = level.at(cc.x, cc.y);
            const glm::vec2 mn = level.cellMin(cc.x, cc.y);
            const glm::vec2 mx = mn + kCell;
            const glm::vec2 corner[4] = { { mn.x, mn.y }, { mx.x, mn.y }, { mx.x, mx.y }, { mn.x, mx.y } };
            const uint32_t base = uint32_t(verts.size());
            for (int k = 0; k < 4; ++k) {
                const float h = level.cellFloorHeight(cell, corner[k].x - mn.x, corner[k].y - mn.y);
                const float shade = 0.15f + 0.85f * std::min(1.0f, std::max(0.0f, (h - minH) / hSpan));
                MapVertex v;
                v.pos = glm::vec4(corner[k].x, corner[k].y, shade, (cell.ramp == 4) ? 0.0f : 1.0f);
                v.col = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);     // alpha = 探索状态
                verts.push_back(v);
                mCellOfVertex.push_back(cc.y * kGrid + cc.x);
            }
            idx.push_back(base + 0); idx.push_back(base + 1); idx.push_back(base + 2);
            idx.push_back(base + 0); idx.push_back(base + 2); idx.push_back(base + 3);
        }
        mCellVertices.resize(verts.size() * 8);
        std::memcpy(mCellVertices.data(), verts.data(), verts.size() * sizeof(MapVertex));
        createBuffers(verts, idx, mCells, GL_DYNAMIC_DRAW);
        mCellIndexCount = int(idx.size());
    }

    // ---------------- 墙线：可行走区域的轮廓 ----------------
    {
        std::vector<MapVertex> verts;
        std::vector<uint32_t> idx;
        mWallOwner.clear();
        for (const glm::ivec2& cc : level.floorCells()) {
            for (int d = 0; d < 4; ++d) {
                if (!level.isWall(cc.x, cc.y, d)) continue;
                // 一条墙只画一次：-x / -z 方向的墙如果对面也是地面，就由对面格子的 +x / +z 记录负责
                if (d == lvl::NX && level.walkable(cc.x - 1, cc.y)) continue;
                if (d == lvl::NZ && level.walkable(cc.x, cc.y - 1)) continue;
                const glm::vec2 mn = level.cellMin(cc.x, cc.y);
                const glm::vec2 mx = mn + kCell;
                glm::vec2 a, bb;
                switch (d) {
                    case lvl::PX: a = glm::vec2(mx.x, mn.y); bb = glm::vec2(mx.x, mx.y); break;
                    case lvl::NX: a = glm::vec2(mn.x, mn.y); bb = glm::vec2(mn.x, mx.y); break;
                    case lvl::PZ: a = glm::vec2(mn.x, mx.y); bb = glm::vec2(mx.x, mx.y); break;
                    default:      a = glm::vec2(mn.x, mn.y); bb = glm::vec2(mx.x, mn.y); break;
                }
                const int owner = cc.y * kGrid + cc.x;
                const uint32_t base = uint32_t(verts.size());
                for (int k = 0; k < 4; ++k) {
                    MapVertex v;
                    v.pos = glm::vec4(a.x, a.y, bb.x, bb.y);
                    v.col = glm::vec4(float(k), 0.0f, 0.0f, 1.0f);   // r = 角点编号，g = 所属格子是否已探索
                    verts.push_back(v);
                    mWallOwner.push_back(owner);
                }
                idx.push_back(base + 0); idx.push_back(base + 1); idx.push_back(base + 2);
                idx.push_back(base + 0); idx.push_back(base + 2); idx.push_back(base + 3);
            }
        }
        mWallVertices.resize(verts.size() * 8);
        std::memcpy(mWallVertices.data(), verts.data(), verts.size() * sizeof(MapVertex));
        createBuffers(verts, idx, mWalls, GL_DYNAMIC_DRAW);
        mWallIndexCount = int(idx.size());
    }

    // ---------------- 灯：每盏一个点 ----------------
    {
        std::vector<MapVertex> verts;
        mLightCell.clear();
        for (const lvl::Light& L : level.lights()) {
            const glm::ivec2 c = level.worldToCell(glm::vec2(L.pos.x, L.pos.z));
            MapVertex v;
            v.pos = glm::vec4(L.pos.x, L.pos.z, 0.0f, 0.0f);
            v.col = glm::vec4(1.0f, 0.88f, 0.40f, 1.0f);
            verts.push_back(v);
            mLightCell.push_back(c.y * kGrid + c.x);
        }
        createBuffers(verts, {}, mLights, GL_DYNAMIC_DRAW);
        mLightCount = int(verts.size());
    }

    // ---------------- 玩家：视野扇形 + 箭头 ----------------
    {
        std::vector<MapVertex> verts;
        const int segs = 14;
        const float halfAngle = 0.55f;     // 半视角约 31.5 度
        const float radius = 30.0f;        // 像素
        MapVertex c;
        c.pos = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f);
        c.col = glm::vec4(1.0f, 0.93f, 0.60f, 0.17f);
        verts.push_back(c);
        for (int k = 0; k <= segs; ++k) {
            const float a = -halfAngle + 2.0f * halfAngle * float(k) / float(segs);
            MapVertex v;
            v.pos = glm::vec4(std::sin(a) * radius, std::cos(a) * radius, 0.0f, 0.0f);
            v.col = glm::vec4(1.0f, 0.93f, 0.60f, 0.03f);
            verts.push_back(v);
        }
        mConeCount = segs + 2;

        const glm::vec2 arrow[4] = { { 0.0f, 11.0f }, { -7.0f, -8.0f }, { 0.0f, -3.5f }, { 7.0f, -8.0f } };
        const int order[6] = { 0, 1, 2, 0, 2, 3 };
        for (int k = 0; k < 6; ++k) {
            MapVertex v;
            v.pos = glm::vec4(arrow[order[k]].x, arrow[order[k]].y, 0.0f, 0.0f);
            v.col = glm::vec4(0.97f, 0.99f, 1.0f, 1.0f);
            verts.push_back(v);
        }
        mArrowCount = 6;
        createBuffers(verts, {}, mPlayer, GL_STATIC_DRAW);
    }

    // ---------------- 面板背景：一个四边形 ----------------
    {
        std::vector<MapVertex> verts;
        const glm::vec2 corner[6] = {
            { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f },
        };
        for (int k = 0; k < 6; ++k) {
            MapVertex v;
            v.pos = glm::vec4(corner[k].x, corner[k].y, 0.0f, 0.0f);
            v.col = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
            verts.push_back(v);
        }
        createBuffers(verts, {}, mPanel, GL_STATIC_DRAW);
    }

    mCellsDirty = true;
    return glutil::ok("Minimap::init", err);
}

bool Minimap::reveal(const lvl::Level& level, glm::vec2 p)
{
    if (mExplored.empty()) return false;
    bool changed = false;
    const glm::ivec2 c = level.worldToCell(p);
    const int radius = 7;    // 7 格 = 14 米
    for (int dz = -radius; dz <= radius; ++dz) {
        for (int dx = -radius; dx <= radius; ++dx) {
            if (dx * dx + dz * dz > radius * radius) continue;
            const glm::ivec2 cc(c.x + dx, c.y + dz);
            if (!level.walkable(cc.x, cc.y)) continue;
            const int id = cc.y * kGrid + cc.x;
            if (mExplored[id]) continue;
            // 必须从玩家所在位置能看到这个格子的中心，墙后面的不算
            const glm::vec2 center = level.cellMin(cc.x, cc.y) + kCell * 0.5f;
            if (!level.lineOfSight(p, center)) continue;
            mExplored[id] = 1;
            ++mExploredCount;
            changed = true;
        }
    }
    if (changed) mCellsDirty = true;
    return changed;
}

void Minimap::draw(int viewportW, int viewportH, const glm::vec2& playerXZ, float yawDeg,
                   const std::vector<glm::vec4>& lightColors, bool exploredOnly)
{
    if (!mShader || viewportW <= 0 || viewportH <= 0) return;

    // 探索状态有变化：更新地面格子和墙线里的探索标记
    if (mCellsDirty) {
        mCellsDirty = false;
        for (size_t i = 0; i < mCellOfVertex.size(); ++i) {
            mCellVertices[i * 8 + 7] = mExplored[size_t(mCellOfVertex[i])] ? 1.0f : 0.0f;
        }
        for (size_t i = 0; i < mWallOwner.size(); ++i) {
            mWallVertices[i * 8 + 5] = mExplored[size_t(mWallOwner[i])] ? 1.0f : 0.0f;
        }
        glBindBuffer(GL_ARRAY_BUFFER, mCells.vbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(mCellVertices.size() * sizeof(float)), mCellVertices.data());
        glBindBuffer(GL_ARRAY_BUFFER, mWalls.vbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(mWallVertices.size() * sizeof(float)), mWallVertices.data());
    }

    // 面板放在右上角
    const float margin = 18.0f;
    const float size = std::min(360.0f, std::max(200.0f, float(viewportH) * 0.34f));
    const glm::vec2 half(size * 0.5f, size * 0.5f);
    const glm::vec2 center(float(viewportW) - margin - half.x, float(viewportH) - margin - half.y);
    const float pad = 12.0f;
    const float ppm = std::min((size - 2.0f * pad) / mExtentX, (size - 2.0f * pad) / mExtentZ);

    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);

    mShader->use();
    mShader->setInt("uMode", 0);
    mShader->setVec2("uViewport", glm::vec2(float(viewportW), float(viewportH)));
    mShader->setVec2("uPanelCenter", center);
    mShader->setVec2("uPanelHalf", half);
    mShader->setFloat("uRadius", 12.0f);
    mShader->setVec2("uMapCenter", mMapCenter);
    mShader->setFloat("uPixelsPerMeter", ppm);
    mShader->setVec2("uPlayerXZ", playerXZ);
    // 玩家朝向在地图上的方向（地图 y 轴向上 = 世界的 -z）
    const float yaw = glm::radians(yawDeg);
    mShader->setVec2("uForward", glm::vec2(std::cos(yaw), -std::sin(yaw)));
    mShader->setFloat("uExploredOnly", exploredOnly ? 1.0f : 0.0f);

    // 1) 底板
    mShader->setInt("uMode", 4);
    glBindVertexArray(mPanel.vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    // 2) 地面
    mShader->setInt("uMode", 0);
    glBindVertexArray(mCells.vao);
    glDrawElements(GL_TRIANGLES, mCellIndexCount, GL_UNSIGNED_INT, nullptr);

    // 3) 墙线
    mShader->setInt("uMode", 1);
    glBindVertexArray(mWalls.vao);
    glDrawElements(GL_TRIANGLES, mWallIndexCount, GL_UNSIGNED_INT, nullptr);

    // 4) 灯
    if (mLightCount > 0 && lightColors.size() >= size_t(mLightCount)) {
        std::vector<glm::vec4> cols;
        cols.resize(size_t(mLightCount));
        for (int i = 0; i < mLightCount; ++i) {
            glm::vec4 c = lightColors[size_t(i)];
            if (exploredOnly && !mExplored[size_t(mLightCell[size_t(i)])]) c.a = 0.0f;
            cols[size_t(i)] = c;
        }
        glBindBuffer(GL_ARRAY_BUFFER, mLights.vbo);
        glBufferSubData(GL_ARRAY_BUFFER, sizeof(glm::vec4), GLsizeiptr(cols.size() * sizeof(glm::vec4)), cols.data());
        mShader->setInt("uMode", 2);
        glBindVertexArray(mLights.vao);
        glDrawArrays(GL_POINTS, 0, mLightCount);
    }

    // 5) 玩家：视野扇形，然后箭头
    mShader->setInt("uMode", 3);
    glBindVertexArray(mPlayer.vao);
    glDrawArrays(GL_TRIANGLE_FAN, 0, mConeCount);
    glDrawArrays(GL_TRIANGLES, mConeCount, mArrowCount);

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}
