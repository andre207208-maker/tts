#ifndef EDITH_PHONEMES_HPP
#define EDITH_PHONEMES_HPP

#include "edith_types.hpp"

namespace edith {

enum class ArticulationClass : uint8_t {
    Normal = 0,
    StopVoiceless, // /p, t, k/: silent closure + release burst + VOT/aspiration
    StopVoiced,    // /b, d, g/: voiced murmur bar + release burst + immediate locus glide
    Nasal,         // /m, n, ng/: low nasal murmur + crisp oral release
    Lateral,       // /l/: steady low-F1 lateral constriction + crisp release
    Glide          // /w, j/: dynamic locus-to-vowel formant glide
};

// Acoustic target specification for a single phoneme (stored in Flash/RODATA).
struct PhonemeTarget {
    float f_hz[NUM_FORMANTS];      // Center frequencies F1..F4 (Hz)
    float bw_hz[NUM_FORMANTS];     // Bandwidths B1..B4 (Hz)
    float f_amp[NUM_FORMANTS];     // Relative formant amplitudes
    float voicing;                 // Voiced oscillator mix (0.0f .. 1.0f)
    float aspiration;              // Breath noise into formants (0.0f .. 1.0f)
    float frication;               // Unvoiced noise through fricative BPF (0.0f .. 1.0f)
    float fric_hz;                 // Fricative / burst bandpass center frequency (Hz)
    float fric_bw_hz;              // Fricative / burst bandpass bandwidth (Hz)
    float attack_ms;               // Envelope attack time (ms)
    float decay_ms;                // Envelope decay time (ms)
    float sustain_level;           // Envelope sustain level (0.0f .. 1.0f)
    float release_ms;              // Envelope release time (ms)
    float gain;                    // Overall phoneme loudness trim
    bool scale_formants;           // True for vocal-tract phonemes, false for pure silence/fricatives
    ArticulationClass art_class;   // Multi-phase articulatory behavior
    float f2_locus_hz;             // Place-of-articulation F2 locus for consonant-vowel release (Hz)
    float burst_gain;              // Plosive release burst strength (0.0f if non-stop)
};

const PhonemeTarget& get_phoneme_target(PhonemeId id);
const PhonemeTarget* get_diphthong_end_target(PhonemeId id);
const char* phoneme_name(PhonemeId id);

} // namespace edith

#endif // EDITH_PHONEMES_HPP
