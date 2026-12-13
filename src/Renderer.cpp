#include <cstdlib>
#include "Renderer.h"
#include "GlUtil.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
    #define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
    #define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

namespace {
using glutil::hasExtension;
using glutil::loadShader;
using glutil::ok;
} // namespace

Renderer::~Renderer()
{
    shutdown();
}

void Renderer::shutdown()
{
    deleteTargets();
    const unsigned int bufs[3] = { mSceneVbo, mSceneIbo, mHaloVbo };
    glDeleteBuffers(3, bufs);
    const unsigned int vaos[3] = { mSceneVao, mHaloVao, mEmptyVao };
    glDeleteVertexArrays(3, vaos);
    const unsigned int texs[6] = { mTexArray, mHaloTex, mLightIdxTex, mLightVisTex, mLightDataTex, mLightIndTex };
    glDeleteTextures(6, texs);
    mSceneVbo = mSceneIbo = 0;
    mSceneVao = mHaloVao = mEmptyVao = 0;
    mTexArray = mHaloTex = mLightIdxTex = mLightVisTex = mLightDataTex = mLightIndTex = 0;
    mScene.reset();
    mHalo.reset();
    mPost.reset();
    mReady = false;
}

bool Renderer::init(const lvl::Level& level, const mesh::Mesh& mesh, const ptex::TextureSet& textures, std::string* err)
{
    shutdown();

    // ---------- 着色器：独立的 .vert / .frag 文件，运行时从磁盘读取并编译 ----------
    mScene = loadShader("shaders/scene.vert", "shaders/scene.frag", err);
    if (!mScene) return false;
    mHalo = loadShader("shaders/halo.vert", "shaders/halo.frag", err);
    if (!mHalo) return false;
    mPost = loadShader("shaders/post.vert", "shaders/post.frag", err);
    if (!mPost) return false;

    // ---------- 静态场景网格 ----------
    glGenVertexArrays(1, &mSceneVao);
    glBindVertexArray(mSceneVao);
    glGenBuffers(1, &mSceneVbo);
    glBindBuffer(GL_ARRAY_BUFFER, mSceneVbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.vertices.size() * sizeof(mesh::Vertex)), mesh.vertices.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &mSceneIbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mSceneIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(mesh.indices.size() * sizeof(uint32_t)), mesh.indices.data(), GL_STATIC_DRAW);
    {
        const GLsizei stride = GLsizei(sizeof(mesh::Vertex));
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(mesh::Vertex, pos)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(mesh::Vertex, normal)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(mesh::Vertex, uv)));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(mesh::Vertex, mat)));
    }
    mIndexCount = int(mesh.indices.size());

    // ---------- 灯光光晕的四边形 ----------
    glGenVertexArrays(1, &mHaloVao);
    glBindVertexArray(mHaloVao);
    glGenBuffers(1, &mHaloVbo);
    glBindBuffer(GL_ARRAY_BUFFER, mHaloVbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.haloQuads.size() * sizeof(glm::vec4)), mesh.haloQuads.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, GLsizei(sizeof(glm::vec4)), nullptr);
    mHaloCount = int(mesh.haloQuads.size());

    // 后期处理用的空 VAO（全屏三角形不带任何顶点属性）
    glGenVertexArrays(1, &mEmptyVao);
    glBindVertexArray(0);

    // ---------- 材质贴图数组：全部在启动时由算法生成，不读取任何图片文件 ----------
    // 建贴图的这些调用都作用在"当前纹理单元"上，这里固定用 0 号单元；绘制时每个单元绑什么由 drawScene 决定。
    glActiveTexture(GL_TEXTURE0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const GLsizei texSize = GLsizei(textures.wallpaper.width);
    glGenTextures(1, &mTexArray);
    glBindTexture(GL_TEXTURE_2D_ARRAY, mTexArray);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_SRGB8_ALPHA8, texSize, texSize, ptex::TextureSet::kMaterialLayers,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    const ptex::Image* layers[ptex::TextureSet::kMaterialLayers] = {
        &textures.wallpaper, &textures.carpet, &textures.ceiling, &textures.lightPanel, &textures.exitSign,
    };
    for (GLint i = 0; i < ptex::TextureSet::kMaterialLayers; ++i) {
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, i, texSize, texSize, 1, GL_RGBA, GL_UNSIGNED_BYTE, layers[i]->rgba.data());
    }
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (hasExtension("GL_EXT_texture_filter_anisotropic")) {
        GLfloat maxAniso = 0.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso);
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(8.0f, maxAniso));
    }

    // ---------- 光晕贴图（像素是 RGBA 排列的，所以要按 RGBA 上传） ----------
    glGenTextures(1, &mHaloTex);
    glBindTexture(GL_TEXTURE_2D, mHaloTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, GLsizei(textures.halo.width), GLsizei(textures.halo.height),
                 0, GL_RGBA, GL_UNSIGNED_BYTE, textures.halo.rgba.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // ---------- 预计算的光照网格：每个 0.125m 子格看得见哪几盏灯 ----------
    std::vector<uint8_t> lightIdx, lightVis, lightInd;
    level.buildLightGrid(lightIdx, lightVis, lightInd);
    const GLsizei gridN = GLsizei(lvl::kGrid * lvl::kSub);   // 光照网格每边的子格数
    glGenTextures(1, &mLightIdxTex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, mLightIdxTex);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_R8UI, gridN, gridN, lvl::kLightSlots,
                 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, lightIdx.data());
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // 可见性与间接光都是 0..255 的强度，用双线性过滤得到柔和的过渡
    const auto makeSoftGrid = [](unsigned int& name, const std::vector<uint8_t>& data, GLsizei size) {
        glGenTextures(1, &name);
        glBindTexture(GL_TEXTURE_2D_ARRAY, name);
        glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_R8, size, size, lvl::kLightSlots,
                     0, GL_RED, GL_UNSIGNED_BYTE, data.data());
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    };
    makeSoftGrid(mLightVisTex, lightVis, gridN);
    makeSoftGrid(mLightIndTex, lightInd, gridN);

    // ---------- 灯光数据纹理：每列一盏灯，5 行 ----------
    //   行 0 : 点光源位置 xyz + 照明范围
    //   行 1 : 颜色 x 当前亮度 rgb + 当前亮度          （每帧更新）
    //   行 2 : 灯板中心 xyz + 基础亮度
    //   行 3 : 灯板长边方向 xyz
    //   行 4 : 天花板朝下的法线 xyz
    const GLsizei lightTexW = GLsizei(lvl::kMaxLights + 6);
    std::vector<float> data(size_t(lightTexW) * 5 * 4, 0.0f);
    const auto put = [&](int li, int row, const glm::vec4& v) {
        float* p = data.data() + (size_t(row) * size_t(lightTexW) + size_t(li)) * 4;
        p[0] = v.x; p[1] = v.y; p[2] = v.z; p[3] = v.w;
    };
    for (size_t li = 0; li < level.lights().size(); ++li) {
        const lvl::Light& L = level.lights()[li];
        put(int(li), 0, glm::vec4(L.pos, lvl::kLightRange));
        put(int(li), 1, glm::vec4(0.0f, 0.0f, 0.0f, 0.0f));
        put(int(li), 2, glm::vec4(L.center, L.base));
        put(int(li), 3, glm::vec4(L.axis, 0.0f));
        put(int(li), 4, glm::vec4(L.down, 0.0f));
    }
    glGenTextures(1, &mLightDataTex);
    glBindTexture(GL_TEXTURE_2D, mLightDataTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, lightTexW, 5, 0, GL_RGBA, GL_FLOAT, data.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    mReady = true;
    return ok("Renderer::init", err);
}

