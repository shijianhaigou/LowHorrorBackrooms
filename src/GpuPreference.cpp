// ----------------------------------------------------------------------------
// 双显卡笔记本（NVIDIA Optimus / AMD Enduro）GPU 偏好标记。
// 导出这两个符号后，显卡驱动会让本程序默认使用高性能独显，而不是核显。
// 它们只是链接器可见的标记，没有任何运行时代码；不支持的机器上无副作用。
// ----------------------------------------------------------------------------
#if defined(_WIN32)
    #if defined(_MSC_VER)
        #define GPU_PREF_EXPORT __declspec(dllexport)
    #else
        #define GPU_PREF_EXPORT __attribute__((dllexport))
    #endif

extern "C" {
    GPU_PREF_EXPORT unsigned long NvOptimusEnablement = 0x00000001;
    GPU_PREF_EXPORT int AmdPowerXpressRequestHighPerformance = 0x00000001;
}
#endif
