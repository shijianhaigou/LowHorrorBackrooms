#pragma once

#include <cstdint>
#include <vector>

// ============================================================================
// 运行时程序化纹理
//
// 场景里使用的全部贴图（墙纸、地毯、吊顶、荧光灯灯板、出口指示灯、灯光光晕）都在程序启动时
// 由算法生成：周期函数、值噪声、分形噪声、哈希随机、条纹、网格、点阵字模等。
// 不读取任何外部图片 / 贴图 / 字体文件。
// ============================================================================
namespace ptex {

struct Image
{
    int width  = 0;
    int height = 0;
    std::vector<uint8_t> rgba;   // RGBA，每通道 8 位；RGB 为 sRGB 颜色，A 为粗糙度（线性）

    uint8_t* at(int x, int y) { return rgba.data() + (size_t(y) * width + x) * 4; }
};

struct TextureSet
{
    Image wallpaper;    // 层 0：黄色竖条纹墙纸（2m x 2m 无缝平铺）
    Image carpet;       // 层 1：潮湿发黄的短绒地毯（2m x 2m）
    Image ceiling;      // 层 2：矿棉板吊顶 + T 型龙骨（2m x 2m = 2 x 2 块 1m 板）
    Image lightPanel;   // 层 3：荧光灯灯板（带棱镜网格、黄边、几只小虫）
    Image exitSign;     // 层 4：出口指示灯（绿色 EXIT，点阵字模画出来的）
    Image halo;         // 灯光光晕 / 天花板亮斑：柔和的径向渐变（灰度，存于 RGB）

    static constexpr int kMaterialLayers = 5;
};

// 材质贴图的编号（与 MeshBuilder 的材质 id 对应）
enum Material {
    MatWallpaper  = 0,
    MatCarpet     = 1,
    MatCeiling    = 2,
    MatLightPanel = 3,
    MatExitSign   = 4,
};

// 生成全部贴图（分辨率 512，约需几十毫秒）
TextureSet generateAll(uint32_t seed = 2025u);

} // namespace ptex
