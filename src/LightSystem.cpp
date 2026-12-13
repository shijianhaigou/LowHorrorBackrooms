#include "LightSystem.h"
#include "Rng.h"

#include <algorithm>
#include <cmath>

namespace {

inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float smooth01(float x) { x = clamp01(x); return x * x * (3.0f - 2.0f * x); }

constexpr float kDyingDistance = 11.0f;   // 离玩家这么远以外的灯才可能"回身灯灭"
constexpr float kFadeSeconds   = 3.5f;    // 熄灭过程持续的时间

} // namespace

void LightSystem::init(const lvl::Level& level, uint64_t seed)
{
    Rng rng(seed ^ (0x51ED270B27A1C7ULL * (level.lights().size() + 1)));
    mState.clear();
    mPos.clear();
    mState.reserve(level.lights().size());
    mPos.reserve(level.lights().size());

    for (const lvl::Light& L : level.lights()) {
        State st;
        st.base = L.base;
        st.seg  = int(L.seg);
        const lvl::Mood mood = lvl::Mood(L.mood);
        switch (mood) {
            case lvl::Mood::Normal:
                st.color = glm::vec3(1.00f, 0.94f, 0.76f);
                st.kind  = Steady;
                break;
            case lvl::Mood::Dim:
                st.color = glm::vec3(1.00f, 0.86f, 0.60f);
                st.kind  = Steady;
                break;
            case lvl::Mood::Flicker:
                st.color = glm::vec3(1.00f, 0.91f, 0.70f);
                st.kind  = rng.chance(0.62f) ? Faulty : Steady;
                break;
            case lvl::Mood::Dead:
                st.color = glm::vec3(1.00f, 0.94f, 0.76f);
                st.kind  = Off;
                break;
            case lvl::Mood::Cold:
                st.color = glm::vec3(0.80f, 0.90f, 1.00f);
                st.kind  = Steady;
                break;
        }
        // 每盏灯的颜色都有细微差别（旧灯管偏黄）
        st.color *= 1.0f + rng.range(-0.03f, 0.03f);
        // 少数"正常"的灯也带一点很轻微的起伏
        if (st.kind == Steady && rng.chance(0.07f)) {
            st.kind = Faulty;
            st.depth = rng.range(0.10f, 0.22f);
        }
        if (st.kind == Faulty && st.depth <= 0.0f) st.depth = rng.range(0.35f, 0.62f);
        st.special = (L.special != 0);
        if (st.special) {
            // 出口指示灯：常亮的绿色小光源，不闪烁、不会"回身灯灭"
            st.color = glm::vec3(0.40f, 1.00f, 0.58f);
            st.kind  = Steady;
            st.depth = 0.0f;
        }

        st.f1 = rng.range(5.5f, 10.0f);
        st.f2 = rng.range(13.0f, 19.0f);
        st.f3 = rng.range(23.0f, 31.0f);
        st.p1 = rng.range(0.0f, 6.2831853f);
        st.p2 = rng.range(0.0f, 6.2831853f);
        st.p3 = rng.range(0.0f, 6.2831853f);
        st.p4 = rng.range(0.0f, 6.2831853f);
        st.pulsePeriod = rng.range(11.0f, 26.0f);
        st.pulsePhase  = rng.range(0.0f, st.pulsePeriod);
        st.tau = (st.kind == Faulty) ? 0.045f : 0.12f;

        // "回身灯灭"的候选：出生点和主走廊第一段以外的、亮着的灯
        st.canDie = (L.special == 0 && L.region != 0 && L.seg != 0 && st.kind != Off && L.base > 0.2f && rng.chance(0.30f));

        st.level = (st.kind == Off) ? 0.0f : st.base;
        mState.push_back(st);
        mPos.push_back(L.pos);
    }
}

