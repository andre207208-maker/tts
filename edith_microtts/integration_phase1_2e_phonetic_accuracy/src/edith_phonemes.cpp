#include "edith_phonemes.hpp"

namespace edith {

namespace {

// Static phoneme acoustic table stored in Flash/RODATA on ESP32 (no RAM cost).
// Preserves V4/1.2C vowel identity & EDITH_VOICE_V1 tone while expanding phonetic accuracy:
// - Stops: P, B, T, D, K, G (multi-phase closure + place-specific burst + VOT/locus)
// - Nasals: M, N, Ng (murmur + crisp oral release)
// - Liquids: L, R (real lateral F1 constriction/release; low-F3 rhotic)
// - Glides: W, Y (dynamic formant glides)
// - Dental fricative Th + Lax vowels IH, AE, UH
constexpr PhonemeTarget PHONEME_TABLE[static_cast<size_t>(PhonemeId::Count)] = {
    // Silence
    {
        {500.0f, 1500.0f, 2500.0f, 3500.0f},
        {100.0f, 120.0f, 160.0f, 200.0f},
        {0.0f, 0.0f, 0.0f, 0.0f},
        0.0f, 0.0f, 0.0f,
        3000.0f, 800.0f,
        5.0f, 5.0f, 0.0f, 5.0f,
        0.0f, false, ArticulationClass::Normal, 1500.0f, 0.0f
    },
    // VowelA (/a/ "ah" - open back vowel, balanced F1 & F2 so F2 isn't masked by H3)
    {
        {680.0f, 1140.0f, 2480.0f, 3500.0f},
        {130.0f, 140.0f, 190.0f, 240.0f},
        {0.82f, 0.96f, 0.36f, 0.16f},
        1.00f, 0.05f, 0.00f,
        3500.0f, 900.0f,
        14.0f, 22.0f, 0.88f, 26.0f,
        0.92f, true, ArticulationClass::Normal, 1140.0f, 0.0f
    },
    // VowelE (/e/ "eh" - mid front vowel)
    {
        {475.0f, 1800.0f, 2580.0f, 3650.0f},
        {125.0f, 195.0f, 225.0f, 260.0f},
        {0.64f, 1.00f, 0.56f, 0.24f},
        1.00f, 0.05f, 0.00f,
        3500.0f, 900.0f,
        14.0f, 20.0f, 0.88f, 25.0f,
        0.98f, true, ArticulationClass::Normal, 1800.0f, 0.0f
    },
    // VowelI (/i/ "ee" - high front vowel)
    {
        {240.0f, 2200.0f, 2900.0f, 3800.0f},
        {95.0f, 240.0f, 280.0f, 300.0f},
        {0.42f, 1.00f, 0.82f, 0.32f},
        1.00f, 0.06f, 0.00f,
        3800.0f, 900.0f,
        14.0f, 20.0f, 0.88f, 25.0f,
        0.96f, true, ArticulationClass::Normal, 2200.0f, 0.0f
    },
    // VowelO (/o/ "oh" - rounded mid back vowel)
    {
        {450.0f, 885.0f, 2380.0f, 3420.0f},
        {120.0f, 155.0f, 200.0f, 240.0f},
        {0.82f, 0.72f, 0.24f, 0.12f},
        1.00f, 0.05f, 0.00f,
        3200.0f, 900.0f,
        15.0f, 22.0f, 0.88f, 28.0f,
        0.98f, true, ArticulationClass::Normal, 885.0f, 0.0f
    },
    // VowelU (/u/ "oo" - high back rounded vowel)
    {
        {245.0f, 650.0f, 2220.0f, 3340.0f},
        {95.0f, 110.0f, 180.0f, 220.0f},
        {1.00f, 0.30f, 0.10f, 0.05f},
        1.00f, 0.06f, 0.00f,
        3000.0f, 900.0f,
        15.0f, 22.0f, 0.86f, 28.0f,
        0.78f, true, ArticulationClass::Normal, 650.0f, 0.0f
    },
    // ConsM (/m/ bilabial nasal murmur: low F1 + damped bilabial F2 + crisp oral release)
    {
        {230.0f, 780.0f, 1980.0f, 3050.0f},
        {75.0f, 115.0f, 170.0f, 220.0f},
        {0.62f, 0.22f, 0.08f, 0.03f},
        0.94f, 0.03f, 0.00f,
        2800.0f, 900.0f,
        9.0f, 12.0f, 0.80f, 14.0f,
        0.68f, true, ArticulationClass::Nasal, 760.0f, 0.0f
    },
    // ConsN (/n/ alveolar nasal murmur: clear F1 murmur + distinct alveolar F2 locus)
    {
        {240.0f, 1460.0f, 2480.0f, 3350.0f},
        {75.0f, 130.0f, 175.0f, 220.0f},
        {0.54f, 0.56f, 0.24f, 0.08f},
        0.94f, 0.03f, 0.00f,
        3000.0f, 900.0f,
        9.0f, 12.0f, 0.80f, 14.0f,
        0.72f, true, ArticulationClass::Nasal, 1720.0f, 0.0f
    },
    // ConsL (/l/ voiced alveolar lateral: genuine low F1 constriction + bright F3 + crisp release)
    {
        {265.0f, 960.0f, 2580.0f, 3480.0f},
        {85.0f, 115.0f, 165.0f, 210.0f},
        {0.78f, 0.68f, 0.32f, 0.10f},
        0.98f, 0.04f, 0.00f,
        3200.0f, 900.0f,
        8.0f, 10.0f, 0.88f, 14.0f,
        0.78f, true, ArticulationClass::Lateral, 1120.0f, 0.0f
    },
    // ConsZ (/z/ voiced alveolar sibilant fricative)
    {
        {245.0f, 1520.0f, 2580.0f, 3600.0f},
        {72.0f, 128.0f, 170.0f, 210.0f},
        {0.66f, 0.40f, 0.22f, 0.12f},
        0.72f, 0.04f, 0.94f,
        5200.0f, 1100.0f,
        9.0f, 12.0f, 0.84f, 14.0f,
        0.84f, true, ArticulationClass::Normal, 1700.0f, 0.0f
    },
    // ConsS (/s/ unvoiced crisp high-frequency sibilant)
    {
        {400.0f, 1700.0f, 2700.0f, 3900.0f},
        {100.0f, 140.0f, 180.0f, 220.0f},
        {0.00f, 0.00f, 0.00f, 0.00f},
        0.00f, 0.00f, 1.00f,
        5900.0f, 1050.0f,
        9.0f, 12.0f, 0.88f, 14.0f,
        0.76f, false, ArticulationClass::Normal, 1700.0f, 0.0f
    },
    // ConsSh (/sh/ unvoiced mid-band postalveolar fricative)
    {
        {380.0f, 1950.0f, 2650.0f, 3500.0f},
        {95.0f, 130.0f, 160.0f, 200.0f},
        {0.00f, 0.00f, 0.00f, 0.00f},
        0.00f, 0.04f, 0.96f,
        2450.0f, 850.0f,
        10.0f, 14.0f, 0.88f, 16.0f,
        0.76f, false, ArticulationClass::Normal, 1950.0f, 0.0f
    },
    // ConsH (/h/ audible glottal breath aspirate anticipating following vowel)
    {
        {480.0f, 1300.0f, 2450.0f, 3500.0f},
        {110.0f, 145.0f, 195.0f, 240.0f},
        {0.58f, 0.72f, 0.40f, 0.18f},
        0.00f, 1.15f, 0.00f,
        2800.0f, 1200.0f,
        7.0f, 12.0f, 0.86f, 12.0f,
        0.84f, true, ArticulationClass::Normal, 1300.0f, 0.0f
    },
    // VowelSchwa (/@/ relaxed central schwa, clearly above /l/ F1 and distinct from /oU/)
    {
        {455.0f, 1180.0f, 2420.0f, 3450.0f},
        {135.0f, 180.0f, 215.0f, 250.0f},
        {0.76f, 0.86f, 0.34f, 0.14f},
        1.00f, 0.06f, 0.00f,
        3300.0f, 900.0f,
        7.0f, 12.0f, 0.88f, 14.0f,
        0.86f, true, ArticulationClass::Normal, 1180.0f, 0.0f
    },
    // DiphthongOU (/oU/ clear [o] onset gliding to audible rounded [U])
    {
        {485.0f, 895.0f, 2380.0f, 3420.0f},
        {125.0f, 150.0f, 200.0f, 240.0f},
        {0.86f, 0.72f, 0.24f, 0.12f},
        1.00f, 0.05f, 0.00f,
        3200.0f, 900.0f,
        8.0f, 16.0f, 0.90f, 26.0f,
        0.96f, true, ArticulationClass::Normal, 895.0f, 0.0f
    },
    // --- Phase 1.2E Stops (Multi-phase Closure -> Release Burst -> VOT/Locus) ---
    // ConsP (/p/ voiceless bilabial stop: silent closure + ~950 Hz diffuse burst + VOT, F2 locus 760 Hz)
    {
        {320.0f, 820.0f, 2200.0f, 3300.0f},
        {120.0f, 160.0f, 210.0f, 250.0f},
        {0.55f, 0.55f, 0.25f, 0.10f},
        0.00f, 0.85f, 0.00f,
        950.0f, 900.0f,
        2.0f, 6.0f, 1.00f, 6.0f,
        0.92f, true, ArticulationClass::StopVoiceless, 760.0f, 0.92f
    },
    // ConsB (/b/ voiced bilabial stop: voice-bar closure + soft ~900 Hz burst + rapid F2=760 Hz glide)
    {
        {210.0f, 780.0f, 2150.0f, 3250.0f},
        {95.0f, 145.0f, 195.0f, 240.0f},
        {0.72f, 0.58f, 0.22f, 0.08f},
        0.54f, 0.15f, 0.00f,
        900.0f, 850.0f,
        3.0f, 6.0f, 1.00f, 6.0f,
        0.94f, true, ArticulationClass::StopVoiced, 760.0f, 0.78f
    },
    // ConsT (/t/ voiceless alveolar/dental stop: silent closure + ~3600 Hz sharp burst, F2 locus 1750 Hz)
    {
        {320.0f, 1680.0f, 2550.0f, 3550.0f},
        {115.0f, 165.0f, 215.0f, 250.0f},
        {0.50f, 0.72f, 0.42f, 0.18f},
        0.00f, 0.80f, 0.00f,
        3600.0f, 1300.0f,
        2.0f, 6.0f, 1.00f, 6.0f,
        0.92f, true, ArticulationClass::StopVoiceless, 1750.0f, 0.98f
    },
    // ConsD (/d/ voiced alveolar stop: voice-bar closure + ~3300 Hz burst + F2=1750 Hz glide)
    {
        {215.0f, 1650.0f, 2520.0f, 3520.0f},
        {95.0f, 150.0f, 200.0f, 240.0f},
        {0.72f, 0.65f, 0.34f, 0.14f},
        0.54f, 0.15f, 0.00f,
        3300.0f, 1200.0f,
        3.0f, 6.0f, 1.00f, 6.0f,
        0.94f, true, ArticulationClass::StopVoiced, 1750.0f, 0.82f
    },
    // ConsK (/k/ voiceless velar stop: silent closure + ~2050 Hz mid burst + VOT, F2 locus 2000 Hz)
    {
        {330.0f, 1850.0f, 2380.0f, 3400.0f},
        {115.0f, 160.0f, 210.0f, 250.0f},
        {0.52f, 0.78f, 0.36f, 0.14f},
        0.00f, 0.88f, 0.00f,
        2050.0f, 750.0f,
        2.0f, 6.0f, 1.00f, 6.0f,
        0.96f, true, ArticulationClass::StopVoiceless, 2000.0f, 1.00f
    },
    // ConsG (/g/ voiced velar stop: voice-bar closure + ~1900 Hz burst + F2=2000 Hz glide)
    {
        {220.0f, 1800.0f, 2350.0f, 3380.0f},
        {95.0f, 150.0f, 200.0f, 240.0f},
        {0.72f, 0.68f, 0.30f, 0.12f},
        0.54f, 0.15f, 0.00f,
        1900.0f, 750.0f,
        3.0f, 6.0f, 1.00f, 6.0f,
        0.94f, true, ArticulationClass::StopVoiced, 2000.0f, 0.82f
    },
    // --- Phase 1.2E Additional Nasal, Liquid, Glides, Dental Fricative & Vowels ---
    // ConsNg (/ng/ voiced velar nasal murmur)
    {
        {245.0f, 1120.0f, 2250.0f, 3200.0f},
        {78.0f, 130.0f, 175.0f, 220.0f},
        {0.58f, 0.36f, 0.16f, 0.06f},
        0.94f, 0.03f, 0.00f,
        2800.0f, 900.0f,
        9.0f, 12.0f, 0.80f, 14.0f,
        0.70f, true, ArticulationClass::Nasal, 1950.0f, 0.0f
    },
    // ConsR (/r/ voiced rhotic liquid: characteristic low F3 ~1480 Hz)
    {
        {350.0f, 1080.0f, 1480.0f, 3250.0f},
        {100.0f, 125.0f, 155.0f, 220.0f},
        {0.78f, 0.72f, 0.62f, 0.12f},
        0.96f, 0.04f, 0.00f,
        2600.0f, 900.0f,
        8.0f, 12.0f, 0.88f, 14.0f,
        0.88f, true, ArticulationClass::Normal, 1150.0f, 0.0f
    },
    // ConsW (/w/ labiovelar glide: deep low F1/F2 gliding into following vowel)
    {
        {245.0f, 610.0f, 2200.0f, 3300.0f},
        {95.0f, 115.0f, 180.0f, 220.0f},
        {0.78f, 0.52f, 0.14f, 0.05f},
        0.98f, 0.04f, 0.00f,
        2800.0f, 900.0f,
        8.0f, 12.0f, 0.90f, 14.0f,
        0.80f, true, ArticulationClass::Glide, 620.0f, 0.0f
    },
    // ConsY (/j/ palatal glide: high front F2=2280 Hz gliding smoothly into vowel)
    {
        {235.0f, 2280.0f, 3000.0f, 3750.0f},
        {95.0f, 210.0f, 260.0f, 300.0f},
        {0.34f, 1.00f, 0.68f, 0.22f},
        0.98f, 0.05f, 0.00f,
        3600.0f, 900.0f,
        7.0f, 12.0f, 0.90f, 14.0f,
        0.90f, true, ArticulationClass::Glide, 2280.0f, 0.0f
    },
    // ConsTh (/th/ voiceless dental fricative: soft diffuse broadband hiss, distinct from /s/)
    {
        {400.0f, 1600.0f, 2550.0f, 3600.0f},
        {110.0f, 150.0f, 190.0f, 230.0f},
        {0.00f, 0.00f, 0.00f, 0.00f},
        0.00f, 0.30f, 0.82f,
        4600.0f, 2400.0f,
        9.0f, 12.0f, 0.86f, 16.0f,
        0.64f, false, ArticulationClass::Normal, 1600.0f, 0.0f
    },
    // VowelIH (/I/ lax high-front kit vowel: higher F1 & lower F2 than /i/)
    {
        {380.0f, 1920.0f, 2600.0f, 3550.0f},
        {125.0f, 200.0f, 240.0f, 280.0f},
        {0.62f, 0.96f, 0.58f, 0.20f},
        1.00f, 0.05f, 0.00f,
        3500.0f, 900.0f,
        12.0f, 18.0f, 0.88f, 22.0f,
        1.08f, true, ArticulationClass::Normal, 1920.0f, 0.0f
    },
    // VowelAE (/ae/ near-open front trap vowel)
    {
        {630.0f, 1560.0f, 2480.0f, 3520.0f},
        {135.0f, 175.0f, 215.0f, 250.0f},
        {0.86f, 0.96f, 0.42f, 0.16f},
        1.00f, 0.05f, 0.00f,
        3500.0f, 900.0f,
        13.0f, 20.0f, 0.88f, 24.0f,
        0.94f, true, ArticulationClass::Normal, 1560.0f, 0.0f
    },
    // VowelUH (/U/ lax high-back foot vowel: warmer mid-back than /u/)
    {
        {405.0f, 960.0f, 2280.0f, 3360.0f},
        {135.0f, 155.0f, 200.0f, 240.0f},
        {0.84f, 0.68f, 0.20f, 0.08f},
        1.00f, 0.05f, 0.00f,
        3200.0f, 900.0f,
        13.0f, 20.0f, 0.88f, 24.0f,
        1.14f, true, ArticulationClass::Normal, 960.0f, 0.0f
    }
};

// Offglide end target [U] for DiphthongOU (audible rounding without vanishing into pure H1 hum).
constexpr PhonemeTarget DIPHTHONG_OU_END = {
    {305.0f, 680.0f, 2240.0f, 3340.0f},
    {110.0f, 125.0f, 185.0f, 220.0f},
    {0.76f, 0.44f, 0.14f, 0.06f},
    1.00f, 0.06f, 0.00f,
    3000.0f, 900.0f,
    10.0f, 18.0f, 0.84f, 28.0f,
    0.80f, true, ArticulationClass::Normal, 680.0f, 0.0f
};

} // namespace

const PhonemeTarget& get_phoneme_target(PhonemeId id) {
    const size_t idx = static_cast<size_t>(id);
    if (idx >= static_cast<size_t>(PhonemeId::Count)) {
        return PHONEME_TABLE[0];
    }
    return PHONEME_TABLE[idx];
}

const PhonemeTarget* get_diphthong_end_target(PhonemeId id) {
    if (id == PhonemeId::DiphthongOU) {
        return &DIPHTHONG_OU_END;
    }
    return nullptr;
}

const char* phoneme_name(PhonemeId id) {
    switch (id) {
        case PhonemeId::Silence:     return "SIL";
        case PhonemeId::VowelA:      return "/a/";
        case PhonemeId::VowelE:      return "/e/";
        case PhonemeId::VowelI:      return "/i/";
        case PhonemeId::VowelO:      return "/o/";
        case PhonemeId::VowelU:      return "/u/";
        case PhonemeId::ConsM:       return "/m/";
        case PhonemeId::ConsN:       return "/n/";
        case PhonemeId::ConsL:       return "/l/";
        case PhonemeId::ConsZ:       return "/z/";
        case PhonemeId::ConsS:       return "/s/";
        case PhonemeId::ConsSh:      return "/sh/";
        case PhonemeId::ConsH:       return "/h/";
        case PhonemeId::VowelSchwa:  return "/@/";
        case PhonemeId::DiphthongOU: return "/oU/";
        case PhonemeId::ConsP:       return "/p/";
        case PhonemeId::ConsB:       return "/b/";
        case PhonemeId::ConsT:       return "/t/";
        case PhonemeId::ConsD:       return "/d/";
        case PhonemeId::ConsK:       return "/k/";
        case PhonemeId::ConsG:       return "/g/";
        case PhonemeId::ConsNg:      return "/ng/";
        case PhonemeId::ConsR:       return "/r/";
        case PhonemeId::ConsW:       return "/w/";
        case PhonemeId::ConsY:       return "/j/";
        case PhonemeId::ConsTh:      return "/th/";
        case PhonemeId::VowelIH:     return "/I/";
        case PhonemeId::VowelAE:     return "/ae/";
        case PhonemeId::VowelUH:     return "/U/";
        default:                     return "?";
    }
}

} // namespace edith