void Renderer::deleteTargets()
{
    if (mSceneFbo)  glDeleteFramebuffers(1, &mSceneFbo);
    if (mMsaaFbo)   glDeleteFramebuffers(1, &mMsaaFbo);
    if (mSceneColor) glDeleteTextures(1, &mSceneColor);
    if (mMsaaColor) glDeleteRenderbuffers(1, &mMsaaColor);
    if (mMsaaDepth) glDeleteRenderbuffers(1, &mMsaaDepth);
    mSceneFbo = mMsaaFbo = mSceneColor = mMsaaColor = mMsaaDepth = 0;
}

bool Renderer::createTargets(std::string* err)
{
    deleteTargets();
    if (mWidth <= 0 || mHeight <= 0) return true;

    GLint maxSamples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    const int samples = std::max(0, std::min(mSamples, int(maxSamples)));

    // 多重采样的 HDR 帧缓冲（场景画在这里）
    glGenFramebuffers(1, &mMsaaFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, mMsaaFbo);
    glGenRenderbuffers(1, &mMsaaColor);
    glBindRenderbuffer(GL_RENDERBUFFER, mMsaaColor);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA16F, mWidth, mHeight);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, mMsaaColor);
    glGenRenderbuffers(1, &mMsaaDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, mMsaaDepth);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24, mWidth, mHeight);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, mMsaaDepth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        if (err) *err = "multisample framebuffer is incomplete";
        return false;
    }

    // 解析目标：一张单采样的 HDR 纹理，供后期处理读取
    glGenFramebuffers(1, &mSceneFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, mSceneFbo);
    glGenTextures(1, &mSceneColor);
    glBindTexture(GL_TEXTURE_2D, mSceneColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, mWidth, mHeight, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mSceneColor, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        if (err) *err = "resolve framebuffer is incomplete";
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}

void Renderer::resize(int width, int height)
{
    if (width == mWidth && height == mHeight && mSceneFbo) return;
    mWidth = width;
    mHeight = height;
    createTargets(nullptr);
}

void Renderer::uploadLightLevels(const std::vector<float>& colorLevelRow, int count)
{
    if (mLightDataTex == 0 || count <= 0 || int(colorLevelRow.size()) < count * 4) return;
    // 灯光数据贴图固定在 3 号纹理单元（见 drawScene），在这里更新不会动到别的单元
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, mLightDataTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 1, count, 1, GL_RGBA, GL_FLOAT, colorLevelRow.data());
}

