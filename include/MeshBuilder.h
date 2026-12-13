#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "Level.h"

// ============================================================================
// 场景网格构建：把关卡里的格子数据变成顶点缓冲。
//
// 所有几何都由代码生成：地面、天花板、墙、柱子、荧光灯具、缺失的吊顶板……
// 每个格子细分成 0.5m 的小面片，并在顶点上烘焙"墙脚遮蔽"（AO），
// 让墙角、柱脚有柔和的接触阴影。
// ============================================================================
namespace mesh {

// 材质编号（与 ProcTextures 的贴图层、着色器里的分支一一对应）
enum MaterialId : int {
    MatWallpaper  = 0,   // 墙纸（墙面、柱子）
    MatCarpet     = 1,   // 地毯（地面）
    MatCeiling    = 2,   // 矿棉板吊顶
    MatLightPanel = 3,   // 荧光灯灯板（自发光）
    MatFixture    = 4,   // 灯具边框（白色喷塑金属）
    MatVoid       = 5,   // 吊顶缺失后露出的黑暗空腔；也用作出口灯箱的外壳
    MatExitSign   = 6,   // 出口指示灯的发光面（绿色 EXIT，自发光）
};

// 顶点格式：12 个 float
struct Vertex
{
    glm::vec3 pos;      // 位置
    glm::vec3 normal;   // 法线
    glm::vec2 uv;       // 贴图坐标
    float     mat;      // 材质编号
    float     ao;       // 烘焙的环境光遮蔽 0..1
    float     floorY;   // 该点所在处的地面高度（踢脚线、墙脚污渍用）
    float     extra;    // 灯板：灯光编号；其它：污渍程度 0..1
};

struct Mesh
{
    std::vector<Vertex>     vertices;
    std::vector<uint32_t>   indices;

    // 灯光光晕用的四边形，按三角形列表展开（每个四边形 6 个顶点）。
    // xy = 角点 [-1,1]，z = 灯光编号，w = 类型（0 天花板亮斑，1 朝向相机的光晕）
    std::vector<glm::vec4>  haloQuads;

    // 统计信息
    int quads      = 0;   // 小面片数
    int fixtures   = 0;   // 灯具数
    int looseTiles = 0;   // 缺失/悬垂的吊顶板数
    int exitSigns  = 0;   // 出口指示灯数（每层一块）
};

// 根据关卡生成网格。seed 用于确定"缺失吊顶板"等装饰细节的位置（可复现）。
Mesh buildMesh(const lvl::Level& level, uint64_t seed);

} // namespace mesh
