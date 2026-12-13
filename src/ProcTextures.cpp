#include "ProcTextures.h"

#include <algorithm>
#include <cmath>

namespace ptex {

namespace {

constexpr int kSize = 512;       // 材质贴图分辨率（对应 2m x 2m）
constexpr int kHaloSize = 128;

inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float smoothstep(float a, float b, float x)
{
    const float t = clamp01((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
inline float mix(float a, float b, float t) { return a + (b - a) * t; }

// ---- 哈希与噪声 ----------------------------------------------------------
inline uint32_t hashU32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

// 整数格点 -> [0,1) 的哈希随机
inline float hash2i(int x, int y, uint32_t seed)
{
    return float(hashU32(uint32_t(x) * 0x1f1f1f1fU ^ uint32_t(y) * 0x5f356495U ^ seed)) * (1.0f / 4294967295.0f);
}

inline int wrap(int i, int period)
{
    const int m = i % period;
    return m < 0 ? m + period : m;
}

// 周期性值噪声：格点上的随机值做平滑插值。
// x、y 以"格"为单位；periodX/periodY 是一个贴图边长内的格数，因此结果可以无缝平铺。
float vnoise(float x, float y, int periodX, int periodY, uint32_t seed)
{
    const int ix = int(std::floor(x));
    const int iy = int(std::floor(y));
    float fx = x - float(ix);
    float fy = y - float(iy);
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    const int x0 = wrap(ix, periodX),     x1 = wrap(ix + 1, periodX);
    const int y0 = wrap(iy, periodY),     y1 = wrap(iy + 1, periodY);
    const float a = hash2i(x0, y0, seed), b = hash2i(x1, y0, seed);
    const float c = hash2i(x0, y1, seed), d = hash2i(x1, y1, seed);
    const float top = a + (b - a) * fx;
    const float bot = c + (d - c) * fx;
    return top + (bot - top) * fy;
}

// 分形噪声：每个倍频程频率翻倍、周期也翻倍，整体仍然无缝平铺
float fbm(float u, float v, int basePeriod, int octaves, uint32_t seed)
{
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    float x = u * float(basePeriod), y = v * float(basePeriod);
    int p = basePeriod;
    for (int o = 0; o < octaves; ++o) {
        sum += amp * vnoise(x, y, p, p, seed + uint32_t(o) * 101u);
        norm += amp;
        x *= 2.0f;
        y *= 2.0f;
        p *= 2;
        amp *= 0.5f;
    }
    return sum / norm;
}

void alloc(Image& img, int size)
{
    img.width = size;
    img.height = size;
    img.rgba.assign(size_t(size) * size * 4, 255);
}

// ----------------------------------------------------------------------------
// 墙纸：后室标志性的单黄色，竖条纹 + 纸纹 + 陈旧斑驳
// ----------------------------------------------------------------------------
void makeWallpaper(Image& img, uint32_t seed)
{
    alloc(img, kSize);
    const float base[3] = { 0.855f, 0.790f, 0.470f };   // sRGB
    const float aged[3] = { 0.720f, 0.650f, 0.350f };
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float u = (float(x) + 0.5f) / float(kSize);
            const float v = (float(y) + 0.5f) / float(kSize);

            // 竖条纹：2m 内 40 条，每条 5cm，相邻两条明暗交替
            const float sp = u * 40.0f;
            const float sf = sp - std::floor(sp);
            const float tone = (int(sp) & 1) ? 1.0f : 0.935f;
            // 条纹分界处的一条细深线
            const float edgeDist = std::min(sf, 1.0f - sf);
            const float line = 1.0f - 0.10f * (1.0f - smoothstep(0.0f, 0.035f, edgeDist));

            // 纸纹（高频哈希）、竖向拉长的纤维丝、低频陈旧斑驳
            const float grain  = hash2i(x, y, seed) - 0.5f;
            const float fibre  = vnoise(u * 96.0f, v * 10.0f, 96, 10, seed + 11u) - 0.5f;
            const float age    = fbm(u, v, 6, 4, seed + 7u);
            const float blotch = smoothstep(0.56f, 0.74f, age);

            float t = tone * line;
            t *= 0.95f + 0.10f * age;
            t *= 1.0f + 0.035f * grain;
            t *= 1.0f + 0.05f * fibre;

            uint8_t* px = img.at(x, y);
            for (int c = 0; c < 3; ++c) {
                px[c] = uint8_t(255.0f * clamp01(mix(base[c] * t, aged[c] * (0.92f + 0.16f * age), blotch * 0.75f)));
            }
            // 粗糙度：整体哑光，陈旧斑块处略微光滑
            px[3] = uint8_t(255.0f * clamp01(0.90f - 0.12f * blotch + 0.03f * grain));
        }
    }
}

// ----------------------------------------------------------------------------
// 地毯：发黄的短绒地毯，带潮湿的深色水渍
// ----------------------------------------------------------------------------
void makeCarpet(Image& img, uint32_t seed)
{
    alloc(img, kSize);
    const float base[3] = { 0.640f, 0.575f, 0.320f };
    const float dark[3] = { 0.500f, 0.440f, 0.230f };
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float u = (float(x) + 0.5f) / float(kSize);
            const float v = (float(y) + 0.5f) / float(kSize);

            const float fibreA = vnoise(u * 256.0f, v * 256.0f, 256, 256, seed + 1u);   // 约 8mm 的绒面颗粒
            const float fibreB = vnoise(u * 112.0f, v * 112.0f, 112, 112, seed + 2u);   // 约 1.8cm 的绒毛团
            const float mottle = fbm(u + 0.21f, v + 0.63f, 16, 3, seed + 6u);          // 十几厘米的深浅斑驳
            const float patch  = fbm(u, v, 4, 4, seed + 4u);                           // 半米尺度的潮渍
            const float wear   = fbm(u + 0.37f, v + 0.11f, 6, 3, seed + 5u);            // 踩踏磨损的不均匀
            const float white  = hash2i(x, y, seed + 3u) - 0.5f;                        // 单像素噪点
            const float wet    = smoothstep(0.60f, 0.80f, patch);

            const float t = 1.0f + 0.22f * (fibreA - 0.5f) + 0.16f * (fibreB - 0.5f)
                          + 0.14f * (mottle - 0.5f) + 0.10f * (wear - 0.5f) + 0.10f * white;

            uint8_t* px = img.at(x, y);
            for (int c = 0; c < 3; ++c) {
                const float dry = base[c] * t;
                const float wetc = dark[c] * (0.90f + 0.20f * fibreB);
                px[c] = uint8_t(255.0f * clamp01(mix(dry, wetc, wet)));
            }
            // 潮湿处略带反光
            px[3] = uint8_t(255.0f * clamp01(0.96f - 0.30f * wet));
        }
    }
}

// ----------------------------------------------------------------------------
// 吊顶：2 x 2 块 1m 的矿棉板，T 型龙骨，板面有凹坑、裂缝和黄渍
// ----------------------------------------------------------------------------
void makeCeiling(Image& img, uint32_t seed)
{
    alloc(img, kSize);
    const float tile[3] = { 0.845f, 0.825f, 0.750f };
    const float bar[3]  = { 0.560f, 0.560f, 0.530f };
    const float halfTile = float(kSize) * 0.5f;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float u = (float(x) + 0.5f) / float(kSize);
            const float v = (float(y) + 0.5f) / float(kSize);

            const float tu = u * 2.0f, tv = v * 2.0f;
            const float fu = tu - std::floor(tu), fv = tv - std::floor(tv);
            const float du = std::min(fu, 1.0f - fu) * halfTile;   // 到最近板边的像素距离
            const float dv = std::min(fv, 1.0f - fv) * halfTile;
            const float d  = std::min(du, dv);

            const float speck    = hash2i(x, y, seed);
            const float pores    = vnoise(u * 300.0f, v * 300.0f, 300, 300, seed + 1u);
            const float fissure  = vnoise(u * 70.0f,  v * 70.0f,  70,  70,  seed + 2u);
            const float yellowing = fbm(u, v, 4, 3, seed + 3u);

            float t = 0.90f + 0.14f * yellowing;
            t *= 1.0f - 0.16f * smoothstep(0.62f, 0.80f, pores);
            t *= 1.0f - 0.10f * smoothstep(0.70f, 0.82f, fissure);
            if (speck > 0.86f) t *= 0.86f;

            // 龙骨：板边 5px 宽的浅灰漆面，靠边一圈略微压暗（不再加细高光条，免得远看像一道亮缝）
            const float isBar = 1.0f - smoothstep(4.0f, 6.0f, d);
            const float edgeDark = 0.10f * (1.0f - smoothstep(0.0f, 1.5f, d));

            uint8_t* px = img.at(x, y);
            for (int c = 0; c < 3; ++c) {
                px[c] = uint8_t(255.0f * clamp01(mix(tile[c] * t, bar[c] * (1.0f - edgeDark), isBar)));
            }
            px[3] = uint8_t(255.0f * mix(0.92f, 0.70f, isBar));
        }
    }
}

