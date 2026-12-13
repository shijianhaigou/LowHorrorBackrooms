#pragma once

#include <cstdint>

// ----------------------------------------------------------------------------
// 可复现的伪随机数发生器（splitmix64）。
// 只用 64 位整数运算，不依赖标准库实现，因此同一个种子在任何编译器/平台上
// 都会生成完全相同的关卡布局，便于复现和自检。
// ----------------------------------------------------------------------------
class Rng
{
public:
    explicit Rng(uint64_t seed) : mState(seed)
    {
        nextU64();  // 预热一次，避免相邻种子的第一条输出过于相似
    }

    uint64_t nextU64()
    {
        mState += 0x9E3779B97F4A7C15ULL;
        uint64_t z = mState;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    // [0, 1)
    double nextDouble() { return double(nextU64() >> 11) * (1.0 / 9007199254740992.0); }
    float  nextFloat() { return float(nextDouble()); }

    // [0, n)
    int nextInt(int n) { return n <= 0 ? 0 : int(nextDouble() * double(n)); }

    float range(float lo, float hi) { return lo + (hi - lo) * nextFloat(); }
    bool  chance(float p) { return nextDouble() < double(p); }
    int   sign() { return (nextU64() & 1ULL) ? 1 : -1; }

    uint64_t state() const { return mState; }

private:
    uint64_t mState;
};
