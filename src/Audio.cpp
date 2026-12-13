#include "Audio.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#ifndef NOMINMAX
    #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>

namespace {

constexpr int      kSampleRate = 22050;     // 采样率：人耳能听到的主要声音都在 10kHz 以下
constexpr int      kFrames     = 2048;      // 每个缓冲区的采样数（约 93 毫秒）
constexpr int      kBuffers    = 4;         // 缓冲区个数：轮流提交给 waveOut
constexpr int      kDelayMs[2] = { 37, 53 };// 混响两条延迟线的长度（互不成倍数，避免"金属声"）

inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

} // namespace

AudioSystem::~AudioSystem()
{
    shutdown();
}

namespace {

// waveOut 的缓冲区头存在 mHeaders 这段内存里（头文件里不引 windows.h，所以按字节存）
WAVEHDR* headersOf(std::vector<uint8_t>& storage)
{
    return reinterpret_cast<WAVEHDR*>(storage.data());
}

} // namespace

bool AudioSystem::init(std::string* err)
{
    if (mReady) return true;

    WAVEFORMATEX fmt;
    std::memset(&fmt, 0, sizeof(fmt));
    fmt.wFormatTag      = WAVE_FORMAT_PCM;
    fmt.nChannels       = 1;
    fmt.nSamplesPerSec  = kSampleRate;
    fmt.wBitsPerSample  = 16;
    fmt.nBlockAlign     = 2;
    fmt.nAvgBytesPerSec = kSampleRate * 2;
    fmt.cbSize          = 0;

    HWAVEOUT wave = nullptr;
    const MMRESULT rc = waveOutOpen(&wave, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL);
    if (rc != MMSYSERR_NOERROR) {
        char text[256] = "waveOutOpen failed";
        waveOutGetErrorTextA(rc, text, DWORD(sizeof(text)));
        if (err) *err = text;
        return false;
    }

    mSamples.assign(size_t(kFrames) * kBuffers, 0);
    mHeaders.assign(sizeof(WAVEHDR) * size_t(kBuffers), 0);
    resetSynth();

    resetSynth();

    WAVEHDR* hdr = headersOf(mHeaders);
    for (int i = 0; i < kBuffers; ++i) {
        hdr[i].lpData = reinterpret_cast<LPSTR>(mSamples.data() + size_t(i) * kFrames);
        hdr[i].dwBufferLength = DWORD(kFrames * 2);
        hdr[i].dwFlags = 0;
        hdr[i].dwLoops = 1;
        waveOutPrepareHeader(wave, &hdr[i], sizeof(WAVEHDR));
    }

    mWaveOut = wave;
    mRunning = true;
    mReady = true;
    mThread = CreateThread(nullptr, 0, &AudioSystem::threadProc, this, 0, nullptr);
    if (!mThread) {
        mRunning = false;
        mReady = false;
        for (int i = 0; i < kBuffers; ++i) waveOutUnprepareHeader(wave, &hdr[i], sizeof(WAVEHDR));
        waveOutClose(wave);
        mWaveOut = nullptr;
        if (err) *err = "CreateThread failed";
        return false;
    }
    return true;
}

void AudioSystem::resetSynth()
{
    for (int d = 0; d < 2; ++d) {
        mDelay[d].assign(size_t(kSampleRate * kDelayMs[d] / 1000), 0.0f);
        mDelayPos[d] = 0;
    }
    mTime = 0.0f;
    mHum = 0.0f;
    mNoiseLp = 0.0f;
    mStepLp = 0.0f;
    mMaster = 0.0f;
    mStep = mStep2 = Voice();
    mStepToggle = false;
    mThump[0] = mThump[1] = Voice();
    mThumpTimer = 9.0f;
}

void AudioSystem::shutdown()
{
    if (!mReady && !mThread) return;
    mRunning = false;
    if (mThread) {
        WaitForSingleObject(HANDLE(mThread), 2000);
        CloseHandle(HANDLE(mThread));
        mThread = nullptr;
    }
    if (mWaveOut) {
        HWAVEOUT wave = HWAVEOUT(mWaveOut);
        waveOutReset(wave);
        WAVEHDR* hdr = headersOf(mHeaders);
        for (int i = 0; i < kBuffers; ++i) waveOutUnprepareHeader(wave, &hdr[i], sizeof(WAVEHDR));
        waveOutClose(wave);
        mWaveOut = nullptr;
    }
    mReady = false;
    mSamples.clear();
    mHeaders.clear();
}

