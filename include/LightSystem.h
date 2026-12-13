#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "Level.h"

class Rng;

// ----------------------------------------------------------------------------
// 灯光系统：决定每一盏荧光灯"此刻"的亮度。
//
// 这是低恐氛围的主要来源之一：
//   * 正常 / 昏暗 / 冷白：基本稳定，只有极缓慢的微小起伏；
//   * 故障闪烁：亮度在 35%~100% 之间不规则地起伏（像接触不良的镇流器），
//     离玩家越近起伏越小，并且所有变化都经过低通平滑 —— 不会出现全屏猛地一闪；
//   * 熄灭区：整段灯管不亮，偶尔有一盏"试着点亮"，亮到 7% 就又灭了；
//   * 回身灯灭：走出 11 米以后、又已经不在视野里的灯，会一盏接一盏地慢慢熄灭。
//     因为是在看不见的时候发生的，不会有任何画面突变；等玩家回头，才会发现
//     来时的路比刚才暗了。走回 9 米以内，熄掉的灯会带着几下闪烁重新亮起来，
//     所以这条路不会永远黑着，效果可以反复出现。
// ----------------------------------------------------------------------------
class LightSystem
{
public:
    void init(const lvl::Level& level, uint64_t seed);

    // 每帧更新。dt 秒；camPos / camFwd 为相机位置与朝向
    void update(float dt, float time, const glm::vec3& camPos, const glm::vec3& camFwd);

    // 关掉"回身灯灭"（自动截图等不需要这个效果的模式）
    void setDyingEnabled(bool enabled) { mDyingEnabled = enabled; }

    int   count() const { return int(mState.size()); }
    float level(int i) const { return mState[size_t(i)].level; }

    // 渲染器需要的"颜色 x 亮度"行：每盏灯 4 个 float（rgb = 颜色 x 亮度，a = 亮度）
    void fillColorLevelRow(std::vector<float>& out) const;
    // 小地图上每盏灯的颜色
    void fillMapColors(std::vector<glm::vec4>& out) const;

    // 氛围信息（暗角"呼吸"、音效、标题栏统计用）
    float nearestLitDistance() const { return mNearestLit; }   // 最近一盏亮着的灯有多远（米）
    float buzz() const { return mBuzz; }                       // 附近故障灯的"电流声"强度
    int   flickerNearby() const { return mFlickerNear; }       // 9 米内正在闪烁的灯数
    int   dyingCount() const { return mDyingTotal; }           // 已经 / 正在熄灭的灯数

private:
    enum Kind : uint8_t { Steady, Faulty, Off };
    enum Dying : uint8_t { Alive, Scheduled, Fading, Dead, Relight };

    struct State
    {
        glm::vec3 color{ 1.0f, 1.0f, 1.0f };   // 线性空间的灯光颜色
        float base  = 1.0f;                     // 这盏灯的正常亮度
        float level = 0.0f;                     // 当前亮度
        Kind  kind  = Steady;
        float depth = 0.0f;                     // 闪烁深度
        float f1 = 7.0f, f2 = 13.0f, f3 = 21.0f;        // 闪烁的几个频率（Hz）
        float p1 = 0.0f, p2 = 0.0f, p3 = 0.0f, p4 = 0.0f;   // 相位
        float pulsePeriod = 15.0f;              // 熄灭的灯"试着点亮"的周期（秒）
        float pulsePhase  = 0.0f;
        float tau = 0.12f;                      // 亮度平滑的时间常数（秒）
        Dying dying = Alive;
        bool  canDie = false;                   // 是否可能"回身灯灭"
        bool  special = false;                  // 出口指示灯（常亮）
        float timer  = 0.0f;
        int   seg    = 255;
    };

    std::vector<State>           mState;
    std::vector<glm::vec3>       mPos;      // 每盏灯的位置
    float mNearestLit = 99.0f;
    float mBuzz = 0.0f;
    int   mDyingTotal = 0;
    int   mFlickerNear = 0;
    bool  mDyingEnabled = true;
};
