#include "Player.h"

#include <cmath>

void Player::spawn(const lvl::Level& level)
{
    place(level.spawnPos(), level.spawnYaw(), 0.0f);
    mWalked = 0.0f;
}

void Player::place(glm::vec3 eye, float yawDeg, float pitchDeg)
{
    mCamera = Camera(eye, glm::vec3(0.0f, 1.0f, 0.0f), yawDeg, pitchDeg);
    mPos = glm::vec2(eye.x, eye.z);
    mVel = glm::vec2(0.0f, 0.0f);
    mEyeY = eye.y;
    mSpeed = 0.0f;
    mBob = 0.0f;
    mBobPhase = 0.0f;
    mStepIndex = 0;
    mBlocked = false;
    mJumpY = 0.0f;
    mJumpV = 0.0f;
}

void Player::tryJump()
{
    // 只有在地面上才能起跳：只给一个向上的初速度，后续由 update() 按重力积分。
    // 不做人物建模与动画，效果就是视角先升后落。
    if (mJumpY <= 0.001f) {
        mJumpV = 3.2f;   // 初速度 3.2 m/s，重力 9.0 m/s^2 → 腾空约 0.7s、最高约 0.57m
        mJumpY = 0.0001f;
    }
}

void Player::update(const lvl::Level& level, float dt, int forward, int strafe, bool run)
{
    if (dt <= 0.0f) return;

    // 期望的移动方向：只取视线在水平面上的投影
    const float yaw = glm::radians(mCamera.Yaw);
    const glm::vec2 fwd(std::cos(yaw), std::sin(yaw));
    const glm::vec2 right(-std::sin(yaw), std::cos(yaw));
    glm::vec2 wish = fwd * float(forward) + right * float(strafe);
    const float wishLen = glm::length(wish);
    if (wishLen > 1.0e-5f) wish /= wishLen;

    const float maxSpeed = run ? 4.4f : 2.6f;       // 走路 / 奔跑（米/秒）
    const glm::vec2 target = wish * maxSpeed;

    // 加速和减速都是平滑的（指数趋近）
    const float k = 1.0f - std::exp(-dt * 11.0f);
    mVel += (target - mVel) * k;
    if (wishLen < 1.0e-5f && glm::length(mVel) < 0.01f) mVel = glm::vec2(0.0f, 0.0f);

    // 碰撞移动：Level 内部会把这段位移细分并逐步解算
    const glm::vec2 before = mPos;
    level.moveCircle(mPos, mVel * dt, mRadius);
    const glm::vec2 moved = mPos - before;
    const float movedLen = glm::length(moved);
    mWalked += movedLen;
    mSpeed = movedLen / dt;
    mBlocked = (wishLen > 0.5f) && (movedLen < 0.5f * glm::length(mVel) * dt);

    // 贴地：相机高度 = 脚下地面高度 + 眼高
    float h = 0.0f;
    if (!level.floorHeightAt(mPos, &h)) {
        mPos = before;                              // 理论上不会发生：退回上一帧的位置
        level.floorHeightAt(mPos, &h);
    }

    // 走路时非常轻微的头部起伏（站着不动时没有）
    const float walk = std::min(1.0f, mSpeed / 2.6f);
    mBobPhase += mSpeed * dt * 2.3f;
    // 起伏每过半圈算走了一步：走约 1.9 步/秒，跑约 3.2 步/秒
    const int stepIndex = int(mBobPhase / 3.14159265f);
    if (walk > 0.15f && stepIndex != mStepIndex) {
        mSteps += (stepIndex > mStepIndex) ? (stepIndex - mStepIndex) : 1;
        mStepIndex = stepIndex;
    }
    const float bobTarget = std::sin(mBobPhase) * 0.020f * walk;
    mBob += (bobTarget - mBob) * (1.0f - std::exp(-dt * 12.0f));

    // 相机高度平滑跟随地面：上下坡、经过坡顶时不会一顿一顿
    // 跳跃是额外叠加的视角偏移：重力积分，落地归零（无人物建模/动画）
    if (mJumpY > 0.0f || mJumpV != 0.0f) {
        mJumpV -= 9.0f * dt;
        mJumpY += mJumpV * dt;
        if (mJumpY <= 0.0f) {
            mJumpY = 0.0f;
            mJumpV = 0.0f;
        }
    }
    const float targetY = h + mEyeHeight + mBob + mJumpY;
    mEyeY += (targetY - mEyeY) * (1.0f - std::exp(-dt * 14.0f));

    mCamera.Position = glm::vec3(mPos.x, mEyeY, mPos.y);
}
