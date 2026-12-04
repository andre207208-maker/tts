#ifndef EDITH_TYPES_HPP
#define EDITH_TYPES_HPP

#include <cstddef>
#include <cstdint>

namespace edith {

// Fixed Phase 1 sample rate (22.05 kHz mono, ESP32 I2S friendly)
constexpr uint32_t SAMPLE_RATE = 22050;
constexpr uint16_t NUM_CHANNELS = 1;
constexpr uint16_t BITS_PER_SAMPLE = 16;

// Control-rate block size: coefficients update every 64 samples (~2.9 ms)
// Keeps trig calls low for ESP32-WROOM-32 while preserving smooth glides.
constexpr size_t CONTROL_BLOCK_SIZE = 64;

// Number of vocal tract formant resonators
constexpr size_t NUM_FORMANTS = 4;

// Required voice identity configuration structure
struct EdithVoice {
    float pitch;          // Fundamental frequency f0 in Hz (e.g., 270.0f)
    float speed;          // Speaking rate multiplier (1.0f = normal, >1.0f faster)
    float formant_scale;  // Vocal tract length scale (>1.0f = smaller/cuter)
    float breathiness;    // Aspiration noise mix (0.0f .. 1.0f)
    float brightness;     // Spectral tilt & upper formant presence (0.0f .. 1.0f)
    float emotion_level;  // Expressive modulation intensity (0.0f .. 1.0f)
};

enum class EmotionMode : uint8_t {
    Normal = 0,
    Happy,
    Sleepy,
    Sad,
    Excited
};

enum class PhonemeId : uint8_t {
    Silence = 0,
    // Vowels
    VowelA,   // /a/ as in "father"
    VowelE,   // /e/ as in "bed"
    VowelI,   // /i/ as in "see"
    VowelO,   // /o/ as in "more"
    VowelU,   // /u/ as in "boot"
    // Voiced consonant-like
    ConsM,    // /m/ bilabial nasal murmur
    ConsN,    // /n/ alveolar nasal murmur
    ConsL,    // /l/ lateral liquid
    ConsZ,    // /z/ voiced sibilant fricative
    // Unvoiced consonant-like
    ConsS,       // /s/ unvoiced sibilant
    ConsSh,      // /sh/ unvoiced postalveolar fricative
    ConsH,       // /h/ unvoiced glottal aspirate
    // Phase 1.2B word-level additions
    VowelSchwa,  // /ə/ unstressed central schwa
    DiphthongOU, // /oʊ/ dynamic mid-back to high-back glide
    Count
};

// Basic phoneme event unit for Phase 1 sequencing
struct PhonemeEvent {
    PhonemeId phoneme;
    float duration_ms;      // Nominal duration in ms before speed scaling
    float pitch_start_mul;  // Pitch multiplier at start of phoneme
    float pitch_end_mul;    // Pitch multiplier at end of phoneme
    float stress;           // Amplitude/emphasis weight (0.0f .. 1.2f)
};

} // namespace edith

#endif // EDITH_TYPES_HPP
