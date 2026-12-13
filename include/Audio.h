#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

// ----------------------------------------------------------------------------
// 运行时合成音频（补充内容 S1）
//
// 不读取任何音频文件：每一个采样都由数学公式当场算出来，再交给 Windows 自带的
// waveOut（winmm）播放。三种声音：
//   * 荧光灯电流嗡鸣：120Hz 基频 + 240 / 360Hz 泛音，音量随"附近故障灯的多少"变化，
//     熄灭区里几乎听不见；
//   * 脚步：低通噪声 + 低频闷响组成的短促音，每走一步触发一次，奔跑时更响；
//   * 远处闷响：50Hz 左右、缓慢衰减的低音，带混响余音，像楼上传来的声音。
// 另外有一条两路延迟反馈组成的简易混响，让所有声音听起来像在空旷的办公室里。
// 一个后台线程负责往 waveOut 的缓冲区里填采样。没有声卡 / 打不开设备时静默失败，
// 程序照常运行。
// ----------------------------------------------------------------------------
class AudioSystem
{
public:
    AudioSystem() = default;
    ~AudioSystem();
    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    // 打开设备并启动后台线程。失败时返回 false，err 里是原因（程序照常运行，只是没有声音）。
    bool init(std::string* err);
    void shutdown();

    // 每帧调用：更新持续的参数，并调度随机的"远处闷响"。
    //   hum      0..1  电流嗡鸣的音量（附近故障灯越多越大）
    //   darkness 0..1  周围有多黑（越黑，闷响越频繁、越响）
    void update(float dt, float hum, float darkness);

    // 触发一次脚步声。strength 0..1（走约 0.6，跑为 1）
    void footstep(float strength);

    void setMuted(bool muted) { mMuted = muted; }
    bool muted() const { return mMuted; }
    bool ready() const { return mReady; }
    int  stepsPlayed() const  { return mSteps.load(); }
    int  thumpsPlayed() const { return mThumps.load(); }

    // 离线合成一段 12 秒的演示音频（嗡鸣 -> 脚步 -> 远处闷响 -> 奔跑）存成 WAV，
    // 并测出每种声音的电平。不打开声卡，用于自检和留证据。返回报告文本。
    static std::string offlineDemo(const std::string& wavPath);

private:
    static unsigned long __stdcall threadProc(void* param);
    void threadMain();
    void renderChunk(int16_t* out, int frames);
    void resetSynth();                          // 把合成状态恢复到初始值
    float noise();                               // 白噪声 -1..1（音频线程内使用的小随机数发生器）

    void*         mThread = nullptr;             // HANDLE
    void*         mWaveOut = nullptr;            // HWAVEOUT（用 void* 以免在头文件里引 windows.h）
    unsigned long mDeviceId = 0;                 // WAVE_MAPPER
    bool          mReady = false;
    bool          mRunning = false;

    std::atomic<bool>  mMuted{ false };
    std::atomic<float> mHumTarget{ 0.0f };
    std::atomic<float> mDarkness{ 0.0f };
    std::atomic<float> mStepRequest{ -1.0f };    // >= 0 表示有一个脚步等着播放，值是强度
    std::atomic<int>   mThumpRequest{ 0 };       // +1 表示有一个闷响等着播放
    std::atomic<int>   mSteps{ 0 };
    std::atomic<int>   mThumps{ 0 };

    // ---- 只在主线程里访问的调度状态 ----
    float    mThumpTimer = 9.0f;                 // 距下一次"远处闷响"还有多少秒
    uint32_t mScheduleRng = 0x2545F491u;         // 调度用的小随机数发生器

    // ---- 只在音频线程里访问的合成状态 ----
    struct Voice
    {
        float start  = -100.0f;                  // 开始时刻（秒）；比当前时间晚表示还没开始
        float volume = 0.0f;
    };
    float    mTime = 0.0f;
    float    mHum = 0.0f;
    float    mNoiseLp = 0.0f;                    // 房间底噪的低通状态
    float    mStepLp = 0.0f;                     // 脚步噪声的低通状态
    float    mMaster = 0.0f;                     // 总音量（静音时平滑降到 0）
    uint32_t mRng = 0x9E3779B9u;
    Voice    mStep;                              // 最多同时两个脚步 / 两个闷响
    Voice    mStep2;
    bool     mStepToggle = false;
    Voice    mThump[2];
    std::vector<float> mDelay[2];                // 混响的两条延迟线
    size_t   mDelayPos[2] = { 0, 0 };

    // waveOut 的缓冲区（在实现文件里按 WAVEHDR 使用）
    std::vector<int16_t>    mSamples;
    std::vector<uint8_t>    mHeaders;            // kBuffers 个 WAVEHDR
};
