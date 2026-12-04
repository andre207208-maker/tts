#include "edith_phonemes.hpp"

namespace edith {

namespace {

// Static phoneme acoustic table stored in Flash/RODATA on ESP32 (no RAM cost).
// Preserves V4 vowel & consonant targets while adding VowelSchwa (/ə/) and DiphthongOU (/oʊ/).
constexpr PhonemeTarget PHONEME_TABLE[static_cast<size_t>(PhonemeId::Count)] = {
    // Silence
    {
        {500.0f, 1500.0f, 2500.0f, 3500.0f},
        {100.0f, 120.0f, 160.0f, 200.0f},
        {0.0f, 0.0f, 0.0f, 0.0f},
        0.0f, 0.0f, 0.0f,
        3000.0f, 800.0f,
        5.0f, 5.0f, 0.0f, 5.0f,
        0.0f, false
    },
    // VowelA (/a/ "ah" - open back vowel, F1->H3 & F2->H5)
    {
        {680.0f, 1120.0f, 2480.0f, 3500.0f},
        {120.0f, 140.0f, 190.0f, 240.0f},
        {0.92f, 0.88f, 0.36f, 0.16f},
        1.00f, 0.05f, 0.00f,
        3500.0f, 900.0f,
        14.0f, 22.0f, 0.88f, 26.0f,
        0.92f, true
    },
    // VowelE (/e/ "eh" - mid front vowel, clearer F2 projection above F1)
    {
        {475.0f, 1800.0f, 2580.0f, 3650.0f},
        {125.0f, 195.0f, 225.0f, 260.0f},
        {0.64f, 1.00f, 0.56f, 0.24f},
        1.00f, 0.05f, 0.00f,
        3500.0f, 900.0f,
        14.0f, 20.0f, 0.88f, 25.0f,
        0.98f, true
    },
    // VowelI (/i/ "ee" - high front vowel, damped F1 & wide bright F2/F3 cluster)
    {
        {240.0f, 2200.0f, 2900.0f, 3800.0f},
        {95.0f, 240.0f, 280.0f, 300.0f},
        {0.42f, 1.00f, 0.82f, 0.32f},
        1.00f, 0.06f, 0.00f,
        3800.0f, 900.0f,
        14.0f, 20.0f, 0.88f, 25.0f,
        0.96f, true
    },
    // VowelO (/o/ "oh" - rounded mid back vowel, F2 aligned near H4 for clearer /o/ vs /u/)
    {
        {450.0f, 885.0f, 2380.0f, 3420.0f},
        {120.0f, 155.0f, 200.0f, 240.0f},
        {0.82f, 0.72f, 0.24f, 0.12f},
        1.00f, 0.05f, 0.00f,
        3200.0f, 900.0f,
        15.0f, 22.0f, 0.88f, 28.0f,
        0.98f, true
    },
    // VowelU (/u/ "oo" - high back rounded vowel, loudness-balanced against /a,e,i,o/)
    {
        {245.0f, 650.0f, 2220.0f, 3340.0f},
        {95.0f, 110.0f, 180.0f, 220.0f},
        {1.00f, 0.30f, 0.10f, 0.05f},
        1.00f, 0.06f, 0.00f,
        3000.0f, 900.0f,
        15.0f, 22.0f, 0.86f, 28.0f,
        0.78f, true
    },
    // ConsM (/m/ voiced bilabial nasal murmur: balanced H1 murmur + ~1120Hz bilabial F2)
    {
        {240.0f, 920.0f, 2050.0f, 3150.0f},
        {72.0f, 130.0f, 175.0f, 220.0f},
        {0.56f, 0.44f, 0.20f, 0.08f},
        0.94f, 0.04f, 0.00f,
        2800.0f, 900.0f,
        11.0f, 14.0f, 0.82f, 16.0f,
        0.78f, true
    },
    // ConsN (/n/ voiced alveolar nasal murmur: balanced H1 murmur + distinct ~1800Hz alveolar F2)
    {
        {245.0f, 1480.0f, 2480.0f, 3380.0f},
        {72.0f, 145.0f, 180.0f, 220.0f},
        {0.54f, 0.56f, 0.28f, 0.12f},
        0.94f, 0.04f, 0.00f,
        3000.0f, 900.0f,
        11.0f, 14.0f, 0.82f, 16.0f,
        0.80f, true
    },
    // ConsL (/l/ voiced lateral liquid - bright F3 & steady F2 for liquid vs nasal clarity)
    {
        {345.0f, 1020.0f, 2550.0f, 3500.0f},
        {105.0f, 125.0f, 165.0f, 210.0f},
        {0.92f, 0.62f, 0.26f, 0.12f},
        0.98f, 0.05f, 0.00f,
        3200.0f, 900.0f,
        10.0f, 12.0f, 0.90f, 16.0f,
        0.90f, true
    },
    // ConsZ (/z/ voiced sibilant fricative: balanced voice bar + audible 5.2kHz sibilance)
    {
        {250.0f, 1520.0f, 2580.0f, 3600.0f},
        {70.0f, 130.0f, 170.0f, 210.0f},
        {0.68f, 0.40f, 0.22f, 0.12f},
        0.72f, 0.04f, 0.92f,
        5200.0f, 1100.0f,
        11.0f, 14.0f, 0.82f, 16.0f,
        0.84f, true
    },
    // ConsS (/s/ unvoiced crisp high-frequency sibilant)
    {
        {400.0f, 1700.0f, 2700.0f, 3900.0f},
        {100.0f, 140.0f, 180.0f, 220.0f},
        {0.00f, 0.00f, 0.00f, 0.00f},
        0.00f, 0.00f, 1.00f,
        5900.0f, 1050.0f,
        11.0f, 14.0f, 0.86f, 16.0f,
        0.74f, false
    },
    // ConsSh (/sh/ unvoiced mid-band postalveolar shush)
    {
        {380.0f, 1950.0f, 2650.0f, 3500.0f},
        {95.0f, 130.0f, 160.0f, 200.0f},
        {0.00f, 0.00f, 0.00f, 0.00f},
        0.00f, 0.04f, 0.96f,
        2450.0f, 850.0f,
        12.0f, 16.0f, 0.86f, 18.0f,
        0.74f, false
    },
    // ConsH (/h/ pure tract-shaped breathy glottal aspirate without harsh hiss)
    {
        {480.0f, 1300.0f, 2450.0f, 3500.0f},
        {105.0f, 140.0f, 190.0f, 240.0f},
        {0.58f, 0.68f, 0.38f, 0.18f},
        0.00f, 0.96f, 0.00f,
        2800.0f, 1200.0f,
        9.0f, 14.0f, 0.80f, 14.0f,
        0.74f, true
    },
    // VowelSchwa (/ə/ true central vowel, separated cleanly from /a/ and /o/)
    {
        {445.0f, 1290.0f, 2480.0f, 3500.0f},
        {145.0f, 195.0f, 220.0f, 260.0f},
        {0.74f, 0.84f, 0.34f, 0.14f},
        1.00f, 0.06f, 0.00f,
        3300.0f, 900.0f,
        8.0f, 14.0f, 0.86f, 16.0f,
        0.84f, true
    },
    // DiphthongOU (/oʊ/ onset [o] before dynamic glide toward [ʊ])
    {
        {485.0f, 895.0f, 2380.0f, 3420.0f},
        {125.0f, 150.0f, 200.0f, 240.0f},
        {0.86f, 0.68f, 0.24f, 0.12f},
        1.00f, 0.05f, 0.00f,
        3200.0f, 900.0f,
        10.0f, 18.0f, 0.90f, 28.0f,
        0.96f, true
    }
};

// Offglide end target [ʊ] for DiphthongOU (stored in Flash/RODATA).
constexpr PhonemeTarget DIPHTHONG_OU_END = {
    {275.0f, 625.0f, 2240.0f, 3340.0f},
    {105.0f, 115.0f, 185.0f, 220.0f},
    {0.76f, 0.30f, 0.12f, 0.06f},
    1.00f, 0.06f, 0.00f,
    3000.0f, 900.0f,
    10.0f, 18.0f, 0.84f, 28.0f,
    0.74f, true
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
        default:                     return "?";
    }
}

} // namespace edith
