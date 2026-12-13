#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

// ----------------------------------------------------------------------------
// 截图 / PNG 保存
// PNG 编码使用 Windows 自带的 GDI+（系统组件，不是第三方渲染库），不读取任何外部图片。
// ----------------------------------------------------------------------------

// 把 RGBA8 像素（自上而下逐行排列）保存为 PNG
bool savePng(const std::filesystem::path& path, const uint8_t* rgba, int width, int height);

// 读取当前绑定的帧缓冲（默认：窗口的后缓冲）并保存为 PNG。
// width/height 为要读取的区域大小（像素）。
bool saveFramebufferPng(const std::filesystem::path& path, int width, int height);
