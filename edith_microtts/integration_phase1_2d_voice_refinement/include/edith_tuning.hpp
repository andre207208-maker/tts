#ifndef EDITH_TUNING_HPP
#define EDITH_TUNING_HPP

#include "edith_phonemes.hpp"
#include "edith_types.hpp"

namespace edith {

// Isolated Phase 1.2D DSP tuning profile stored in Flash/RODATA (zero RAM/heap cost).
// Variant A reproduces Phase 1.2C bit-identically when all neutral defaults are set.
struct VoiceTuningProfile {
    const char* id;
    const char* label;

    // Voice identity controls (kept conservative around EDITH_VOICE_V1)
    EdithVoice voice;

    // Glottal source & spectral tilt
    float glottal_saw_weight;   // 1.2C = 0.80f
    float glottal_sine_weight;  // 1.2C = 0.20f
    float tilt_base_hz;         // 1.2C = 1100.0f
    float tilt_span_hz;         // 1.2C = 2600.0f
    float lip_rad_r;            // 1.2C = 0.90f (glottal - r * prev_glottal_)

    // Formant shaping & harmonic smoothness
    float bw_scale;             // 1.2C = 1.00f
    float bw_floor_hz;          // 1.2C = 0.0f
    float f34_attenuation;      // 1.2C = 1.00f (applied to F3 & F4 amplitudes)

    // Consonant / vowel articulation & transitions
    float cv_transition_ms;     // 1.2C = 24.0f
    float nasal_f2_mul;         // 1.2C = 1.00f (F2/F3 scaling on ConsM/ConsN)
    float fric_gain_mul;        // 1.2C = 1.00f
    float h_noise_warmth;       // 1.2C = 0.00f (0=1.2C brightness-shaped, >0 softer warm breath)

    // Optional Flash/RODATA phoneme overrides (nullptr = untouched Phase 1.2C table)
    const PhonemeTarget* phoneme_table;
    const PhonemeTarget* diphthong_ou_end;
};

// Variant A: Untouched Phase 1.2C reference
constexpr VoiceTuningProfile TUNING_VARIANT_A_REF{
    "A",
    "Phase 1.2C Reference (Untouched)",
    {272.0f, 1.00f, 1.22f, 0.08f, 0.58f, 0.55f},
    0.80f, 0.20f,
    1100.0f, 2600.0f,
    0.90f,
    1.00f, 0.0f, 1.00f,
    24.0f, 1.00f, 1.00f, 0.00f,
    nullptr, nullptr
};

// Variants B, C, D declared in src/edith_tuning_presets.cpp after component isolation sweeps
const VoiceTuningProfile& get_variant_profile(char id);

} // namespace edith

#endif // EDITH_TUNING_HPP
