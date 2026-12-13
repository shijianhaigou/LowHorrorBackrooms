#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

class Rng;

// ============================================================================
// 关卡（后室布局）数据结构与过程化生成器
//
// 思路：
//   * 场景建立在一个 XZ 平面的方格网上（每格 kCell x kCell 米，单层）。
//   * 每个格子要么是"实体"（未挖通，相当于墙/柱子），要么是"可行走的地面"。
//   * 可行走格子带有一个地面高度函数：平地（h0 == h1）或坡道（沿某个方向
//     从 h0 线性变化到 h1）。天花板 = 地面 + 层高，因此坡道上天花板也跟着倾斜。
//   * 两个相邻可行走格子只有在"公共边两端地面高度都一致"时才算连通（无墙），
//     否则中间自动隔出一堵墙。这样墙、坡道、高差都不会留下能钻过去的缝。
//   * 布局由"走廊 = 若干直段 + 转角块"组成；分支走廊 / 带柱子的房间从已有
//     走廊的侧面长出来，所以整个空间天然连通、天然带分支。
// ============================================================================
namespace lvl {

// ---- 常量 ----------------------------------------------------------------
constexpr int   kGrid       = 128;   // 网格边长（格）
constexpr float kCell       = 2.0f;  // 每格边长（米）
constexpr float kCeil       = 3.0f;  // 层高：地面到天花板（米）
constexpr float kHalf       = kGrid * kCell * 0.5f;   // 世界坐标半宽（米）
constexpr float kEyeHeight  = 1.62f;                  // 相机离地高度（米）
constexpr int   kSub        = 16;    // 光照网格细分：每格 kSub x kSub 个子格（每子格 0.125 米）
constexpr int   kLightSlots = 8;     // 每个子格最多记录的灯数
constexpr float kLightRange = 14.0f; // 单盏灯的有效照明半径（米）
constexpr int   kMaxLights  = 250;   // 灯光编号用 8 位存储，255 保留为"空"

// 方向：0:+x 1:-x 2:+z 3:-z
enum Dir : int { PX = 0, NX = 1, PZ = 2, NZ = 3 };
constexpr int kDirX[4] = { 1, -1, 0,  0 };
constexpr int kDirZ[4] = { 0,  0, 1, -1 };

// 俯视图里（+x 向右、+z 向下）前进方向的右手边
inline int dirRight(int d) { return (d == PX) ? PZ : (d == NX) ? NZ : (d == PZ) ? NX : PX; }
inline int dirLeft(int d)  { return (d == PX) ? NZ : (d == NX) ? PZ : (d == PZ) ? PX : NX; }
inline int dirOpp(int d)   { return d ^ 1; }
inline glm::ivec2 dv(int d) { return glm::ivec2(kDirX[d], kDirZ[d]); }

// 灯光氛围分区
enum class Mood : uint8_t {
    Normal  = 0,   // 正常照明
    Dim     = 1,   // 昏暗（电压不足般）
    Flicker = 2,   // 故障闪烁
    Dead    = 3,   // 整段灯管熄灭
    Cold    = 4    // 冷白光（惨白）
};
constexpr int kMoodCount = 5;
const char* moodName(Mood m);

// ---- 数据 ----------------------------------------------------------------
struct Cell
{
    uint8_t  floor  = 0;    // 0 = 实体，1 = 可行走地面
    uint8_t  ramp   = 4;    // 4 = 平地，0..3 = 坡道前进方向
    uint8_t  region = 255;  // 所属区域编号（见 Region）
    uint8_t  mood   = 0;    // 灯光氛围（Mood）
    float    h0     = 0.0f; // 坡道起点高度（平地时 h0 == h1）
    float    h1     = 0.0f; // 坡道终点高度
};

// 一盏荧光灯：一块贴着天花板的灯板 + 灯板下方的一个点光源
struct Light
{
    glm::vec3 pos{ 0.0f };             // 点光源位置（灯板下方约 0.25m）
    glm::vec3 center{ 0.0f };          // 灯板中心（位于天花板表面）
    glm::vec3 down{ 0.0f, -1.0f, 0.0f };  // 天花板朝下的法线（坡道上带倾角）
    glm::vec3 axis{ 1.0f, 0.0f, 0.0f };   // 灯板长边方向（水平）
    float     base   = 1.0f;           // 基础亮度
    uint8_t   mood   = 0;              // Mood
    uint8_t   region = 255;
    uint8_t   seg    = 255;            // 所属直段在 segments 中的编号（>=255 表示无）
    uint8_t   special = 0;             // 0 = 荧光灯，1 = 出口指示灯（常亮的绿色小光源，没有灯具）
};

struct Region
{
    enum Kind : uint8_t { Spawn, Corridor, Room } kind = Corridor;
    int   id          = 0;
    Mood  mood        = Mood::Normal;  // 区域的主氛围
    float grime       = 0.5f;          // 污渍/潮气程度 0..1
    bool  isBranch    = false;         // 是否为从别处分出来的分支
    int   hostRegion  = -1;            // 分支所依附的区域
    int   corners     = 0;             // 转角数
    int   rampColumns = 0;             // 坡道格数
    int   flatColumns = 0;             // 平地格数
    int   columns     = 0;             // 总格数
    bool  deadEnd     = false;         // 是否以死路结束
    bool  merged      = false;         // 是否并入了已有走廊（形成环路）
};

// 一段笔直的走廊（或一个房间的记录），用于统计、巡游取景与氛围分区
struct Segment
{
    enum Kind : uint8_t { Corridor, Room } kind = Corridor;
    int       region   = -1;
    Mood      mood     = Mood::Normal;
    bool      ramp     = false;      // 是否坡道
    float     delta    = 0.0f;       // 坡道每格高度变化（>0 上坡，<0 下坡）
    int       dir      = PX;         // 前进方向
    int       width    = 2;          // 宽度（格）
    glm::ivec2 base{ 0, 0 };         // 第 0 列的基准格（宽度方向 j=0 的那一格）
    int       columns  = 0;          // 列数（不含转角块）
    bool      hasBlock = false;      // 段末是否有转角块
    glm::ivec2 blockBase{ 0, 0 };
    // 分支/房间：从哪个格子（host）、朝哪个方向（hostDir）长出来的
    glm::ivec2 host{ -1, -1 };
    int       hostDir = 4;
    std::vector<int> lights;
};

struct Stats
{
    int corridors = 0;     // 走廊数（不含出生块）
    int rooms     = 0;     // 房间数
    int branches  = 0;     // 分支数
    int corners   = 0;     // 转角数
    int deadEnds  = 0;     // 死路数
    int merges    = 0;     // 并入已有走廊形成环路的次数
    int floorCells   = 0;
    int flatCells    = 0;
    int rampCells    = 0;
    int upRampCells  = 0;
    int downRampCells = 0;
    int pillarCells  = 0;
    int lights    = 0;
    int litLights = 0;
    float minH = 0.0f;
    float maxH = 0.0f;
};

struct Bounds
{
    glm::vec2 min{ 0.0f, 0.0f };   // 世界坐标（含外扩 1 格）
    glm::vec2 max{ 0.0f, 0.0f };
};

// 巡游/截图用的取景点
struct Poi
{
    enum Kind : int {
        Spawn = 0, Corridor, Room, RampUp, RampDown, Corner,
        FlickerZone, DeadZone, DimZone, ColdZone, DeadEnd, Branch, Exit, kCount
    };
    int       kind = Spawn;
    std::string name;
    glm::vec3 pos{ 0.0f };   // 眼睛位置
    float     yaw = 0.0f;    // 度，与 Camera.h 的约定一致
    float     pitch = 0.0f;  // 度
};

// 兴趣点类型名称
const char* poiKindName(int kind);

// ============================================================================
class Level
{
public:
    // 生成一个布局。绝大多数种子一次成功；返回 false 时 err 里是原因。
    // strict=false 时跳过最终校验（调试用），布局可能不满足硬性约束。
    bool generate(uint64_t seed, std::string* err = nullptr, bool strict = true);