unsigned long __stdcall AudioSystem::threadProc(void* param)
{
    static_cast<AudioSystem*>(param)->threadMain();
    return 0;
}

void AudioSystem::threadMain()
{
    HWAVEOUT wave = HWAVEOUT(mWaveOut);
    WAVEHDR* hdr = headersOf(mHeaders);
    for (int i = 0; i < kBuffers; ++i) {
        renderChunk(mSamples.data() + size_t(i) * kFrames, kFrames);
        waveOutWrite(wave, &hdr[i], sizeof(WAVEHDR));
    }
    int next = 0;
    while (mRunning) {
        bool wrote = false;
        // 找一个已经播放完的缓冲区，重新填满后再提交上去
        for (int k = 0; k < kBuffers && !wrote; ++k) {
            const int i = (next + k) % kBuffers;
            if (!(hdr[i].dwFlags & WHDR_DONE)) continue;
            renderChunk(mSamples.data() + size_t(i) * kFrames, kFrames);
            waveOutWrite(wave, &hdr[i], sizeof(WAVEHDR));
            next = (i + 1) % kBuffers;
            wrote = true;
        }
        if (!wrote) Sleep(4);
    }
}

void AudioSystem::update(float dt, float hum, float darkness)
{
    mHumTarget = clamp01(hum);
    mDarkness = clamp01(darkness);
    // 越暗的地方，闷响来得越频繁
    mThumpTimer -= dt * (0.55f + 0.9f * mDarkness.load());
    if (mThumpTimer <= 0.0f) {
        mThumpRequest.fetch_add(1);
        mScheduleRng ^= mScheduleRng << 13;
        mScheduleRng ^= mScheduleRng >> 17;
        mScheduleRng ^= mScheduleRng << 5;
        mThumpTimer = 20.0f + 35.0f * float(mScheduleRng >> 8) * (1.0f / 16777216.0f);
    }
}

void AudioSystem::footstep(float strength)
{
    mStepRequest = clamp01(strength);
}

float AudioSystem::noise()
{
    mRng ^= mRng << 13;
    mRng ^= mRng >> 17;
    mRng ^= mRng << 5;
    return float(std::int32_t(mRng)) * (1.0f / 2147483648.0f);
}

