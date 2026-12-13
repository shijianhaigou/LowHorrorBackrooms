cmake_minimum_required(VERSION 3.16)

project(LowHorrorBackrooms
    VERSION 1.0.0
    DESCRIPTION "LowHorrorBackrooms - first-person low-horror Backrooms scene (C++ / OpenGL / GLAD / GLFW / GLM)"
    LANGUAGES C CXX)

# ----------------------------------------------------------------------------
# 基本设置
# ----------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# windows.h 不要定义 min/max 宏（会和 std::min / std::max、GLM 冲突）
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)

if(MSVC)
    # 源码文件统一为 UTF-8 编码（含中文注释）
    add_compile_options(/utf-8)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/MP>)
endif()

# ----------------------------------------------------------------------------
# 第三方库：GLFW（源码编译）、GLAD（源码编译）、GLM（仅头文件）
# 仅使用 OpenGL + GLAD + GLFW + GLM，不引入任何引擎/渲染框架/模型加载库
# ----------------------------------------------------------------------------
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/glfw-3.4 EXCLUDE_FROM_ALL)

add_library(glad STATIC third_party/glad/src/glad.c)
target_include_directories(glad PUBLIC third_party/glad/include)
target_link_libraries(glad PUBLIC opengl32)

add_library(glm INTERFACE)
target_include_directories(glm SYSTEM INTERFACE third_party/glm)

# ----------------------------------------------------------------------------
# 环境验证程序（课程提供的黑窗口示例，额外打印 OpenGL 信息后自动退出）
# ----------------------------------------------------------------------------
add_executable(env_check examples/env_check/main.cpp third_party/glad/src/glad.c)
target_include_directories(env_check PRIVATE third_party/glad/include)
target_link_libraries(env_check PRIVATE glfw opengl32)

# ----------------------------------------------------------------------------
# 主程序
# ----------------------------------------------------------------------------
file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_executable(LowHorrorBackrooms ${GAME_SOURCES})

target_include_directories(LowHorrorBackrooms PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include")

target_link_libraries(LowHorrorBackrooms PRIVATE glad glfw glm)

if(WIN32)
    # gdiplus : Windows 自带的图像编码组件，仅用于把截图保存成 PNG
    # winmm   : Windows 自带的多媒体接口，仅用于播放运行时合成的环境音（不读取任何音频文件）
    target_link_libraries(LowHorrorBackrooms PRIVATE gdiplus winmm)
endif()

# 在 Visual Studio 里 F5 调试时，工作目录设为项目根目录（这样能找到 shaders/）
set_target_properties(LowHorrorBackrooms PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