    // 调试：从出生点走不到的可行走格子
    std::vector<glm::ivec2> unreachableCells() const;

    // ---- 基本查询 --------------------------------------------------------
    bool        inBounds(int cx, int cz) const { return cx >= 0 && cz >= 0 && cx < kGrid && cz < kGrid; }
    const Cell& at(int cx, int cz) const { return mCells[size_t(cz) * kGrid + cx]; }
    bool        walkable(int cx, int cz) const { return inBounds(cx, cz) && at(cx, cz).floor != 0; }
    uint64_t    seed() const { return mSeed; }

    // 该格 dir 一侧是否与邻居连通（无墙）
    inline bool isOpen(int cx, int cz, int dir) const {
    if (!walkable(cx, cz)) return false;
    if (mOpenMask.empty()) return isOpenSlow(cx, cz, dir);
    return ((mOpenMask[size_t(cz) * kGrid + cx] >> (2 * dir)) & 1) != 0;
}
    // 该格 dir 一侧是否是墙（自身可行走且不连通）
    bool isWall(int cx, int cz, int dir) const { return walkable(cx, cz) && !isOpen(cx, cz, dir); }

    // 格子内的地面高度；lx/lz 为格内局部坐标 [0, kCell]
    float cellFloorHeight(const Cell& c, float lx, float lz) const;
    // 世界坐标处的地面高度（所在格不可行走时返回 false）
    bool floorHeightAt(glm::vec2 worldXZ, float* outHeight) const;
    // 天花板高度（= 地面 + 层高）
    bool ceilHeightAt(glm::vec2 worldXZ, float* outHeight) const;

