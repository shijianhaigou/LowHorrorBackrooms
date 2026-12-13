#pragma once

// ----------------------------------------------------------------------------
// 渲染相关的公共小工具：OpenGL 错误检查、扩展检测、着色器加载。
// 只在 .cpp 里包含（需要先有一个当前的 OpenGL 上下文）。
// ----------------------------------------------------------------------------
#include <cstring>
#include <memory>
#include <string>

#include <glad/glad.h>

#include "Shader.h"

namespace glutil {

// 若有未处理的 OpenGL 错误则返回 false，并把描述写进 err
inline bool ok(const char* where, std::string* err)
{
    const GLenum e = glGetError();
    if (e == GL_NO_ERROR) return true;
    if (err) *err = std::string(where) + ": OpenGL error 0x" + std::to_string(e);
    return false;
}

// 是否支持某个 OpenGL 扩展。
// 课程提供的 glad 只加载了 OpenGL 3.3 core（不含扩展的加载函数），所以直接查询扩展列表。
inline bool hasExtension(const char* name)
{
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        const char* ext = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
        if (ext && std::strcmp(ext, name) == 0) return true;
    }
    return false;
}

// 用课程提供的 Shader.h，在运行时从磁盘读取一对独立的 .vert / .frag 文件，
// 编译并链接；链接失败时返回 nullptr（err 里是着色器的错误日志）。
inline std::unique_ptr<Shader> loadShader(const char* vert, const char* frag, std::string* err)
{
    std::unique_ptr<Shader> sh = std::make_unique<Shader>(vert, frag);
    GLint status = 0;
    glGetProgramiv(sh->ID, GL_LINK_STATUS, &status);
    if (!status) {
        char log[4096] = {};
        glGetProgramInfoLog(sh->ID, sizeof(log) - 1, nullptr, log);
        if (err) *err = std::string("could not compile/link ") + vert + " + " + frag + "\n" + log;
        return nullptr;
    }
    return sh;
}

} // namespace glutil