// ----------------------------------------------------------------------------
// 荧光灯灯板：棱镜扩散板、两根灯管的亮带、发黄老化的边缘、几只小虫的影子
// ----------------------------------------------------------------------------
void makeLightPanel(Image& img, uint32_t seed)
{
    alloc(img, kSize);
    const float base[3] = { 0.965f, 0.955f, 0.900f };
    const float aged[3] = { 0.800f, 0.735f, 0.520f };
    // 小虫的位置（相对灯板的 uv）
    const float bugs[3][2] = { { 0.22f, 0.86f }, { 0.61f, 0.91f }, { 0.78f, 0.83f } };
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float u = (float(x) + 0.5f) / float(kSize);
            const float v = (float(y) + 0.5f) / float(kSize);

            // 棱镜扩散板的细网格
            const float gx = std::fabs((u * 24.0f) - std::floor(u * 24.0f) - 0.5f);
            const float gy = std::fabs((v * 24.0f) - std::floor(v * 24.0f) - 0.5f);
            const float grid = (std::max(gx, gy) > 0.40f) ? 0.93f : 1.0f;

            // 两根灯管沿长边方向（u 轴）的亮度带
            const float t1 = (v - 0.30f) / 0.07f;
            const float t2 = (v - 0.70f) / 0.07f;
            const float tube = 0.05f * (std::exp(-t1 * t1) + std::exp(-t2 * t2));

            // 中心亮、四角暗
            const float dx = (u - 0.5f) * 2.0f, dy = (v - 0.5f) * 2.0f;
            const float radial = 1.04f - 0.06f * (dx * dx + dy * dy);

            // 边缘发黄老化
            const float edge = smoothstep(0.38f, 0.50f, std::max(std::fabs(u - 0.5f), std::fabs(v - 0.5f)));
            const float age  = fbm(u, v, 4, 3, seed + 9u);

            float t = grid * (radial + tube) * (0.96f + 0.08f * age);

            // 小虫的影子
            float bug = 0.0f;
            for (int i = 0; i < 3; ++i) {
                const float bx = (u - bugs[i][0]) * 2.0f;     // 灯板长宽比 2:1，按比例换算
                const float by = (v - bugs[i][1]);
                bug = std::max(bug, 1.0f - smoothstep(0.010f, 0.020f, std::sqrt(bx * bx + by * by)));
            }

            uint8_t* px = img.at(x, y);
            for (int c = 0; c < 3; ++c) {
                float col = mix(base[c] * t, aged[c] * (0.94f + 0.10f * age), edge * 0.60f);
                col *= 1.0f - 0.45f * bug;
                px[c] = uint8_t(255.0f * clamp01(col));
            }
            px[3] = 90;    // 粗糙度约 0.35：扩散板略带光泽
        }
    }
}