    // 世界坐标 <-> 格坐标
    glm::vec2  cellMin(int cx, int cz) const;
    glm::ivec2 worldToCell(glm::vec2 p) const;

    // 一列格子（从 base 沿宽度方向 width 格）在第 k 步处的几何中心（世界坐标）。
    // 不依赖方向的正负，负方向走廊同样正确。
    glm::vec2 columnCenter(glm::ivec2 base, int dir, int width, int k) const;
    // 一块 width x width 的方块（从 base 沿 dir 和右手方向展开）的中心
    glm::vec2 blockCenter(glm::ivec2 base, int dir, int width) const;

    // 把一个半径为 radius 的圆（玩家碰撞体）推出所有墙体。原地修改 p。
    void resolveCircle(glm::vec2& p, float radius) const;
    // 让碰撞圆从 p 出发移动 delta（世界 XZ），全程不穿墙。内部自动细分成小步，
    // 每一步都做碰撞解算，因此单帧位移较大时也不会隧穿。原地修改 p。
    void moveCircle(glm::vec2& p, glm::vec2 delta, float radius) const;
    // 圆心到最近墙面的水平距离（用于自检）
    float distanceToWall(glm::vec2 p) const;

    // 从 a 到 b（世界 XZ）是否无墙遮挡（2D 网格步进）
    bool lineOfSight(glm::vec2 a, glm::vec2 b) const;
    // 从 p 出发沿 dirXZ 方向，到第一堵墙为止能看多远（米）；p 不可行走时返回 0
    float sightDistance(glm::vec2 p, glm::vec2 dirXZ) const;

    // 预计算的光照网格：每个子格记录最多 kLightSlots 盏灯的编号、可见性与间接光强度。
    // idx: R8（灯光编号，255 = 空），vis: R8（0..255，对灯板附近的 5 个采样点做视线判断后取平均，
    // 所以阴影边缘有半影），ind: R8（隔墙 / 拐角处由墙面漫反射"漏"过来的光，按格子 BFS 得到）。
    // 三张图都是 kLightSlots 层的 2D 数组纹理，每层 (kGrid*kSub)^2。
    // 每盏灯的槽位是稳定的（首选槽位 = 编号 mod 槽数，按重要程度顺延）：相邻子格只要灯的集合
    // 相同，同一盏灯就落在同一层里，着色器对可见性做双线性插值时不会把不同的灯混在一起。
    void buildLightGrid(std::vector<uint8_t>& idx, std::vector<uint8_t>& vis, std::vector<uint8_t>& ind) const;

    // 墙体对某点的"遮蔽量"（0..~1），用于烘焙顶点环境光遮蔽。
    // 可通过 ignore* 排除一面墙自身（ignoreCx < 0 表示不排除）。
    float wallOcclusion(glm::vec2 p, int ignoreCx, int ignoreCz, int ignoreDir) const;

    // ---- 数据 ------------------------------------------------------------
    const std::vector<Cell>&         cells()      const { return mCells; }
    const std::vector<Light>&        lights()     const { return mLights; }
    const std::vector<Region>&       regions()    const { return mRegions; }
    const std::vector<Segment>&      segments()   const { return mSegments; }
    const std::vector<glm::ivec2>&   floorCells() const { return mFloorCells; }
    const Stats&                     stats()      const { return mStats; }
    const Bounds&                    bounds()     const { return mBounds; }
    int                              moodCount(Mood m) const { return mMoodCount[int(m)]; }

    glm::vec3 spawnPos() const;   // 眼睛位置
    float     spawnYaw() const { return mSpawnYaw; }

    // ---- 出口：离出生点最远（要走的步数最多）的格子尽头，墙上挂一块 EXIT 标志 ----
    bool        hasExit() const    { return mExit.valid; }
    glm::vec3   exitCenter() const { return mExit.center; }   // 标志中心（贴在墙面上）
    glm::vec3   exitNormal() const { return mExit.normal; }   // 墙面法线，指向房间
    glm::vec3   exitRight() const  { return mExit.right; }    // 沿墙的水平方向（正对着看时的右手边）
    glm::vec2   exitStand() const  { return mExit.stand; }    // 标志正前方约 0.8m 的地面位置（世界 XZ）
    int         exitLight() const  { return mExitLight; }     // 标志自带的光源编号（-1 = 没有生成）

