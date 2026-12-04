#include "edith_voice.hpp"

namespace edith {

namespace {
float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}
} // namespace

EdithVoice apply_emotion_mode(const EdithVoice& base, EmotionMode mode) {
    EdithVoice v = base;
    const float emo = clampf(base.emotion_level, 0.0f, 1.0f);

    switch (mode) {
        case EmotionMode::Normal:
            break;

        case EmotionMode::Happy:
            v.pitch = base.pitch * (1.0f + 0.14f * (0.5f + 0.5f * emo));
            v.speed = base.speed * 1.10f;
            v.formant_scale = base.formant_scale * 1.04f;
            v.brightness = clampf(base.brightness + 0.14f, 0.0f, 1.0f);
            v.emotion_level = clampf(base.emotion_level + 0.25f, 0.0f, 1.0f);
            break;

        case EmotionMode::Sleepy:
            v.pitch = base.pitch * 0.84f;
            v.speed = base.speed * 0.72f;
            v.formant_scale = base.formant_scale * 0.96f;
            v.breathiness = clampf(base.breathiness + 0.18f, 0.0f, 1.0f);
            v.brightness = clampf(base.brightness - 0.24f, 0.0f, 1.0f);
            v.emotion_level = clampf(base.emotion_level * 0.35f, 0.0f, 1.0f);
            break;

        case EmotionMode::Sad:
            v.pitch = base.pitch * 0.89f;
            v.speed = base.speed * 0.82f;
            v.formant_scale = base.formant_scale * 0.97f;
            v.breathiness = clampf(base.breathiness + 0.10f, 0.0f, 1.0f);
            v.brightness = clampf(base.brightness - 0.16f, 0.0f, 1.0f);
            v.emotion_level = clampf(base.emotion_level + 0.10f, 0.0f, 1.0f);
            break;

        case EmotionMode::Excited:
            v.pitch = base.pitch * (1.0f + 0.24f * (0.5f + 0.5f * emo));
            v.speed = base.speed * 1.24f;
            v.formant_scale = base.formant_scale * 1.07f;
            v.brightness = clampf(base.brightness + 0.22f, 0.0f, 1.0f);
            v.emotion_level = 1.0f;
            break;
    }

    v.pitch = clampf(v.pitch, 80.0f, 650.0f);
    v.speed = clampf(v.speed, 0.40f, 2.20f);
    v.formant_scale = clampf(v.formant_scale, 0.70f, 1.60f);
    return v;
}

const char* emotion_mode_name(EmotionMode mode) {
    switch (mode) {
        case EmotionMode::Normal:  return "Normal";
        case EmotionMode::Happy:   return "Happy";
        case EmotionMode::Sleepy:  return "Sleepy";
        case EmotionMode::Sad:     return "Sad";
        case EmotionMode::Excited: return "Excited";
        default:                   return "Unknown";
    }
}

} // namespace edith
