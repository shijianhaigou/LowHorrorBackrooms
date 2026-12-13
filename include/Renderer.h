#pragma once

#include <memory>
#include <string>
#include <vector>

#include <glad/glad.h>
#include <glm/glm.hpp>

#include "Level.h"
#include "MeshBuilder.h"
#include "ProcTextures.h"
#include "Shader.h"

// ----------------------------------------------------------------------------
// 每帧传给渲染器的画面设置
// ----------------------------------------------------------------------------
struct RenderSettings
{
    // 雾（三种都可切换，默认指数平方雾）
    int        fogMode    = 0;                                  // 0 指数平方雾 / 1 指数雾 / 2 线性雾
    float      fogDensity = 0.050f;
    glm::vec2  fogLinear{ 6.0f, 46.0f };                       // 线性雾的起始、结束距离（米）
    glm::vec3  fogColor{ 0.018f, 0.015f, 0.009f };             // 线性空间的雾色（很暗的暖灰）

    // 环境光：很弱，只保证死黑区域里仍能勉强看出轮廓
    glm::vec3  ambient{ 0.014f, 0.0125f, 0.0085f };

    // 后期处理
    float      exposure   = 1.0f;
    float      vignette   = 0.45f;     // 暗角强度
    float      grain      = 0.035f;    // 胶片颗粒强度
    float      desaturate = 0.12f;
    glm::vec3  tint{ 1.0f, 1.0f, 0.97f };
    float      fade       = 1.0f;      // 整体亮度 0..1（开场淡入 / 过场淡出）
    bool       postEnabled = true;     // 关掉后只做色调映射，不做暗角和颗粒
};

// ----------------------------------------------------------------------------
// 渲染器：管理所有 OpenGL 资源，负责 场景 -> (MSAA 解析) -> 后期 这条绘制流程。
// 所有着色器都是运行时从磁盘读取的独立 .vert / .frag 文件（用课程提供的 Shader.h）。
// ----------------------------------------------------------------------------
class Renderer
{
public:
    Renderer() = default;
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // 创建全部 GL 资源。需要在关卡 / 网格 / 贴图都准备好之后调用一次。
    bool init(const lvl::Level& level, const mesh::Mesh& mesh, const ptex::TextureSet& textures, std::string* err);
    void shutdown();

    void resize(int width, int height);
    int width() const  { return mWidth; }
    int height() const { return mHeight; }
    void setMsaa(bool enabled) { mSamples = enabled ? 4 : 0; }
    // 调试：选择画哪些光晕（位 0 = 天花板亮斑，位 1 = 相机光晕）
    void setHaloMask(int mask) { mHaloMask = mask; }
    void setHaloDrop(float drop) { mHaloDrop = drop; }
    // 调试：把光晕画成纯色（品红 = 天花板亮斑，青色 = 相机光晕）
    void setHaloDebug(bool on) { mHaloDebug = on; }

    // 每帧把"每盏灯 当前颜色 x 亮度"上传到灯光数据纹理（每盏灯 4 个 float）
    void uploadLightLevels(const std::vector<float>& colorLevelRow, int count);

    // 把场景画进 HDR 帧缓冲并解析到单采样纹理
    void drawScene(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos,
                   const glm::vec3& flashPos, const glm::vec3& flashDir, float flashOn,
                   float time, const RenderSettings& s);
    // 把 HDR 纹理做后期处理后画到窗口
    void drawPost(float grainFrame, const RenderSettings& s);

    unsigned int sceneColorTexture() const { return mSceneColor; }

private:
    bool createTargets(std::string* err);
    void deleteTargets();

    std::unique_ptr<Shader> mScene;
    std::unique_ptr<Shader> mHalo;
    std::unique_ptr<Shader> mPost;

    unsigned int mSceneVao = 0, mSceneVbo = 0, mSceneIbo = 0;
    unsigned int mHaloVao = 0, mHaloVbo = 0;
    unsigned int mEmptyVao = 0;
    unsigned int mTexArray = 0, mHaloTex = 0, mLightIdxTex = 0, mLightVisTex = 0, mLightDataTex = 0, mLightIndTex = 0;
    unsigned int mMsaaFbo = 0, mMsaaColor = 0, mMsaaDepth = 0;
    unsigned int mSceneFbo = 0, mSceneColor = 0;

    int  mWidth = 0, mHeight = 0;
    int  mIndexCount = 0;
    int  mHaloCount = 0;
    int  mSamples = 4;
    int  mHaloMask = 3;
    float mHaloDrop = 0.006f;
    bool  mHaloDebug = false;
    bool mReady = false;
};
