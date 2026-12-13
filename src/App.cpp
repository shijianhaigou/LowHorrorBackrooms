#include "App.h"

#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

#include "Audio.h"
#include "Camera.h"
#include "Level.h"
#include "LightSystem.h"
#include "MeshBuilder.h"
#include "Minimap.h"
#include "Player.h"
#include "ProcTextures.h"
#include "Renderer.h"
#include "Rng.h"
#include "Screenshot.h"
#include "SelfTest.h"

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

// ============================================================================
// 命令行参数
// ============================================================================
struct Options
{
    uint64_t seed = 1;
    bool     seedGiven = false;
    int      width  = 1600;
    int      height = 900;

    int         maxFrames = 0;        // 渲染多少帧后自动退出（测试用）
    bool        shot = false;         // 渲染稳定后截一张图然后退出
    std::string shotPath;
    bool        tour = false;         // 巡游截图
    std::string tourDir;
    bool        bot = false;          // 机器人自动行走测试
    float       botSeconds = 20.0f;
    bool        fullscreen = false;   // 启动时直接全屏（F11 也可随时切换）

    bool   place = false;             // 指定起始位置和朝向
    glm::vec3 startPos{ 0.0f, 0.0f, 0.0f };
    float  startYaw = 0.0f, startPitch = 0.0f;

    int   fogMode = -1;               // 覆盖默认雾效
    float fogDensity = -1.0f;
    float exposure = -1.0f;
    bool  noPost = false;
    bool  noMsaa = false;
    bool  noVsync = false;
    bool  hideMap = false;
    bool  profile = false;            // 统计每帧的逻辑 / 渲染 / 交换耗时
    int   haloMask = 3;               // 调试：1 只画天花板亮斑，2 只画相机光晕，3 都画，0 都不画
    float haloDrop = 0.006f;          // 调试：天花板亮斑离天花板的距离
    bool  haloDebug = false;          // 调试：把光晕画成纯色

    // ---- 补充内容相关的选项（主要用于自动截图） ----
    bool  noSound = false;            // 不启动音频
    bool  flash = false;              // 一开始就打开手电筒
    bool  mapFull = false;            // 一开始就让小地图显示全图
};

void printUsage()
{
    std::printf(
        "LowHorrorBackrooms - first-person low-horror Backrooms scene\n"
        "\n"
        "用法 / usage:\n"
        "  LowHorrorBackrooms                      正常进入场景（每次随机生成新布局）\n"
        "  --seed N                                指定随机种子，复现同一个布局\n"
        "  --selftest [N]                          关卡生成 / 碰撞逻辑自检（默认 200 个种子，不需要显卡）\n"
        "  --map SEED                              在控制台打印某个布局的俯视图\n"
        "  --dumptextures [DIR]                    导出运行时生成的材质贴图（调试）\n"
        "  --tour [DIR]                            自动在每个有代表性的位置截图后退出\n"
        "  --bot SECONDS                           机器人自动行走 SECONDS 秒，检查全程不穿墙后退出\n"
        "  --shot FILE                             渲染稳定后截一张图保存到 FILE 然后退出\n"
        "  --pos X Z YAW PITCH                     指定起始位置（X Z 为世界坐标，角度单位为度）\n"
        "  --width W --height H                    窗口大小（默认 1600 x 900）\n"
        "  --fullscreen                              启动时直接进入全屏（F11 随时切换全屏/窗口）\n"
        "  --frames N                              渲染 N 帧后退出（测试用）\n"
        "  --fogmode N                             0 指数平方雾（默认）/ 1 指数雾 / 2 线性雾\n"
        "  --exposure F                            曝光（默认 1.0）\n"
        "  --nopost / --nomsaa / --novsync         关闭后期处理 / 多重采样 / 垂直同步\n"
        "  --flash                                 一开始就打开手电筒（配合 --pos 截图用）\n"
        "  --mapfull                               小地图一开始就显示全图\n"
        "  --nosound                               不播放声音\n"
        "  --dumpaudio FILE                        离线合成 12 秒音频存成 WAV（嗡鸣 / 脚步 / 远处闷响），不打开声卡\n"
        "\n"
        "按键 / keys:\n"
        "  WASD / 方向键 移动    Shift 奔跑    空格 跳跃（仅视角升降）    鼠标 视角    Esc 松开鼠标（再按一次退出）\n"
        "  Tab 小地图开关        M 小地图 探索/全图    F2 截图\n"
        "  F 手电筒              1/2/3 雾模式    [ ] 曝光 -/+    P 后期处理开关    N 静音    H 显示这份说明\n"
        "  F11 全屏 / 窗口切换   Esc 先松开鼠标（再按一次退出）\n");
}

Options parseOptions(int argc, char** argv)
{
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](const char* what) -> std::string {
            if (i + 1 >= argc) {
                std::printf("missing value for %s\n", what);
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--help" || a == "-h") { printUsage(); std::exit(0); }
        else if (a == "--seed")   { o.seed = std::strtoull(next("--seed").c_str(), nullptr, 10); o.seedGiven = true; }
        else if (a == "--width")  { o.width = std::atoi(next("--width").c_str()); }
        else if (a == "--height") { o.height = std::atoi(next("--height").c_str()); }
        else if (a == "--fullscreen") { o.fullscreen = true; }
        else if (a == "--frames") { o.maxFrames = std::atoi(next("--frames").c_str()); }
        else if (a == "--bot")    { o.bot = true; o.botSeconds = float(std::atof(next("--bot").c_str())); }
        else if (a == "--shot")   { o.shot = true; o.shotPath = next("--shot"); }
        else if (a == "--fogmode"){ o.fogMode = std::atoi(next("--fogmode").c_str()); }
        else if (a == "--exposure") { o.exposure = float(std::atof(next("--exposure").c_str())); }
        else if (a == "--nopost") { o.noPost = true; }
        else if (a == "--nomsaa") { o.noMsaa = true; }
        else if (a == "--novsync"){ o.noVsync = true; }
        else if (a == "--hidemap"){ o.hideMap = true; }
        else if (a == "--profile"){ o.profile = true; }
        else if (a == "--halo")   { o.haloMask = std::atoi(next("--halo").c_str()); }
        else if (a == "--halodrop") { o.haloDrop = float(std::atof(next("--halodrop").c_str())); }
        else if (a == "--halodebug") { o.haloDebug = true; }
        else if (a == "--nosound")  { o.noSound = true; }
        else if (a == "--flash")    { o.flash = true; }
        else if (a == "--mapfull")  { o.mapFull = true; }
        else if (a == "--pos") {
            o.place = true;
            o.startPos.x = float(std::atof(next("--pos").c_str()));
            o.startPos.z = float(std::atof(next("--pos").c_str()));
            o.startYaw = float(std::atof(next("--pos").c_str()));
            o.startPitch = float(std::atof(next("--pos").c_str()));
        }
        else if (a == "--tour") {
            o.tour = true;
            o.tourDir = (i + 1 < argc && argv[i + 1][0] != '-') ? next("--tour") : std::string("docs/tour");
        }
        else {
            std::printf("unknown option: %s\n\n", a.c_str());
            printUsage();
            std::exit(2);
        }
    }
    o.width = std::max(320, o.width);
    o.height = std::max(240, o.height);
    return o;
}

