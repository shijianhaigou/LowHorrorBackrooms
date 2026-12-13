#pragma once

#include <cstdint>
#include <string>

#include "Level.h"

// ----------------------------------------------------------------------------
// 关卡生成 / 碰撞的逻辑自检（不依赖 OpenGL，可在没有显卡的环境运行）。
// 对 seeds 个种子逐个生成布局并检查全部硬性约束。
// 返回 0 表示全部通过，非 0 表示有检查失败；详细报告写入 report。
// ----------------------------------------------------------------------------
int runLevelSelfTest(int seeds, uint64_t seedBase, std::string* report);

// 关卡的 ASCII 俯视图（调试 / 文档用）
std::string levelAsciiMap(const lvl::Level& level);
