#pragma once

#include <glm/glm.hpp>

#include "Camera.h"
#include "Level.h"

// ----------------------------------------------------------------------------
// 第一人称玩家控制器
//   * WASD 移动（相机类用的是课程提供的 Camera.h），鼠标控制视角；
//   * 移动只发生在水平面上，抬头 / 低头不会"飞起来"；
//   * 碰撞：玩家是一个半径 0.3 米的圆柱。位移被细分成小步，每一步都做碰撞解算，
//     所以既不会穿墙，也不会因为卡顿（一帧走很远）而隧穿到墙的另一侧；
//   * 贴地：相机高度始终 = 脚下的地面高度 + 眼高，上下坡时平滑跟随。
//   * 跳跃（空格）：只改变视角高度（无人物建模/动画），重力回落、落地归零。
// ----------------------------------------------------------------------------
class Player
{
public:
    // 出生在关卡的出生点
    void spawn(const lvl::Level& level);

    // 直接把相机放到指定的位置和朝向（巡游截图 / 调试用）
    void place(glm::vec3 eye, float yawDeg, float pitchDeg);

    // 每帧调用。forward / strafe 取 -1、0、1；run 为奔跑。
    void update(const lvl::Level& level, float dt, int forward, int strafe, bool run);

    // 鼠标移动视角
    void look(float dxPixels, float dyPixels) { mCamera.ProcessMouseMovement(dxPixels, dyPixels); }

    Camera&       camera()       { return mCamera; }
    const Camera& camera() const { return mCamera; }
    glm::vec3 eye() const        { return mCamera.Position; }
    glm::vec2 position() const   { return mPos; }             // 世界 XZ
    float     speed() const      { return mSpeed; }           // 当前水平速度（米/秒）
    float     distanceWalked() const { return mWalked; }      // 累计走过的路程（米）
    bool      isMoving() const   { return mSpeed > 0.25f; }
    // 上一帧有没有"想走却被墙挡住"
    bool      blocked() const    { return mBlocked; }
    // 跳跃：只改变视角高度（无人物建模/动画）。空格触发，落地前再次按压无效。
    void tryJump();
    bool  isAirborne() const { return mJumpY > 0.001f; }
    float jumpOffset() const { return mJumpY; }
    float     radius() const     { return mRadius; }
    // 累计走了几步（头部起伏每过半圈算一步；音频系统据此触发脚步声）
    int       stepsTaken() const { return mSteps; }

private:
    Camera   mCamera;
    glm::vec2 mPos{ 0.0f, 0.0f };     // 脚下的位置（世界 XZ）
    glm::vec2 mVel{ 0.0f, 0.0f };     // 水平速度
    float    mEyeY = lvl::kEyeHeight; // 平滑后的相机高度
    float    mRadius = 0.30f;         // 碰撞半径（米）
    float    mEyeHeight = lvl::kEyeHeight;
    float    mSpeed = 0.0f;
    float    mWalked = 0.0f;
    float    mBobPhase = 0.0f;        // 走路时轻微的头部起伏
    float    mBob = 0.0f;
    int      mSteps = 0;              // 步数（累计）
    int      mStepIndex = 0;          // 头部起伏已经走到第几个半圈
    bool     mBlocked = false;
    float    mJumpY = 0.0f;             // 跳跃离地高度（米，仅视角偏移，无人物建模/动画）
    float    mJumpV = 0.0f;             // 跳跃竖直速度（米/秒）
};
