#include "Screenshot.h"

#include <cstring>
#include <vector>

#include <glad/glad.h>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <objbase.h>       // WIN32_LEAN_AND_MEAN 下 GDI+ 头文件需要先有 interface / IUnknown 的定义
    #include <gdiplus.h>
    #pragma comment(lib, "gdiplus.lib")
#endif

bool savePng(const std::filesystem::path& path, const uint8_t* rgba, int width, int height)
{
    if (!rgba || width <= 0 || height <= 0) return false;
#if defined(_WIN32)
    static ULONG_PTR token = 0;
    static bool ready = false;
    if (!ready) {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return false;
        ready = true;
    }

    // GDI+ 的 32bpp 位图在内存里是 BGRA 顺序
    std::vector<uint8_t> bgra(size_t(width) * size_t(height) * 4);
    const size_t n = size_t(width) * size_t(height);
    for (size_t i = 0; i < n; ++i) {
        bgra[i * 4 + 0] = rgba[i * 4 + 2];
        bgra[i * 4 + 1] = rgba[i * 4 + 1];
        bgra[i * 4 + 2] = rgba[i * 4 + 0];
        bgra[i * 4 + 3] = 255;
    }

    // 查找 PNG 编码器
    UINT count = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&count, &size);
    if (size == 0) return false;
    std::vector<uint8_t> buffer(size);
    Gdiplus::ImageCodecInfo* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
    Gdiplus::GetImageEncoders(count, size, codecs);
    CLSID pngClsid = {};
    bool found = false;
    for (UINT i = 0; i < count; ++i) {
        if (codecs[i].FormatID == Gdiplus::ImageFormatPNG) {
            pngClsid = codecs[i].Clsid;
            found = true;
            break;
        }
    }
    if (!found) return false;

    Gdiplus::Bitmap bitmap(width, height, width * 4, PixelFormat32bppRGB, bgra.data());
    const std::wstring wpath = path.wstring();
    const Gdiplus::Status st = bitmap.Save(wpath.c_str(), &pngClsid, nullptr);
    return st == Gdiplus::Ok;
#else
    (void)path;
    return false;
#endif
}

bool saveFramebufferPng(const std::filesystem::path& path, int width, int height)
{
    if (width <= 0 || height <= 0) return false;
    std::vector<uint8_t> pixels(size_t(width) * size_t(height) * 4);
    std::vector<uint8_t> flipped(pixels.size());

    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

    // OpenGL 的原点在左下角，PNG 需要自上而下：逐行上下翻转
    const size_t row = size_t(width) * 4;
    for (int y = 0; y < height; ++y) {
        std::memcpy(flipped.data() + size_t(y) * row, pixels.data() + size_t(height - 1 - y) * row, row);
    }
    return savePng(path, flipped.data(), width, height);
}