    // 在某段走廊上取一个站位：frac ∈ [0,1] 沿前进方向；forward=true 朝前看
    void segmentPose(const Segment& s, float frac, bool forward, glm::vec3* eye, float* yaw) const;

    // 找一个指定类型的取景点（pick 为空时取第一个）
    bool findPoi(int kind, Rng* pick, Poi* out) const;
    // 列出所有取景点
    std::vector<Poi> allPois() const;

    // 用于控制台/文档的统计摘要
    std::string describe() const;

private:
    enum class CarveResult : uint8_t { Carved, Merged, Blocked };

    Cell&       mutableAt(int cx, int cz) { return mCells[size_t(cz) * kGrid + cx]; }
    static int  indexOf(glm::ivec2 c) { return c.y * kGrid + c.x; }

    void setCell(glm::ivec2 c, int rampDir, float h0, float h1, int region, Mood mood);
    void clearCell(glm::ivec2 c);

    // isOpen 的缓存：每个格子四条边是否连通，打包成一个字节。布局定型后生成一次，
    // 之后视线判断（光照网格、小地图探索）只需要查表。
    bool isOpenSlow(int cx, int cz, int dir) const;
    void buildOpenMask();
    std::vector<uint8_t> mOpenMask;

    // 公共边两端的世界坐标
    void edgeEndpoints(int cx, int cz, int dir, glm::vec2& pa, glm::vec2& pb) const;
    float floorAtCell(int cx, int cz, glm::vec2 worldXZ) const;

    CarveResult carveColumn(glm::ivec2 base, int dir, int width, int rampDir,
                            float h0, float h1, int region, Mood mood);
    bool columnEmpty(glm::ivec2 base, int dir, int width) const;
    bool canCarveBlock(glm::ivec2 base, int dir, int width) const;
    void carveBlock(glm::ivec2 base, int dir, int width, float h, int region, Mood mood);

    void addColumnLight(glm::ivec2 base, int dir, int width, int k, float ha, float hb,
                        int rampDir, int region, Mood mood);
    void addBlockLight(glm::ivec2 base, int dir, int width, float h, int region, Mood mood);
    void addCellLight(glm::vec2 center, float floorH, float slope, int slopeDir, int axisDir,
                      int region, Mood mood);

    bool buildCorridor(Rng& rng, int regionId, glm::ivec2 firstBase, int dir, int width,
                       float startH, bool isBranch, int hostRegion,
                       int minSegs, int maxSegs, int forceRampAt);
    bool tryBuildCorridor(Rng& rng, int regionId);
    bool tryBuildRoom(Rng& rng, int regionId);
    bool pickSite(Rng& rng, int width, glm::ivec2* host, int* dir, glm::ivec2* base) const;
    Mood pickMood(Rng& rng, bool forceNormal) const;
    void setSegmentMood(int segIndex, Mood mood);
    void ensureMoodVariety(Rng& rng);
    void forEachSegmentCell(const Segment& s, const std::function<void(glm::ivec2)>& fn) const;
    // 包含格子 c、属于区域 regionHint 的那个直段（找不到返回 -1）
    int findSegmentOfCell(glm::ivec2 c, int regionHint) const;

    void computeStats();
    void placeExit();
    bool validate(std::string* err) const;

    struct Exit
    {
        bool      valid = false;
        glm::vec3 center{ 0.0f };
        glm::vec3 normal{ 0.0f, 0.0f, 1.0f };
        glm::vec3 right{ 1.0f, 0.0f, 0.0f };
        glm::vec2 stand{ 0.0f };
    };
    Exit                    mExit;
    int                     mExitLight = -1;

    std::vector<Cell>       mCells;
    std::vector<uint8_t>    mAttach;      // 每个格子上已经长出了几个分支
    std::vector<Light>      mLights;
    std::vector<Region>     mRegions;
    std::vector<Segment>    mSegments;
    std::vector<glm::ivec2> mFloorCells;
    Stats                   mStats;
    Bounds                  mBounds;
    int                     mMoodCount[kMoodCount] = { 0, 0, 0, 0, 0 };
    glm::ivec2              mSpawnBlock{ 0, 0 };
    int                     mSpawnW = 2;
    float                   mSpawnYaw = -90.0f;
    uint64_t                mSeed = 0;
};

} // namespace lvl
