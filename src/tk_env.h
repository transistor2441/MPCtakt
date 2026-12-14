// tk_env.h - MPCtakt's volume envelope: Attack / Decay / Sustain / Release with a curve per stage.
//
// Times are exact (a stage of 100 ms lasts 100 ms) and may be 0 (the stage is skipped: Attack 0 starts at full level).
// Sustain time (0.17): how long the sustain lasts before the release starts by itself (also in One Shot); a negative
// value means "until the note-off" (Gate) or "until the end of the sample" (One Shot).
// Curve, per stage, from -1 to +1:
//    0  linear
//   +1  fast start: an attack shoots up then settles, a decay / release drops quickly then slows down (punchy)
//   -1  slow start: an attack swells in, a decay / release holds then falls
// The curve blends the straight line with a 4th-power shape, so there is no pow/exp per sample (cheap on the MPC).
// The same class draws the curve on the WAVE page, so the picture is exactly what is heard.
#pragma once

#include <algorithm>
#include <cstdint>

namespace tk {

class Env
{
public:
    enum class Stage : uint8_t { Idle, Attack, Decay, Sustain, Release };

    void setSampleRate(double sr) { sr_ = sr > 0.0 ? sr : 44100.0; }

    // ms >= 0, sustain 0..1, curves -1..+1. Cheap: call on every note-on (or per block).
    void set(float attackMs, float decayMs, float sustain, float releaseMs, float aCurve, float dCurve, float rCurve, float holdMs = -1.0f)
    {
        hold_ = holdMs >= 0.0f; hLen_ = hold_ ? frames(holdMs) : 0;
        aLen_ = frames(attackMs); dLen_ = frames(decayMs); rLen_ = frames(releaseMs);
        sus_ = std::min(1.0f, std::max(0.0f, sustain));
        ac_ = clampc(aCurve); dc_ = clampc(dCurve); rc_ = clampc(rCurve);
    }

    void noteOn()
    {
        from_ = level_; t_ = 0;           // a retrigger starts from the current level (no click)
        stage_ = Stage::Attack;
        if (aLen_ == 0) enterDecay();
    }
    void noteOff()
    {
        if (stage_ == Stage::Idle || stage_ == Stage::Release) return;
        from_ = level_; t_ = 0; stage_ = Stage::Release;
        if (rLen_ == 0) { level_ = 0.0f; stage_ = Stage::Idle; }
    }
    void reset() { stage_ = Stage::Idle; level_ = 0.0f; t_ = 0; }

    bool isActive() const { return stage_ != Stage::Idle; }
    Stage stage() const { return stage_; }
    float level() const { return level_; }

    float process()
    {
        switch (stage_)
        {
            case Stage::Idle: return 0.0f;
            case Stage::Attack:
            {
                const float x = (float)(++t_) / (float)aLen_;
                level_ = from_ + (1.0f - from_) * shape(x, ac_);
                if (t_ >= aLen_) enterDecay();
                return level_;
            }
            case Stage::Decay:
            {
                const float x = (float)(++t_) / (float)dLen_;
                level_ = 1.0f - (1.0f - sus_) * shape(x, dc_);
                if (t_ >= dLen_) { level_ = sus_; stage_ = Stage::Sustain; t_ = 0; }
                return level_;
            }
            case Stage::Sustain:
                level_ = sus_;
                if (hold_ && ++t_ >= hLen_) noteOff();
                return level_;
            case Stage::Release:
            {
                const float x = (float)(++t_) / (float)rLen_;
                level_ = from_ * (1.0f - shape(x, rc_));
                if (t_ >= rLen_) { level_ = 0.0f; stage_ = Stage::Idle; }
                return level_;
            }
        }
        return 0.0f;
    }

    // 0..1 progress -> 0..1 amount, bent by the curve c (-1..+1)
    static float shape(float x, float c)
    {
        x = std::min(1.0f, std::max(0.0f, x));
        if (c > 0.0f) { const float y = 1.0f - x; const float y2 = y * y; return x + c * ((1.0f - y2 * y2) - x); }
        if (c < 0.0f) { const float x2 = x * x; return x + (-c) * (x2 * x2 - x); }
        return x;
    }

private:
    void enterDecay()
    {
        level_ = 1.0f; t_ = 0;
        stage_ = Stage::Decay;
        if (dLen_ == 0) { level_ = sus_; stage_ = Stage::Sustain; t_ = 0; }
    }
    uint32_t frames(float ms) const { return ms <= 0.0f ? 0u : (uint32_t)std::max(1.0, (double)ms * 0.001 * sr_); }
    static float clampc(float c) { return std::min(1.0f, std::max(-1.0f, c)); }

    double   sr_ = 44100.0;
    uint32_t aLen_ = 0, dLen_ = 0, rLen_ = 0, hLen_ = 0, t_ = 0;
    bool     hold_ = false;
    float    sus_ = 1.0f, ac_ = 0.0f, dc_ = 0.0f, rc_ = 0.0f;
    float    level_ = 0.0f, from_ = 0.0f;
    Stage    stage_ = Stage::Idle;
};

} // namespace tk