// ============================================================================
// 工具函数
// ============================================================================
inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float smooth01(float x) { x = clamp01(x); return x * x * (3.0f - 2.0f * x); }

// 找到项目根目录（里面应当有 shaders/scene.vert）。
// 依次尝试：环境变量、当前目录、可执行文件所在目录及其上几级目录。
fs::path findProjectRoot()
{
    std::vector<fs::path> candidates;
    if (const char* env = std::getenv("LOWHORROR_ROOT")) candidates.push_back(fs::path(env));
    std::error_code ec;
    candidates.push_back(fs::current_path(ec));
#if defined(_WIN32)
    char buf[2048] = {};
    if (GetModuleFileNameA(nullptr, buf, DWORD(sizeof(buf))) > 0) {
        fs::path dir = fs::path(buf).parent_path();
        for (int i = 0; i < 5; ++i) {
            candidates.push_back(dir);
            dir = dir.parent_path();
        }
    }
#endif
    for (const fs::path& c : candidates) {
        std::error_code e2;
        if (fs::exists(c / "shaders" / "scene.vert", e2)) return fs::absolute(c, e2);
    }
    return fs::path();
}

uint64_t makeRandomSeed()
{
    return uint64_t(std::chrono::high_resolution_clock::now().time_since_epoch().count()) ^ (uint64_t(std::rand()) << 32);
}

std::string timeStamp()
{
    const std::time_t t = std::time(nullptr);
    std::tm tmv = {};
#if defined(_WIN32)
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    return buf;
}

// ============================================================================
// 游戏状态
// ============================================================================
struct Game
{
    // ---- 数据 ----
    lvl::Level     level;
    mesh::Mesh     mesh;
    LightSystem    lights;
    Renderer       renderer;
    Minimap        minimap;
    Player         player;
    RenderSettings settings;
    fs::path       root;
    uint64_t       seed = 0;
    int            fbW = 0, fbH = 0;

    // ---- 运行状态 ----
    GLFWwindow* window = nullptr;
    double  time = 0.0;               // 场景时间（秒）
    int     frame = 0;
    float   grainFrame = 0.0f;        // 胶片颗粒的时间片
    bool    mapVisible = true;
    bool    mapExploredOnly = true;   // 小地图是否只显示探索过的区域（M 键切换；未探索部分压暗）
    float   vignetteBase = 0.45f;
    std::vector<float>     lightRow;  // 每盏灯 颜色 x 亮度
    std::vector<glm::vec4> mapColors; // 每盏灯在小地图上的颜色

    // ---- 全屏 ----
    bool isFullscreen = false;        // 当前是否全屏
    int  winX = 0, winY = 0;           // 窗口模式的位置
    int  winW = 1600, winH = 900;      // 窗口模式的大小（切回窗口时恢复）

    // ---- 补充内容 ----
    ptex::TextureSet textures;        // 运行时生成的贴图（换层时继续沿用）
    AudioSystem      audio;           // 运行时合成的音频
    bool   flashOn = false;           // 手电筒开着吗
    bool   flashLocked = false;       // 电量耗尽后被锁定，要充到 15% 以上才能再打开
    float  flashBattery = 1.0f;       // 手电筒电量 0..1
    float  flashLevel = 0.0f;         // 手电筒当前的输出强度 0..1（平滑变化）
    int    depth = 1;                 // 当前是第几层（每走到一次出口 +1）
    int    transition = 0;            // 0 正常，1 正在淡出（马上换层），2 正在淡入
    float  fadeTime = 0.0f;           // 当前这段淡入 / 淡出已经进行的时间（秒）
    int    lastSteps = 0;             // 上一次检查时玩家已经走了几步
    double audioLogTimer = 0.0;       // 每隔几秒在控制台打印一次音频状态
    Rng    fxRng{ 0x5EEDC0DE };       // 补充内容用的随机数（决定下一层的种子）

    // ---- 输入 ----
    bool   mouseCaptured = false;
    double mouseX = 0.0, mouseY = 0.0;
    double mouseDX = 0.0, mouseDY = 0.0;
    bool   firstMouse = true;
    bool   quit = false;
    bool   keysWereDown[GLFW_KEY_LAST + 1] = {};

    // ---- 标题栏 ----
    double titleTimer = 0.0;
    int    titleFrames = 0;

    // ---- 统计 / 校验 ----
    float minWallDist = 1.0e9f;       // 运行过程中玩家离墙最近的一次
    int   invalidFrames = 0;         // 玩家处于不合法位置的帧数（应始终为 0）
    float maxFloorJump = 0.0f;       // 相邻两帧脚底高度的最大变化
    float lastFloorH = 0.0f;

    // ---- 机器人（自动行走测试） ----
    Rng   botRng{ 12345 };
    float botTimer = 0.0f;

    // ---- 提示文字（显示在标题栏里） ----
    std::string statusText;

    // 命令行选项（换层重建资源时要用）
    const Options* opt = nullptr;
};

void cursorPosCallback(GLFWwindow* w, double x, double y)
{
    Game* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    if (g->firstMouse) {
        g->mouseX = x;
        g->mouseY = y;
        g->firstMouse = false;
    }
    g->mouseDX += x - g->mouseX;
    g->mouseDY += y - g->mouseY;
    g->mouseX = x;
    g->mouseY = y;
}

