// ----------------------------------------------------------------------------
// LowHorrorBackrooms —— 第一视角的低恐"后室"场景
// 入口文件：初始化控制台编码后把控制权交给 App（见 App.cpp）
// ----------------------------------------------------------------------------
#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include <cstdio>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "App.h"

int main(int argc, char** argv)
{
#if defined(_WIN32)
    // 源码与输出文本均为 UTF-8：让控制台按 UTF-8 解码，避免中文乱码
    SetConsoleOutputCP(CP_UTF8);
#endif
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);

    return appMain(argc, argv);
}