void AudioSystem::renderChunk(int16_t* out, int frames)
{
    const float rate = float(kSampleRate);
    const float humTarget = mHumTarget.load();
    const float darkness  = mDarkness.load();
    const bool  muted     = mMuted.load();

    // 主线程发来的事件（每块最多各取一个，多余的留到下一块）
    const float stepStrength = mStepRequest.exchange(-1.0f);
    if (stepStrength >= 0.0f) {
        Voice& v = mStepToggle ? mStep2 : mStep;
        mStepToggle = !mStepToggle;
        v.start  = mTime + 0.010f;
        v.volume = 0.30f * (0.55f + 0.45f * stepStrength);
        mSteps.fetch_add(1);
    }
    if (mThumpRequest.exchange(0) != 0) {
        // 一声闷响，隔 0.9 秒再跟着一声更轻的（像声音在楼里传开后的余响）
        const float vol = 0.7f + 0.6f * darkness;
        mThump[0].start = mTime + 0.020f; mThump[0].volume = vol;
        mThump[1].start = mTime + 0.950f; mThump[1].volume = vol * 0.40f;
        mThumps.fetch_add(1);
    }

    const float twoPi = 6.2831853f;
    for (int i = 0; i < frames; ++i) {
        const float t = mTime;
        const float white = noise();

        // ---- 荧光灯电流嗡鸣：120Hz 基频 + 泛音，音量带一点缓慢的起伏 ----
        mHum += (humTarget - mHum) * 0.0006f;
        const float wob = 0.82f + 0.18f * std::sinf(twoPi * 0.37f * t + 1.3f);
        const float hum = (std::sinf(twoPi * 120.0f * t)
                         + 0.45f * std::sinf(twoPi * 240.0f * t + 0.4f)
                         + 0.18f * std::sinf(twoPi * 360.0f * t + 1.1f)) * mHum * wob * 0.080f;

        // ---- 房间底噪：低通后的白噪声，很轻 ----
        mNoiseLp += (white - mNoiseLp) * 0.05f;
        const float room = mNoiseLp * (0.012f + 0.010f * mHum);

        // ---- 脚步：4 毫秒的起音 + 约 50 毫秒的衰减；低通噪声是地毯的绒面，72Hz 是脚跟落地的闷响 ----
        mStepLp += (white - mStepLp) * 0.25f;
        float step = 0.0f;
        for (const Voice* v : { &mStep, &mStep2 }) {
            const float tt = t - v->start;
            if (tt < 0.0f || tt > 0.25f) continue;
            const float env = std::min(1.0f, tt / 0.004f) * std::expf(-tt / 0.050f);
            step += v->volume * env * (mStepLp * 2.4f + 0.50f * std::expf(-tt / 0.030f) * std::sinf(twoPi * 72.0f * tt));
        }

        // ---- 远处闷响：音头略高随后下沉的低音 ----
        float thump = 0.0f;
        for (const Voice& v : mThump) {
            const float tt = t - v.start;
            if (tt < 0.0f || tt > 4.0f) continue;
            const float env = std::min(1.0f, tt / 0.035f) * std::expf(-tt / 0.42f);
            const float f = 46.0f + 9.0f * std::expf(-tt * 9.0f);
            thump += v.volume * env * (0.085f * std::sinf(twoPi * f * tt) + 0.020f * mNoiseLp);
        }

        // ---- 混响：两条延迟线各自反馈一部分回去 ----
        const float dry = hum + room + step + thump;
        float wet = 0.0f;
        for (int d = 0; d < 2; ++d) {
            const float delayed = mDelay[d][mDelayPos[d]];
            wet += delayed * (d == 0 ? 0.32f : 0.26f);
            mDelay[d][mDelayPos[d]] = dry * (d == 0 ? 1.0f : 0.8f) + delayed * (d == 0 ? 0.74f : 0.70f);
            mDelayPos[d] = (mDelayPos[d] + 1) % mDelay[d].size();
        }

        // ---- 总音量：静音时平滑降到 0；tanh 做软限幅，避免多个声音叠加时削波 ----
        mMaster += ((muted ? 0.0f : 1.0f) - mMaster) * 0.0015f;
        float mix = std::tanhf((dry + wet) * 1.2f) * 0.85f * mMaster;
        out[i] = int16_t(std::max(-1.0f, std::min(1.0f, mix)) * 32767.0f);
        mTime += 1.0f / rate;
    }
}

