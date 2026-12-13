#pragma once

#include <memory>
#include <string>
#include <vector>

#include <glad/glad.h>
#include <glm/glm.hpp>

#include "Level.h"
#include "Shader.h"

// ----------------------------------------------------------------------------
// 右上角的俯视小地图
//
// 地图固定"北在上"，显示整个关卡的可行走区域：
//   * 地面格子：高度越高越亮，坡道是一段渐变，能看出往哪边上下坡；
//   * 墙线：可行走区域的轮廓；
//   * 灯：黄色小圆点，熄灭的是暗灰色；
//   * 玩家：一个随朝向旋转的箭头 + 半透明的视野扇形。
// 所有用到的顶点数据都由代码按关卡布局生成。
// ----------------------------------------------------------------------------
class Minimap
{
public:
    // 一组顶点缓冲（声明为公开，是为了让实现文件里的辅助函数能够填写）
    struct Buffers
    {
        unsigned int vao = 0;
        unsigned int vbo = 0;
        unsigned int ibo = 0;
    };

    Minimap() = default;
    ~Minimap();
    Minimap(const Minimap&) = delete;
    Minimap& operator=(const Minimap&) = delete;

    bool init(const lvl::Level& level, std::string* err);
    void shutdown();

    // 标记玩家已经看过的格子（带视线判断，墙后面的不算）。返回是否有新格子被标记。
    bool reveal(const lvl::Level& level, glm::vec2 playerXZ);

    // 已经探索过的可行走格子数（标题栏用它显示探索进度）
    int exploredCells() const { return mExploredCount; }

    // 把地图画在当前帧缓冲的右上角。
    // lightColors : 每盏灯在地图上的颜色（RGBA）
    // exploredOnly: true 时只显示走过的区域（未探索部分压暗）
    void draw(int viewportW, int viewportH, const glm::vec2& playerXZ, float yawDeg,
              const std::vector<glm::vec4>& lightColors, bool exploredOnly);

private:
    std::unique_ptr<Shader> mShader;
    Buffers mCells, mWalls, mLights, mPlayer, mPanel;

    int mCellIndexCount = 0;
    int mWallIndexCount = 0;
    int mLightCount = 0;
    int mConeCount = 0;     // 视野扇形的顶点数（TRIANGLE_FAN）
    int mArrowCount = 0;    // 箭头的顶点数（TRIANGLES）

    glm::vec2 mMapCenter{ 0.0f, 0.0f };   // 地图中心对应的世界 XZ
    float mExtentX = 1.0f;
    float mExtentZ = 1.0f;
    bool mCellsDirty = false;

    std::vector<uint8_t> mExplored;       // 每个格子是否已经探索过
    int mExploredCount = 0;               // 已探索的可行走格子数
    std::vector<float>   mCellVertices;   // 地面格子的顶点数据（aPos + aColor，各 vec4），alpha 通道 = 探索状态
    std::vector<int>     mCellOfVertex;   // 地面格子每个顶点属于哪个格子
    std::vector<float>   mWallVertices;   // 墙线的顶点数据，颜色的 g 通道 = 所属格子的探索状态
    std::vector<int>     mWallOwner;      // 每条墙线属于哪个格子
    std::vector<int>     mLightCell;      // 每盏灯所在的格子
};