void setMouseCaptured(Game& g, bool captured)
{
    g.mouseCaptured = captured;
    glfwSetInputMode(g.window, GLFW_CURSOR, captured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    g.firstMouse = true;
    g.mouseDX = g.mouseDY = 0.0;
}

// ----------------------------------------------------------------------------
// 全屏 / 窗口切换（F11 或 --fullscreen）。窗口模式的位置大小会被记住，
// 切回窗口时恢复；渲染循环每帧按帧缓冲大小重算视口与宽高比所以分辨率
// 变化不需要其它代码配合。
// ----------------------------------------------------------------------------
void setFullscreen(Game& g, bool full)
{
    if (!g.window || full == g.isFullscreen) return;
    if (full) {
        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        if (!monitor) return;
        glfwGetWindowPos(g.window, &g.winX, &g.winY);
        glfwGetWindowSize(g.window, &g.winW, &g.winH);
        const GLFWvidmode* mode = glfwGetVideoMode(monitor);
        if (!mode) return;
        glfwSetWindowMonitor(g.window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
        g.isFullscreen = true;
    } else {
        glfwSetWindowMonitor(g.window, nullptr, g.winX, g.winY, g.winW, g.winH, 0);
        g.isFullscreen = false;
    }
}

// ----------------------------------------------------------------------------
// 关卡相关的资源：网格、渲染器、小地图、灯光状态。进入新的一层时整套重建
// （贴图与关卡无关，不重建）。
// ----------------------------------------------------------------------------
bool buildLevelResources(Game& g, const Options& opt, std::string* err)
{
    g.mesh = mesh::buildMesh(g.level, g.seed);
    if (opt.noMsaa) g.renderer.setMsaa(false);
    g.renderer.setHaloMask(opt.haloMask);
    g.renderer.setHaloDrop(opt.haloDrop);
    g.renderer.setHaloDebug(opt.haloDebug);
    if (!g.renderer.init(g.level, g.mesh, g.textures, err)) return false;
    if (!g.minimap.init(g.level, err)) return false;
    g.lights.init(g.level, g.seed);
    // 自动截图要的是"初始状态"的画面：关掉回身灯灭，免得镜头一路跳着走、把身后的灯都跳灭了
    if (opt.tour || opt.shot) g.lights.setDyingEnabled(false);
    return true;
}

// ----------------------------------------------------------------------------
// 走到出口：淡出之后调用。生成新的一层并重建关卡资源，然后由主循环淡入。
// ----------------------------------------------------------------------------
bool enterNextLevel(Game& g, const Options& opt, std::string* err)
{
    g.seed = g.fxRng.nextU64();
    bool generated = false;
    for (int attempt = 0; attempt < 200 && !generated; ++attempt) {
        std::string why;
        generated = g.level.generate(g.seed, &why);
        if (!generated) {
            std::printf("seed %llu rejected (%s), trying another\n", static_cast<unsigned long long>(g.seed), why.c_str());
            ++g.seed;
        }
    }
    if (!generated) {
        if (err) *err = "could not generate the next level";
        return false;
    }
    g.minimap.shutdown();
    g.renderer.shutdown();
    if (!buildLevelResources(g, opt, err)) return false;
    g.player.spawn(g.level);
    g.lastFloorH = g.player.eye().y - lvl::kEyeHeight;
    g.lastSteps = g.player.stepsTaken();
    g.flashOn = false;
    g.flashLevel = 0.0f;
    ++g.depth;
    std::printf("\n---- depth %d: seed %llu | %s | exit at (%.1f, %.1f) ----\n\n",
                g.depth, static_cast<unsigned long long>(g.seed), g.level.describe().c_str(),
                g.level.exitStand().x, g.level.exitStand().y);
    return true;
}

// ----------------------------------------------------------------------------
// 初始化
// ----------------------------------------------------------------------------
bool initGame(Game& g, const Options& opt, std::string* err)
{
    // ---- 窗口与 OpenGL 上下文 ----
    glfwSetErrorCallback([](int code, const char* desc) {
        std::printf("[GLFW] error %d: %s\n", code, desc ? desc : "");
    });
    if (!glfwInit()) {
        if (err) *err = "glfwInit failed";
        return false;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    g.window = glfwCreateWindow(opt.width, opt.height, "LowHorrorBackrooms", nullptr, nullptr);
    if (!g.window) {
        if (err) *err = "could not create the window (is OpenGL 3.3 available?)";
        glfwTerminate();
        return false;
    }
    glfwSetWindowUserPointer(g.window, &g);
    glfwSetCursorPosCallback(g.window, cursorPosCallback);
    glfwMakeContextCurrent(g.window);

    // GLAD：加载所有 OpenGL 3.3 core 函数指针
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
        if (err) *err = "gladLoadGLLoader failed";
        return false;
    }

    // 全屏：启动参数要求且不是无人值守截图模式时直接全屏（F11 也可随时切换）
    if (opt.fullscreen && !opt.tour && !opt.shot && !opt.bot && opt.maxFrames <= 0) {
        setFullscreen(g, true);
    }

    // ---- 切换工作目录到项目根目录：着色器文件在 <根目录>/shaders 下 ----
    if (!g.root.empty()) {
        std::error_code ec;
        fs::current_path(g.root, ec);
    }

    // 正常游玩时开垂直同步（画面平滑、不撕裂）；截图 / 巡游 / 机器人测试不需要等刷新
    const bool unattended = opt.tour || opt.bot || opt.shot || opt.maxFrames > 0;
    glfwSwapInterval((opt.noVsync || unattended) ? 0 : 1);
    glEnable(GL_MULTISAMPLE);

    // ---- 运行时生成的贴图：换层时沿用，所以只生成一次 ----
    const double t0 = glfwGetTime();
    g.textures = ptex::generateAll();
    if (!buildLevelResources(g, opt, err)) return false;
    const double tBuild = glfwGetTime() - t0;

    // ---- 音频：只有正常游玩时才出声（自动截图 / 机器人测试等无人值守模式保持安静） ----
    if (!opt.noSound && !unattended) {
        std::string audioErr;
        if (g.audio.init(&audioErr)) {
            std::printf("audio       : 22050 Hz mono 16-bit via winmm, synthesised at run time "
                        "(mains hum / footsteps / distant thumps)\n");
        } else {
            std::printf("audio       : unavailable (%s), continuing without sound\n", audioErr.c_str());
        }
    } else {
        std::printf("audio       : off (%s)\n", opt.noSound ? "--nosound" : "unattended mode");
    }

    // ---- 画面设置 ----
    g.settings.postEnabled = !opt.noPost;
    if (opt.fogMode >= 0 && opt.fogMode <= 2) g.settings.fogMode = opt.fogMode;
    if (opt.fogDensity > 0.0f) g.settings.fogDensity = opt.fogDensity;
    if (opt.exposure > 0.0f) g.settings.exposure = opt.exposure;
    g.mapVisible = !opt.hideMap;
    g.mapExploredOnly = !opt.mapFull;
    g.flashOn = opt.flash;

    // ---- 玩家 ----
    if (opt.place) {
        float h = 0.0f;
        if (!g.level.floorHeightAt(glm::vec2(opt.startPos.x, opt.startPos.z), &h)) {
            std::printf("warning: --pos is not on the floor, using the spawn point instead\n");
            g.player.spawn(g.level);
        } else {
            g.player.place(glm::vec3(opt.startPos.x, h + lvl::kEyeHeight, opt.startPos.z), opt.startYaw, opt.startPitch);
        }
    } else {
        g.player.spawn(g.level);
    }
    g.lastFloorH = g.player.eye().y - lvl::kEyeHeight;

    // ---- 鼠标 ----
    if (opt.tour || opt.bot || opt.shot) {
        setMouseCaptured(g, false);
    } else {
        setMouseCaptured(g, true);
        if (glfwRawMouseMotionSupported()) glfwSetInputMode(g.window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
    }

    std::printf("GL_RENDERER : %s\n", reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    std::printf("layout      : %s\n", g.level.describe().c_str());
    std::printf("mesh        : %zu vertices, %zu triangles, %d lamps\n",
                g.mesh.vertices.size(), g.mesh.indices.size() / 3, g.mesh.fixtures);
    std::printf("build time  : %.0f ms (textures + mesh + light grid)\n", tBuild * 1000.0);
    std::printf("exit sign   : %s", g.level.hasExit() ? "at (" : "not placed\n");
    if (g.level.hasExit()) {
        std::printf("%.1f, %.1f), facing (%.0f, %.0f)\n", g.level.exitCenter().x, g.level.exitCenter().z,
                    -g.level.exitNormal().x, -g.level.exitNormal().z);
    }
    return true;
}

void shutdownGame(Game& g)
{
    g.audio.shutdown();
    g.minimap.shutdown();
    g.renderer.shutdown();
    if (g.window) {
        glfwDestroyWindow(g.window);
        g.window = nullptr;
    }
    glfwTerminate();
}

// ----------------------------------------------------------------------------
// 每帧逻辑
// ----------------------------------------------------------------------------
void step(Game& g, float dt)
{
    g.time += dt;
    ++g.frame;
    g.lights.update(dt, float(g.time), g.player.eye(), g.player.camera().Front);
    g.lights.fillColorLevelRow(g.lightRow);
    g.lights.fillMapColors(g.mapColors);
    g.minimap.reveal(g.level, g.player.position());

    // 暗角：周围越暗压得越重，并且非常缓慢地"呼吸"（周期约 4.5 秒，幅度很小）
    float dark = smooth01((g.lights.nearestLitDistance() - 4.0f) / 10.0f);
    dark *= 1.0f - 0.6f * g.flashLevel;                 // 开着手电筒时没那么压抑
    g.settings.vignette = g.vignetteBase + 0.28f * dark + 0.07f * dark * float(std::sin(g.time * 1.4));
    g.grainFrame = float(int(g.time * 12.0));                       // 颗粒每秒换 12 次

    // ---- 过场：开场从黑淡入；找到出口后 淡出 -> 换一层 -> 再淡入 ----
    g.fadeTime += dt;
    if (g.transition == 0) {
        g.settings.fade = smooth01(g.fadeTime / 1.5f);
    } else if (g.transition == 1) {
        g.settings.fade = 1.0f - smooth01(g.fadeTime / 2.2f);
        if (g.fadeTime >= 2.2f) {
            std::string err;
            if (!enterNextLevel(g, *g.opt, &err)) {
                std::printf("ERROR: could not build the next level (%s)\n", err.c_str());
                g.quit = true;
            }
            g.transition = 2;
            g.fadeTime = 0.0f;
        }
    } else {
        g.settings.fade = smooth01(g.fadeTime / 1.8f);
        if (g.fadeTime >= 1.8f) g.transition = 0;
    }

    // ---- 补充内容 S3：走到出口标志前，进入下一层 ----
    if (g.transition == 0 && g.level.hasExit() && !g.opt->tour && !g.opt->shot) {
        const glm::vec2 toExit = g.player.position() - g.level.exitStand();
        if (glm::dot(toExit, toExit) < 1.2f * 1.2f) {
            g.transition = 1;
            g.fadeTime = 0.0f;
            g.statusText = "EXIT found";
            std::printf("exit reached: depth %d done (walked %.1f m), generating the next level...\n",
                        g.depth, g.player.distanceWalked());
        }
    }

    // ---- 补充内容 S2：手电筒的电量与输出强度 ----
    if (g.flashOn) {
        g.flashBattery = std::max(0.0f, g.flashBattery - dt / 75.0f);          // 开着：约 75 秒用完
        if (g.flashBattery <= 0.0f) {
            g.flashOn = false;
            g.flashLocked = true;
            g.statusText = "手电没电了";
        }
    } else {
        g.flashBattery = std::min(1.0f, g.flashBattery + dt / 40.0f);          // 关着：约 40 秒充满
        if (g.flashLocked && g.flashBattery >= 0.15f) g.flashLocked = false;   // 充到 15% 才能再打开
    }
    float flashTarget = 0.0f;
    if (g.flashOn) {
        flashTarget = 0.35f + 0.65f * std::sqrt(g.flashBattery);               // 电量越低光越暗
        if (g.flashBattery < 0.20f) {                                           // 电量很低时光不稳定
            flashTarget *= 0.78f + 0.22f * float(std::sin(g.time * 23.0)) * float(std::sin(g.time * 7.3f + 1.0));
        }
    }
    g.flashLevel += (flashTarget - g.flashLevel) * (1.0f - std::exp(-dt / 0.06f));

    // ---- 补充内容 S1：把场景状态交给音频系统 ----
    {
        // 电流嗡鸣：附近有亮着的灯就有一点底噪，故障闪烁的灯越多越响，熄灭区里几乎听不见
        const float litNear = 1.0f - smooth01((g.lights.nearestLitDistance() - 2.0f) / 8.0f);
        const float hum = std::min(1.0f, 0.22f * litNear + 0.95f * g.lights.buzz());
        g.audio.update(dt, hum, dark);
        const int steps = g.player.stepsTaken();
        if (steps != g.lastSteps) {
            if (steps > g.lastSteps && g.audio.ready()) {
                g.audio.footstep(g.player.speed() > 3.2f ? 1.0f : 0.6f);       // 奔跑时更响
            }
            g.lastSteps = steps;
        }
        // 每隔几秒在控制台打印一次音频状态（音效没法截图，用日志留证据）
        g.audioLogTimer += dt;
        if (g.audioLogTimer >= 5.0 && g.audio.ready()) {
            g.audioLogTimer = 0.0;
            std::printf("[audio] hum=%.0f%% footsteps=%d thumps=%d %s\n",
                        hum * 100.0f, g.audio.stepsPlayed(), g.audio.thumpsPlayed(),
                        g.audio.muted() ? "(muted)" : "");
        }
    }

    // ---- 校验：玩家必须始终站在合法的位置上 ----
    const glm::vec2 p = g.player.position();
    float h = 0.0f;
    glm::ivec2 c = g.level.worldToCell(p);
    const bool onFloor = g.level.walkable(c.x, c.y) && g.level.floorHeightAt(p, &h) && std::isfinite(h);
    const float wallDist = g.level.distanceToWall(p);
    g.minWallDist = std::min(g.minWallDist, wallDist);
    if (!onFloor || wallDist < g.player.radius() - 1.0e-3f) ++g.invalidFrames;
    if (onFloor) {
        g.maxFloorJump = std::max(g.maxFloorJump, std::fabs(h - g.lastFloorH));
        g.lastFloorH = h;
    }
}

// ----------------------------------------------------------------------------
// 输入
// ----------------------------------------------------------------------------
struct MoveInput
{
    int  forward = 0;
    int  strafe  = 0;
    bool run = false;
};

// 按 F2 后记录要保存的路径，render() 画完当前帧后写盘
fs::path renderRequestScreenshot;

bool keyPressed(Game& g, int key)
{
    const bool down = glfwGetKey(g.window, key) == GLFW_PRESS;
    const bool was = g.keysWereDown[key];
    g.keysWereDown[key] = down;
    return down && !was;
}

MoveInput handleInput(Game& g, const Options& opt, float dt)
{
    MoveInput in;
    if (opt.tour || opt.shot) return in;

    if (opt.bot) {
        // 机器人：一直往前走，撞墙或走够时间就随机转 90 度的倍数。
        // 走的是和真人完全相同的移动 / 碰撞代码。
        g.botTimer -= dt;
        if (g.player.blocked() || g.botTimer <= 0.0f) {
            const int quarter = g.botRng.nextInt(4) - 1;     // -90 / 0 / +90 / 180 度
            g.player.camera().Yaw += 90.0f * float(quarter);
            g.botTimer = g.botRng.range(1.2f, 4.0f);
            if (g.player.blocked()) g.botTimer = std::min(g.botTimer, 0.6f);
        }
        in.forward = 1;
        in.run = false;
        return in;
    }

    // ---- 键盘：WASD 移动（方向键同样可用）----
    if (glfwGetKey(g.window, GLFW_KEY_W) == GLFW_PRESS || glfwGetKey(g.window, GLFW_KEY_UP) == GLFW_PRESS) ++in.forward;
    if (glfwGetKey(g.window, GLFW_KEY_S) == GLFW_PRESS || glfwGetKey(g.window, GLFW_KEY_DOWN) == GLFW_PRESS) --in.forward;
    if (glfwGetKey(g.window, GLFW_KEY_D) == GLFW_PRESS || glfwGetKey(g.window, GLFW_KEY_RIGHT) == GLFW_PRESS) ++in.strafe;
    if (glfwGetKey(g.window, GLFW_KEY_A) == GLFW_PRESS || glfwGetKey(g.window, GLFW_KEY_LEFT) == GLFW_PRESS) --in.strafe;
    in.run = glfwGetKey(g.window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(g.window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;

    // ---- 跳跃：空格。只改变视角高度（无人物建模/动画），落地前再按无效 ----
    if (keyPressed(g, GLFW_KEY_SPACE)) {
        g.player.tryJump();
    }

    // ---- 鼠标视角 ----
    if (g.mouseCaptured && (g.mouseDX != 0.0 || g.mouseDY != 0.0)) {
        // 屏幕 y 向下为正，而抬头是 pitch 增大，所以 y 取负
        g.player.look(float(g.mouseDX), float(-g.mouseDY));
        g.mouseDX = g.mouseDY = 0.0;
    }

    // ---- Esc：先松开鼠标；松开状态下再按一次退出 ----
    if (keyPressed(g, GLFW_KEY_ESCAPE)) {
        if (g.mouseCaptured) {
            setMouseCaptured(g, false);
        } else {
            g.quit = true;
        }
    }
    // ---- Tab：显示 / 隐藏小地图 ----
    if (keyPressed(g, GLFW_KEY_TAB)) {
        g.mapVisible = !g.mapVisible;
        g.statusText = g.mapVisible ? "" : "map hidden";
    }
    // ---- F11：全屏 / 窗口切换 ----
    if (keyPressed(g, GLFW_KEY_F11)) {
        setFullscreen(g, !g.isFullscreen);
    }
    // ---- F2：截图 ----
    if (keyPressed(g, GLFW_KEY_F2)) {
        const fs::path dir = fs::path("screenshots");
        std::error_code ec;
        fs::create_directories(dir, ec);
        const fs::path path = dir / ("screenshot_" + timeStamp() + ".png");
        renderRequestScreenshot = path;
    }

    // ================= 补充内容 =================
    // ---- S2 应急手电筒（F）。电量耗尽后被锁定，充到 15% 以上才能再打开 ----
    if (keyPressed(g, GLFW_KEY_F)) {
        if (g.flashOn) {
            g.flashOn = false;
            g.statusText.clear();
        } else if (g.flashLocked) {
            g.statusText = "手电电量不足，先充一会儿电";
        } else {
            g.flashOn = true;
            g.statusText.clear();
        }
    }
    // ---- S4 小地图：仅已探索 / 全图（M）----
    if (keyPressed(g, GLFW_KEY_M)) g.mapExploredOnly = !g.mapExploredOnly;
    // ---- S5 雾：1 指数平方雾 / 2 指数雾 / 3 线性雾 ----
    if (keyPressed(g, GLFW_KEY_1)) g.settings.fogMode = 0;
    if (keyPressed(g, GLFW_KEY_2)) g.settings.fogMode = 1;
    if (keyPressed(g, GLFW_KEY_3)) g.settings.fogMode = 2;
    // ---- S5 曝光：[ 降低，] 提高 ----
    if (keyPressed(g, GLFW_KEY_LEFT_BRACKET))  g.settings.exposure = std::max(0.3f, g.settings.exposure - 0.1f);
    if (keyPressed(g, GLFW_KEY_RIGHT_BRACKET)) g.settings.exposure = std::min(2.5f, g.settings.exposure + 0.1f);
    // ---- S5 后期处理开关（P）----
    if (keyPressed(g, GLFW_KEY_P)) {
        g.settings.postEnabled = !g.settings.postEnabled;
        g.statusText = g.settings.postEnabled ? "" : "后期处理 关";
    }
    // ---- S5 静音（N）----
    if (keyPressed(g, GLFW_KEY_N)) {
        g.audio.setMuted(!g.audio.muted());
        g.statusText = g.audio.muted() ? "静音" : "";
    }
    // ---- 按键说明（H）----
    if (keyPressed(g, GLFW_KEY_H)) printUsage();
    // 松开鼠标时点一下窗口就重新捕获
    if (!g.mouseCaptured && glfwGetMouseButton(g.window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS) {
        setMouseCaptured(g, true);
    }
    return in;
}

// ----------------------------------------------------------------------------
// 渲染一帧
// ----------------------------------------------------------------------------
void render(Game& g)
{
    glfwGetFramebufferSize(g.window, &g.fbW, &g.fbH);
    g.renderer.resize(g.fbW, g.fbH);
    g.renderer.uploadLightLevels(g.lightRow, g.lights.count());

    // 课程提供的 Camera::GetViewMatrix() 不是 const 成员函数，这里取可写引用
    Camera& cam = g.player.camera();
    const glm::mat4 view = cam.GetViewMatrix();
    const glm::mat4 proj = glm::perspective(glm::radians(cam.Zoom),
                                            float(std::max(1, g.fbW)) / float(std::max(1, g.fbH)), 0.05f, 220.0f);
    // 手电筒从相机位置沿视线方向照出去；g.flashLevel 是 0..1 的强度（由电量决定）
    g.renderer.drawScene(view, proj, cam.Position, cam.Position, cam.Front, g.flashLevel,
                         float(g.time), g.settings);
    g.renderer.drawPost(g.grainFrame, g.settings);

    // 小地图画在最后：不受暗角和颗粒影响，保持清晰
    if (g.mapVisible) {
        g.minimap.draw(g.fbW, g.fbH, g.player.position(), cam.Yaw, g.mapColors, g.mapExploredOnly);
    }

    if (!renderRequestScreenshot.empty()) {
        const bool ok = saveFramebufferPng(renderRequestScreenshot, g.fbW, g.fbH);
        std::printf("screenshot %s: %s\n", ok ? "saved" : "FAILED", renderRequestScreenshot.u8string().c_str());
        renderRequestScreenshot.clear();
    }
}

// ----------------------------------------------------------------------------
// 标题栏：FPS 与相机坐标，每 0.5 秒刷新一次
// ----------------------------------------------------------------------------
void updateTitle(Game& g, double now)
{
    ++g.titleFrames;
    const double elapsed = now - g.titleTimer;
    if (elapsed < 0.5) return;
    const double fps = double(g.titleFrames) / std::max(1.0e-6, elapsed);
    g.titleFrames = 0;
    g.titleTimer = now;

    const glm::vec3 p = g.player.eye();
    // 补充内容的信息也放在标题栏里：层数、手电筒电量、小地图模式与探索进度、雾模式
    const char* fogName = (g.settings.fogMode == 2) ? "线性雾" : (g.settings.fogMode == 1) ? "指数雾" : "指数平方雾";
    const int exploredPct = g.level.stats().floorCells > 0
                          ? g.minimap.exploredCells() * 100 / g.level.stats().floorCells : 0;
    char title[1536];
    std::snprintf(title, sizeof(title),
                  "LowHorrorBackrooms | FPS: %.1f | Pos: (%.2f, %.2f, %.2f) | Depth %d | 手电 %s %3.0f%% | "
                  "地图 %s %d%% | %s | Seed: %llu%s%s",
                  fps, p.x, p.y, p.z, g.depth, g.flashOn ? "开" : "关", g.flashBattery * 100.0f,
                  g.mapExploredOnly ? "探索" : "全图", exploredPct, fogName,
                  static_cast<unsigned long long>(g.seed),
                  g.statusText.empty() ? "" : " | ", g.statusText.c_str());
    glfwSetWindowTitle(g.window, title);
}

// ----------------------------------------------------------------------------
// 巡游截图：在每个有代表性的位置各拍几张
// ----------------------------------------------------------------------------
int runTour(Game& g, const Options& opt)
{
    std::error_code ec;
    fs::create_directories(fs::path(opt.tourDir), ec);
    g.time = 4.0;                          // 跳过开场淡入
    g.fadeTime = 100.0;                      // 淡入早已结束
    const std::vector<lvl::Poi> pois = g.level.allPois();
    int index = 0;
    for (int kind = 0; kind < lvl::Poi::kCount; ++kind) {
        int taken = 0;
        for (const lvl::Poi& p : pois) {
            if (p.kind != kind || taken >= 2) continue;
            g.player.place(p.pos, p.yaw, p.pitch);
            for (int warm = 0; warm < 40; ++warm) step(g, 1.0f / 60.0f);   // 让灯光状态稳定下来
            render(g);
            char name[96];
            std::snprintf(name, sizeof(name), "shot_%02d_%s", ++index, p.name.c_str());
            const fs::path path = fs::path(opt.tourDir) / (std::string(name) + ".png");
            const bool ok = saveFramebufferPng(path, g.fbW, g.fbH);
            // 同时打印这个取景点的位姿，方便用 --pos 精确复现同一视角
            std::printf("%-28s %s   pos=(%.2f, %.2f, %.2f) yaw=%.1f pitch=%.1f\n", name, ok ? "saved" : "FAILED",
                        p.pos.x, p.pos.y, p.pos.z, p.yaw, p.pitch);
            ++taken;
        }
    }
    std::printf("tour finished: %d screenshots in %s\n", index, fs::absolute(fs::path(opt.tourDir)).u8string().c_str());
    return 0;
}

} // namespace

// ============================================================================
// 主入口
// ============================================================================
int appMain(int argc, char** argv)
{
    // ---- 不需要显卡的命令 ----
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--selftest")) {
            int n = 200;
            if (i + 1 < argc && argv[i + 1][0] != '-') n = std::atoi(argv[++i]);
            std::string report;
            const int rc = runLevelSelfTest(n, 1, &report);
            std::printf("%s\n", report.c_str());
            return rc;
        }
        if (!std::strcmp(argv[i], "--dumptextures")) {
            std::filesystem::path dir = "texdump";
            if (i + 1 < argc && argv[i + 1][0] != '-') dir = std::filesystem::path(argv[++i]);
            std::filesystem::create_directories(dir);
            const ptex::TextureSet set = ptex::generateAll();
            struct Item { const char* name; const ptex::Image* img; };
            const Item items[] = {
                { "wallpaper", &set.wallpaper }, { "carpet", &set.carpet },
                { "ceiling", &set.ceiling }, { "lightpanel", &set.lightPanel },
                { "exitsign", &set.exitSign }, { "halo", &set.halo },
            };
            for (const Item& it : items) {
                const bool ok = savePng(dir / (std::string(it.name) + ".png"), it.img->rgba.data(), it.img->width, it.img->height);
                std::printf("%-12s %dx%d  %s\n", it.name, it.img->width, it.img->height, ok ? "saved" : "FAILED");
            }
            return 0;
        }
        if (!std::strcmp(argv[i], "--dumpaudio") && i + 1 < argc) {
            // 离线合成一段音频存成 WAV（不打开声卡），同时打印各种声音的电平
            std::printf("%s\n", AudioSystem::offlineDemo(argv[++i]).c_str());
            return 0;
        }
        if (!std::strcmp(argv[i], "--losdbg") && i + 5 < argc) {
            // 调试：打印一条视线依次经过的格子，以及每次跨格时那条边通不通
            lvl::Level L;
            std::string err;
            L.generate(uint64_t(std::strtoull(argv[++i], nullptr, 10)), &err, false);
            // 注意：分开赋值。同一个表达式里连写多个 ++i 时，求值顺序是由编译器决定的
            const float ax = float(std::atof(argv[++i]));
            const float az = float(std::atof(argv[++i]));
            const float bx = float(std::atof(argv[++i]));
            const float bz = float(std::atof(argv[++i]));
            const glm::vec2 a(ax, az);
            const glm::vec2 b(bx, bz);
            std::printf("lineOfSight = %s\n", L.lineOfSight(a, b) ? "visible" : "blocked");
            glm::ivec2 c = L.worldToCell(a);
            const glm::vec2 d = b - a;
            const int steps = int(glm::length(d) / 0.001f) + 1;
            for (int k = 1; k <= steps; ++k) {
                const glm::vec2 p = a + d * (float(k) / float(steps));
                const glm::ivec2 nc = L.worldToCell(p);
                if (nc == c) continue;
                const int dx = nc.x - c.x, dz = nc.y - c.y;
                for (int dir = 0; dir < 4; ++dir) {
                    if (lvl::kDirX[dir] == dx && lvl::kDirZ[dir] == dz && (dx != 0 || dz != 0)) {
                        std::printf("  at (%.4f, %.4f): (%d,%d) -> (%d,%d)  open=%d\n", p.x, p.y, c.x, c.y, nc.x, nc.y,
                                    L.isOpen(c.x, c.y, dir) ? 1 : 0);
                    }
                }
                if (dx != 0 && dz != 0) std::printf("  at (%.4f, %.4f): diagonal (%d,%d) -> (%d,%d)\n", p.x, p.y, c.x, c.y, nc.x, nc.y);
                c = nc;
            }
            return 0;
        }
        if (!std::strcmp(argv[i], "--griddbg") && i + 3 < argc) {
            // 调试：打印某个位置（世界 XZ）处光照网格里记录的灯、可见性和间接光
            lvl::Level L;
            std::string err;
            L.generate(uint64_t(std::strtoull(argv[++i], nullptr, 10)), &err, false);
            const float px = float(std::atof(argv[++i]));
            const float pz = float(std::atof(argv[++i]));
            std::vector<uint8_t> idx, vis, ind;
            L.buildLightGrid(idx, vis, ind);
            const int n = lvl::kGrid * lvl::kSub;
            const float cell = lvl::kCell / float(lvl::kSub);
            const int tx = int(std::floor((px + lvl::kHalf) / cell));
            const int ty = int(std::floor((pz + lvl::kHalf) / cell));
            const glm::vec2 p = glm::vec2(-lvl::kHalf + (float(tx) + 0.5f) * cell, -lvl::kHalf + (float(ty) + 0.5f) * cell);
            std::printf("texel (%d, %d) centred at (%.3f, %.3f)\n", tx, ty, p.x, p.y);
            for (int s = 0; s < lvl::kLightSlots; ++s) {
                const size_t o = (size_t(s) * size_t(n) + size_t(ty)) * size_t(n) + size_t(tx);
                if (idx[o] == 255) { std::printf("  slot %d : empty\n", s); continue; }
                const lvl::Light& lamp = L.lights()[idx[o]];
                std::printf("  slot %d : lamp %3d  mood=%s pos=(%.2f, %.2f, %.2f) vis=%3d ind=%3d  LOS centre=%d\n", s, idx[o],
                            lvl::moodName(lvl::Mood(lamp.mood)), lamp.pos.x, lamp.pos.y, lamp.pos.z, vis[o], ind[o],
                            L.lineOfSight(p, glm::vec2(lamp.pos.x, lamp.pos.z)) ? 1 : 0);
            }
            // 周围格子的俯视图（每格 2 米，x 向右、z 向下）：@ 查询点所在的格，. 地面，# 实体
            const glm::ivec2 pc = L.worldToCell(glm::vec2(px, pz));
            std::printf("cells around cell (%d, %d):  . floor   # solid   @ here\n", pc.x, pc.y);
            for (int dz = -6; dz <= 6; ++dz) {
                std::printf("  z=%6.0f ", float(pc.y + dz) * lvl::kCell);
                for (int dx = -10; dx <= 10; ++dx) {
                    const int cx = pc.x + dx, cz = pc.y + dz;
                    const char ch = (dx == 0 && dz == 0) ? '@' : (L.walkable(cx, cz) ? '.' : '#');
                    std::printf("%c", ch);
                }
                std::printf("\n");
            }
            std::printf("           ");
            for (int dx = -10; dx <= 10; dx += 5) std::printf("x=%-7.0f", float(pc.x + dx) * lvl::kCell);
            std::printf("\n");
            return 0;
        }
        if (!std::strcmp(argv[i], "--map") && i + 1 < argc) {
            lvl::Level L;
            std::string err;
            // 调试模式：即使校验不通过也照样生成并打印
            L.generate(uint64_t(std::strtoull(argv[++i], nullptr, 10)), &err, false);
            std::printf("%s\n", L.describe().c_str());
            if (!err.empty()) std::printf("validation: %s\n", err.c_str());
            for (const glm::ivec2& c : L.unreachableCells()) {
                std::printf("  UNREACHABLE cell(%d,%d)\n", c.x, c.y);
            }
            std::printf("%s", levelAsciiMap(L).c_str());
            return 0;
        }
    }

    const Options opt = parseOptions(argc, argv);
    std::srand(unsigned(std::time(nullptr)));

    Game g;
    g.opt = &opt;
    g.root = findProjectRoot();
    if (g.root.empty()) {
        std::printf("ERROR: cannot find the project root (shaders/scene.vert). "
                    "Run the program from the project folder.\n");
        return 2;
    }

    // ---- 生成关卡：绝大多数种子一次成功，失败就换下一个种子 ----
    g.seed = opt.seedGiven ? opt.seed : makeRandomSeed();
    {
        bool ok = false;
        for (int attempt = 0; attempt < 200 && !ok; ++attempt) {
            std::string err;
            ok = g.level.generate(g.seed, &err);
            if (!ok) {
                std::printf("seed %llu rejected (%s), trying another\n", static_cast<unsigned long long>(g.seed), err.c_str());
                ++g.seed;
            }
        }
        if (!ok) {
            std::printf("ERROR: could not generate a valid layout\n");
            return 3;
        }
    }

    std::string err;
    if (!initGame(g, opt, &err)) {
        std::printf("ERROR: %s\n", err.c_str());
        shutdownGame(g);
        return 4;
    }

    if (opt.tour) {
        const int rc = runTour(g, opt);
        shutdownGame(g);
        return rc;
    }

    // ---- 控制说明 ----
    printUsage();
    std::printf("  seed          : %llu    depth : %d\n\n", static_cast<unsigned long long>(g.seed), g.depth);

    // ---- 主循环 ----
    double last = glfwGetTime();
    g.titleTimer = last;
    double shotTimer = 0.0;
    double profLogic = 0.0, profRender = 0.0, profSwap = 0.0;
    while (!g.quit && !glfwWindowShouldClose(g.window)) {
        double now = glfwGetTime();
        float dt = float(now - last);
        last = now;
        if (dt > 0.05f) dt = 0.05f;            // 卡顿时不要一步走太远
        if (dt <= 0.0f) dt = 1.0e-4f;

        const MoveInput in = handleInput(g, opt, dt);
        g.player.update(g.level, dt, in.forward, in.strafe, in.run);
        step(g, dt);
        if (opt.profile) { glFinish(); now = glfwGetTime(); }
        const double tLogic = now;

        render(g);
        if (opt.profile) { glFinish(); now = glfwGetTime(); }
        const double tRender = now;

        if (opt.shot) {
            // 画面稳定（开场淡入结束、灯光状态收敛）之后再截图
            shotTimer += dt;
            if (g.time >= 4.0f && shotTimer > 0.5f) {
                const bool ok = saveFramebufferPng(fs::path(opt.shotPath), g.fbW, g.fbH);
                std::printf("screenshot %s: %s\n", ok ? "saved" : "FAILED", opt.shotPath.c_str());
                break;
            }
        }
        if (opt.bot && g.time >= opt.botSeconds) break;
        if (opt.maxFrames > 0 && g.frame >= opt.maxFrames) break;

        glfwSwapBuffers(g.window);
        glfwPollEvents();
        if (opt.profile) {
            const double tEnd = glfwGetTime();
            profLogic += tLogic - last;         // last 仍是这一帧开始的时间
            profRender += tRender - tLogic;
            profSwap += tEnd - tRender;
        }
        updateTitle(g, glfwGetTime());
    }

    // ---- 结束：输出运行统计 ----
    if (opt.profile && g.frame > 0) {
        std::printf("profile: %.2f ms/frame logic, %.2f ms/frame render (incl. GPU wait), %.2f ms/frame swap/poll\n",
                    profLogic * 1000.0 / g.frame, profRender * 1000.0 / g.frame, profSwap * 1000.0 / g.frame);
    }
    const glm::vec3 p = g.player.eye();
    std::printf("frames=%d time=%.1fs walked=%.1fm end=(%.2f, %.2f, %.2f)\n",
                g.frame, g.time, g.player.distanceWalked(), p.x, p.y, p.z);
    std::printf("collision check: invalid frames=%d, closest distance to a wall=%.3fm (radius %.2fm), "
                "largest floor height change between frames=%.3fm\n",
                g.invalidFrames, g.minWallDist, g.player.radius(), g.maxFloorJump);

    shutdownGame(g);
    if (g.invalidFrames > 0) {
        std::printf("RESULT: FAILED (the player was in an invalid position in %d frames)\n", g.invalidFrames);
        return 1;
    }
    std::printf("RESULT: OK\n");
    return 0;
}