// ============================================================================
// 离线演示 / 自检：不打开声卡，直接调用合成函数，把结果存成 WAV 并测电平
// ============================================================================
std::string AudioSystem::offlineDemo(const std::string& wavPath)
{
    constexpr int kSeconds = 12;
    std::vector<int16_t> pcm(size_t(kSampleRate) * kSeconds, 0);
    AudioSystem a;
    a.resetSynth();
    a.mMaster = 1.0f;                           // 跳过总音量的淡入

    struct Event { float at; int kind; float value; };
    // kind：0 = 设嗡鸣音量，1 = 一次脚步（value = 强度），2 = 一次远处闷响
    std::vector<Event> events = {
        { 1.0f, 0, 0.85f },                     // 走到故障闪烁的灯附近
        { 4.0f, 0, 0.30f },
        { 6.6f, 2, 0.9f },                      // 远处闷响
        { 10.5f, 0, 0.15f },
    };
    for (float t = 4.0f; t < 6.5f; t += 0.52f) events.push_back({ t, 1, 0.6f });   // 走路的脚步
    for (float t = 8.5f; t < 10.0f; t += 0.31f) events.push_back({ t, 1, 1.0f });  // 奔跑的脚步
    std::sort(events.begin(), events.end(), [](const Event& x, const Event& y) { return x.at < y.at; });

    const float chunkSeconds = float(kFrames) / float(kSampleRate);
    size_t next = 0;
    for (int start = 0; start < kSampleRate * kSeconds; start += kFrames) {
        const float chunkEnd = float(start) / float(kSampleRate) + chunkSeconds;
        while (next < events.size() && events[next].at <= chunkEnd) {
            const Event& e = events[next++];
            if (e.kind == 0)      a.mHumTarget = e.value;
            else if (e.kind == 1) a.footstep(e.value);
            else { a.mDarkness = e.value; a.mThumpRequest = 1; }
        }
        a.renderChunk(pcm.data() + start, std::min(kFrames, kSampleRate * kSeconds - start));
    }

    // ---- 测电平 ----
    struct Level { float rms = 0.0f, peak = 0.0f; };
    const auto measure = [&](float from, float to) {
        double sum = 0.0;
        float peak = 0.0f;
        int n = 0;
        for (int i = int(from * kSampleRate); i < int(to * kSampleRate); ++i) {
            const float s = float(pcm[size_t(i)]) * (1.0f / 32768.0f);
            sum += double(s) * s;
            peak = std::max(peak, std::fabs(s));
            ++n;
        }
        const double rms = std::sqrt(sum / double(std::max(1, n)));
        Level L;
        L.rms  = float(20.0 * std::log10(std::max(rms, 1.0e-9)));
        L.peak = float(20.0 * std::log10(std::max(double(peak), 1.0e-9)));
        return L;
    };
    const Level room   = measure(0.2f, 0.9f);     // 只有房间底噪
    const Level hum    = measure(2.0f, 3.9f);     // 电流嗡鸣
    const Level walk   = measure(4.0f, 6.5f);     // 走路的脚步
    const Level thump  = measure(6.7f, 8.2f);     // 远处闷响
    const Level run    = measure(8.5f, 10.0f);    // 奔跑的脚步
    float clipped = 0.0f;
    for (int16_t s : pcm) clipped = std::max(clipped, std::fabs(float(s)));

    // ---- 写 WAV（RIFF / PCM 16 位单声道） ----
    bool saved = false;
    if (!wavPath.empty()) {
        const uint32_t dataBytes = uint32_t(pcm.size() * sizeof(int16_t));
        std::vector<uint8_t> wav;
        wav.reserve(44 + size_t(dataBytes));
        const auto put32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) wav.push_back(uint8_t(v >> (8 * i))); };
        const auto put16 = [&](uint16_t v) { for (int i = 0; i < 2; ++i) wav.push_back(uint8_t(v >> (8 * i))); };
        const auto tag = [&](const char* s) { for (int i = 0; i < 4; ++i) wav.push_back(uint8_t(s[i])); };
        tag("RIFF"); put32(36 + dataBytes); tag("WAVE");
        tag("fmt "); put32(16); put16(1); put16(1);
        put32(uint32_t(kSampleRate)); put32(uint32_t(kSampleRate * 2)); put16(2); put16(16);
        tag("data"); put32(dataBytes);
        for (int16_t s : pcm) { wav.push_back(uint8_t(uint16_t(s) & 0xFF)); wav.push_back(uint8_t(uint16_t(s) >> 8)); }
        std::ofstream f(wavPath, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(wav.data()), std::streamsize(wav.size()));
        saved = f.good();
    }

    char buf[1024];
    std::snprintf(buf, sizeof(buf),
                  "audio offline synthesis: %.0f s, %d Hz mono 16-bit -> %s (%s)\n"
                  "  room tone      : RMS %6.1f dBFS\n"
                  "  mains hum      : RMS %6.1f dBFS  (%+.1f dB over room tone)\n"
                  "  footsteps      : peak %5.1f dBFS, RMS %6.1f dBFS\n"
                  "  distant thump  : peak %5.1f dBFS, RMS %6.1f dBFS\n"
                  "  running steps  : peak %5.1f dBFS, RMS %6.1f dBFS\n"
                  "  highest sample : %.3f (must stay below 1.0: no clipping)\n",
                  float(kSeconds), kSampleRate, wavPath.c_str(), saved ? "saved" : "NOT WRITTEN",
                  room.rms, hum.rms, hum.rms - room.rms, walk.peak, walk.rms,
                  thump.peak, thump.rms, run.peak, run.rms, clipped / 32768.0f);
    std::string report = buf;
    const bool ok = saved && (hum.rms - room.rms > 12.0f) && (walk.peak > -30.0f)
                 && (thump.peak > -35.0f) && (run.peak > walk.peak) && (clipped < 32000.0f);
    report += ok ? "RESULT: OK" : "RESULT: FAILED";
    return report;
}
