#ifndef EDITH_VOICE_HPP
#define EDITH_VOICE_HPP

#include "edith_types.hpp"

namespace edith {

// Default original fictional voice profile: EDITH_VOICE_V1
// Tuned to sound cute, soft, small-bodied, expressive, and subtly robotic.
constexpr EdithVoice EDITH_VOICE_V1{
    272.0f,  // pitch (Hz) - bright, youthful, small desktop pet register
    1.00f,   // speed
    1.22f,   // formant_scale - slightly shorter vocal tract for cute timbre
    0.08f,   // breathiness - gentle airy softness
    0.58f,   // brightness - balanced harmonic clarity + soft edge
    0.55f    // emotion_level - noticeable expressive pitch & vibrato
};

// Returns a derived EdithVoice adjusted for the chosen EmotionMode.
// Keeps the core EDITH_VOICE_V1 identity intact while shifting prosody.
EdithVoice apply_emotion_mode(const EdithVoice& base, EmotionMode mode);

// Returns a human-readable ASCII name for an EmotionMode.
const char* emotion_mode_name(EmotionMode mode);

} // namespace edith

#endif // EDITH_VOICE_HPP