// ----------------------------------------------------------------------------
// 出口指示灯：深色的灯箱，中间是亮绿色的 "EXIT"。
// 字母用 5x7 的点阵字模画出来（字模直接写在代码里），不读取任何图片或字体文件。
// 四个字母加三个间隔列共 23 列，每格 20 像素，居中放在贴图里。
// ----------------------------------------------------------------------------
void makeExitSign(Image& img)
{
    alloc(img, kSize);
    static const char* glyphs[4][7] = {
        { "#####", "#....", "#....", "####.", "#....", "#....", "#####" },   // E
        { "#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#" },   // X
        { "#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####" },   // I
        { "#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.." },   // T
    };
    constexpr int kCell = 20;
    constexpr int kCols = 4 * 5 + 3 * 1;                 // 23 列
    const int x0 = (kSize - kCols * kCell) / 2;
    const int y0 = (kSize - 7 * kCell) / 2;

    const float letter[3] = { 0.62f, 1.00f, 0.68f };     // sRGB
    const float housing[3] = { 0.030f, 0.060f, 0.040f };
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            bool on = false;
            const int gx = (x - x0) / kCell, gy = (y - y0) / kCell;
            if (x >= x0 && gy >= 0 && gy < 7 && gx >= 0 && gx < kCols) {
                const int letterIndex = gx / 6;              // 每个字母占 5 列，后面跟 1 个间隔列
                const int col = gx % 6;
                // 贴图的第 0 行显示在标志的下沿，所以点阵要上下颠倒着画才是正的
                if (letterIndex < 4 && col < 5) on = glyphs[letterIndex][6 - gy][col] == '#';
            }
            uint8_t* px = img.at(x, y);
            for (int c = 0; c < 3; ++c) {
                px[c] = uint8_t(255.0f * clamp01(on ? letter[c] : housing[c]));
            }
            px[3] = 128;                                    // 粗糙度约 0.5：灯箱表面略带光泽
        }
    }
}

// ----------------------------------------------------------------------------
// 光晕 / 天花板亮斑：柔和的径向渐变
// ----------------------------------------------------------------------------
void makeHalo(Image& img)
{
    alloc(img, kHaloSize);
    for (int y = 0; y < kHaloSize; ++y) {
        for (int x = 0; x < kHaloSize; ++x) {
            const float dx = ((float(x) + 0.5f) / float(kHaloSize)) * 2.0f - 1.0f;
            const float dy = ((float(y) + 0.5f) / float(kHaloSize)) * 2.0f - 1.0f;
            const float r = std::sqrt(dx * dx + dy * dy);
            float a = std::pow(std::max(0.0f, 1.0f - r), 2.4f);                       // 柔和衰减
            a += 0.25f * std::pow(std::max(0.0f, 1.0f - r * 2.2f), 2.0f);             // 中心亮核
            const uint8_t v = uint8_t(255.0f * clamp01(a));
            uint8_t* px = img.at(x, y);
            px[0] = v; px[1] = v; px[2] = v; px[3] = 255;
        }
    }
}

} // namespace

TextureSet generateAll(uint32_t seed)
{
    TextureSet set;
    makeWallpaper(set.wallpaper, seed);
    makeCarpet(set.carpet, seed * 2u + 1u);
    makeCeiling(set.ceiling, seed * 3u + 2u);
    makeLightPanel(set.lightPanel, seed * 4u + 3u);
    makeExitSign(set.exitSign);
    makeHalo(set.halo);
    return set;
}

} // namespace ptex