void Renderer::drawScene(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos,
                         const glm::vec3& flashPos, const glm::vec3& flashDir, float flashOn,
                         float time, const RenderSettings& s)
{
    if (!mReady || !mSceneFbo) return;

    glBindFramebuffer(GL_FRAMEBUFFER, mMsaaFbo);
    glViewport(0, 0, mWidth, mHeight);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    // 所有面都只有朝向房间内侧的那一面（三角形绕序在建网格时已统一），
    // 开启背面剔除后，两侧都是可行走区域的墙就不会深度冲突
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glDisable(GL_BLEND);
    glClearColor(s.fogColor.r, s.fogColor.g, s.fogColor.b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, mTexArray);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, mLightIdxTex);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, mLightVisTex);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, mLightDataTex);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, mHaloTex);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D_ARRAY, mLightIndTex);

    // ---------- 不透明的场景几何（一次 draw call） ----------
    mScene->use();
    mScene->setMat4("uView", view);
    mScene->setMat4("uProj", proj);
    mScene->setVec3("uCamPos", camPos);
    mScene->setFloat("uTime", time);
    mScene->setInt("uFogMode", s.fogMode);
    mScene->setFloat("uFogDensity", s.fogDensity);
    mScene->setVec2("uFogLinear", s.fogLinear);
    mScene->setVec3("uFogColor", s.fogColor);
    mScene->setVec3("uAmbient", s.ambient);
    mScene->setVec2("uGridOrigin", glm::vec2(-lvl::kHalf, -lvl::kHalf));
    mScene->setFloat("uGridExtent", 2.0f * lvl::kHalf);
    mScene->setFloat("uGridSize", float(lvl::kGrid * lvl::kSub));
    mScene->setInt("uTex", 0);
    mScene->setInt("uLightIdx", 1);
    mScene->setInt("uLightVis", 2);
    mScene->setInt("uLightInd", 5);
    mScene->setInt("uLightData", 3);
    mScene->setVec3("uFlashPos", flashPos);
    mScene->setVec3("uFlashDir", flashDir);
    mScene->setFloat("uFlashOn", flashOn);

    glBindVertexArray(mSceneVao);
    glDrawElements(GL_TRIANGLES, mIndexCount, GL_UNSIGNED_INT, nullptr);

    // ---------- 灯光光晕：加法混合，只测试深度不写深度 ----------
    if (mHaloCount > 0 && mHaloMask != 0) {
        glDisable(GL_CULL_FACE);          // 光晕是双面的面片
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        if (mHaloDebug) glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);   // 调试模式：普通混合
        glDepthMask(GL_FALSE);
        mHalo->use();
        mHalo->setMat4("uView", view);
        mHalo->setMat4("uProj", proj);
        mHalo->setVec3("uCamPos", camPos);
        mHalo->setVec3("uCamRight", glm::vec3(view[0][0], view[1][0], view[2][0]));
        mHalo->setVec3("uCamUp", glm::vec3(view[0][1], view[1][1], view[2][1]));
        mHalo->setInt("uFogMode", s.fogMode);
        mHalo->setFloat("uFogDensity", s.fogDensity);
        mHalo->setVec2("uFogLinear", s.fogLinear);
        mHalo->setInt("uLightData", 3);
        mHalo->setInt("uHaloTex", 4);
        mHalo->setInt("uHaloMask", mHaloMask);
        mHalo->setFloat("uHaloDrop", mHaloDrop);
        mHalo->setFloat("uHaloDebug", mHaloDebug ? 1.0f : 0.0f);
        glBindVertexArray(mHaloVao);
        glDrawArrays(GL_TRIANGLES, 0, mHaloCount);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    // ---------- 把多重采样的结果解析到单采样纹理 ----------
    glBindFramebuffer(GL_READ_FRAMEBUFFER, mMsaaFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mSceneFbo);
    glBlitFramebuffer(0, 0, mWidth, mHeight, 0, 0, mWidth, mHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::drawPost(float grainFrame, const RenderSettings& s)
{
    if (!mReady || !mSceneFbo) return;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, mWidth, mHeight);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mSceneColor);

    mPost->use();
    mPost->setInt("uScene", 0);
    mPost->setVec2("uResolution", glm::vec2(float(mWidth), float(mHeight)));
    mPost->setFloat("uExposure", s.exposure);
    mPost->setFloat("uVignette", s.postEnabled ? s.vignette : 0.0f);
    mPost->setFloat("uGrain", s.postEnabled ? s.grain : 0.0f);
    mPost->setFloat("uGrainFrame", grainFrame);
    mPost->setFloat("uDesaturate", s.postEnabled ? s.desaturate : 0.0f);
    mPost->setVec3("uTint", s.tint);
    mPost->setFloat("uFade", s.fade);

    glBindVertexArray(mEmptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}