void LightSystem::update(float dt, float time, const glm::vec3& camPos, const glm::vec3& camFwd)
{
    mNearestLit = 99.0f;
    mBuzz = 0.0f;
    mDyingTotal = 0;
    mFlickerNear = 0;
    const size_t n = mState.size();

    for (size_t i = 0; i < n; ++i) {
        State& st = mState[i];
        const glm::vec3 toLight = mPos[i] - camPos;
        const float dist = glm::length(toLight);
        float target = 0.0f;

        // ---------- 回身灯灭 ----------
        if (st.dying == Alive && st.canDie && mDyingEnabled) {
            // 灯在身后（与视线方向的夹角大于约 99 度），并且已经走远
            const bool behind = glm::dot(toLight, camFwd) < -0.15f * dist;
            if (dist > kDyingDistance && behind) {
                st.dying = Scheduled;
                st.timer = 0.4f + 0.37f * float(i % 7);      // 错开时间，不会同时熄灭
            }
        }
        if (st.dying == Scheduled) {
            st.timer -= dt;
            if (st.timer <= 0.0f) {
                st.dying = Fading;
                st.timer = 0.0f;
                // 同一段走廊里相邻的两盏灯随后也跟着熄灭，像一路蔓延过去
                for (int k : { int(i) - 1, int(i) + 1 }) {
                    if (k < 0 || size_t(k) >= n) continue;
                    State& nb = mState[size_t(k)];
                    if (nb.dying != Alive || !nb.canDie || nb.seg != st.seg) continue;
                    const glm::vec3 toNb = mPos[size_t(k)] - camPos;
                    const float nbDist = glm::length(toNb);
                    if (nbDist > kDyingDistance && glm::dot(toNb, camFwd) < -0.15f * nbDist) {
                        nb.dying = Scheduled;
                        nb.timer = 0.55f;
                    }
                }
            }
        }

        // ---------- 各类灯的目标亮度 ----------
        switch (st.kind) {
            case Off: {
                // 熄灭的灯隔一阵子"试着点亮"：一秒多一点的微弱亮起，然后又灭了。
                // 只在离玩家 6 米以外发生，近处的灯始终是黑的。
                const float phase = std::fmod(time + st.pulsePhase, st.pulsePeriod);
                if (phase < 1.1f && dist > 6.0f) {
                    target = st.base * 0.07f * std::sin(3.14159265f * phase / 1.1f);
                }
                break;
            }
            case Faulty: {
                // 几个不成倍数的正弦叠加 -> 不规则的起伏
                const float w = 0.5f + 0.5f * (0.55f * std::sin(time * st.f1 + st.p1)
                                            + 0.30f * std::sin(time * st.f2 + st.p2)
                                            + 0.15f * std::sin(time * st.f3 + st.p3));
                // 每隔几秒再来一次更深的"掉电"
                const float dip = 0.5f * smooth01((0.5f + 0.5f * std::sin(time * st.f1 * 0.31f + st.p4) - 0.70f) / 0.25f);
                // 离玩家很近时闪烁幅度减半以上，避免整个画面跟着晃
                const float depth = st.depth * (dist < 4.5f ? 0.45f : 1.0f);
                target = st.base * (1.0f - std::min(0.65f, depth * (w + dip)));
                if (dist < 9.0f) ++mFlickerNear;
                mBuzz += st.depth / (1.0f + 0.08f * dist * dist);
                break;
            }
            default:
                target = st.base * (0.985f + 0.015f * std::sin(time * 0.9f + st.p1));
                break;
        }

        // 正在熄灭 / 已经熄灭
        if (st.dying == Fading) {
            st.timer += dt;
            target *= 1.0f - 0.96f * smooth01(st.timer / kFadeSeconds);
            if (st.timer >= kFadeSeconds) st.dying = Dead;
        } else if (st.dying == Dead) {
            target *= 0.04f;
            // 玩家走回附近：先等一小会儿（各盏灯错开），再重新点亮。
            // 玩家是朝着这些灯走过来的，所以看得见它们闪几下才亮起来。
            if (dist < kDyingDistance - 2.0f) {
                st.dying = Relight;
                st.timer = 0.3f + 0.17f * float(i % 9);
            }
        } else if (st.dying == Relight) {
            // timer > 0：还在等；timer <= 0：它的相反数是已经点亮了多久
            st.timer -= dt;
            if (st.timer > 0.0f) {
                target = 0.0f;
            } else {
                const float t = -st.timer;
                target *= smooth01(t / 0.9f) * (0.70f + 0.30f * std::sin(57.0f * time + st.p3));
                if (t > 1.6f) st.dying = Alive;
            }
        }

        // ---------- 亮度平滑：任何变化都要经过低通，不会突兀地跳变 ----------
        st.level += (target - st.level) * (1.0f - std::exp(-dt / st.tau));
        if (st.level < 1.0e-4f) st.level = 0.0f;

        if (st.dying != Alive) ++mDyingTotal;
        if (st.base > 0.2f && st.level > 0.25f * st.base) mNearestLit = std::min(mNearestLit, dist);
    }
}

void LightSystem::fillColorLevelRow(std::vector<float>& out) const
{
    out.resize(mState.size() * 4);
    for (size_t i = 0; i < mState.size(); ++i) {
        const State& st = mState[i];
        out[i * 4 + 0] = st.color.r * st.level;
        out[i * 4 + 1] = st.color.g * st.level;
        out[i * 4 + 2] = st.color.b * st.level;
        out[i * 4 + 3] = st.level;
    }
}

void LightSystem::fillMapColors(std::vector<glm::vec4>& out) const
{
    out.resize(mState.size());
    for (size_t i = 0; i < mState.size(); ++i) {
        const State& st = mState[i];
        if (st.special) {
            out[i] = glm::vec4(0.36f, 1.00f, 0.56f, 1.0f);          // 出口指示灯
        } else if (st.level < 0.03f) {
            out[i] = glm::vec4(0.20f, 0.19f, 0.16f, 0.75f);          // 熄灭
        } else if (st.kind == Faulty) {
            out[i] = glm::vec4(1.00f, 0.64f, 0.26f, 0.95f);          // 故障闪烁
        } else if (st.color.b > st.color.r) {
            out[i] = glm::vec4(0.72f, 0.86f, 1.00f, 0.95f);          // 冷白
        } else {
            out[i] = glm::vec4(1.00f, 0.86f, 0.36f, 0.95f);          // 正常
        }
    }
}
