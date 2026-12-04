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
    // Primary Vowels
    VowelA,   // /a/ as in "father"
    VowelE,   // /e/ as in "bed"
    VowelI,   // /i/ as in "see"
    VowelO,   // /o/ as in "more"
    VowelU,   // /u/ as in "boot"
    // Nasals
    ConsM,    // /m/ bilabial nasal murmur
    ConsN,    // /n/ alveolar nasal murmur
    // Liquids
    ConsL,    // /l/ lateral liquid
    // Fricatives
    ConsZ,       // /z/ voiced sibilant fricative
    ConsS,       // /s/ unvoiced sibilant
    ConsSh,      // /sh/ unvoiced postalveolar fricative
    ConsH,       // /h/ unvoiced glottal aspirate
    // Phase 1.2B word-level additions
    VowelSchwa,  // /@/ unstressed central schwa
    DiphthongOU, // /oU/ dynamic mid-back to high-back glide
    // Phase 1.2E phonetic expansion: Stop consonants
    ConsP,       // /p/ voiceless bilabial stop
    ConsB,       // /b/ voiced bilabial stop
    ConsT,       // /t/ voiceless alveolar/dental stop
    ConsD,       // /d/ voiced alveolar stop
    ConsK,       // /k/ voiceless velar stop
    ConsG,       // /g/ voiced velar stop
    // Phase 1.2E additional nasal, liquid, glides, dental fricative & vowels
    ConsNg,      // /ng/ velar nasal
    ConsR,       // /r/ rhotic approximant
    ConsW,       // /w/ labiovelar glide
    ConsY,       // /j/ palatal glide ("yes", "music")
    ConsTh,      // /th/ voiceless dental fricative ("Edith")
    VowelIH,     // /I/ lax high-front vowel ("bit", "Edith", "music")
    VowelAE,     // /ae/ near-open front vowel ("cat")
    VowelUH,     // /U/ lax high-back vowel ("put", "Apurbo")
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
