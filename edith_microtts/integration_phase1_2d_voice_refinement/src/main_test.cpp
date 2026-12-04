#include "edith_engine.hpp"
#include "edith_phonemes.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include "wav_writer.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace edith;

namespace {

// Static prototype output buffer (~7 seconds at 22050 Hz, 16-bit mono ~ 308 KB).
// On ESP32-WROOM-32, audio is streamed in small 256-sample DMA chunks instead.
constexpr size_t MAX_TEST_SAMPLES = SAMPLE_RATE * 10;
int16_t g_pcm_buffer[MAX_TEST_SAMPLES];

struct AudioStats {
    int16_t peak;
    double rms;
    size_t clipped;
    double duration_sec;
};

AudioStats analyze_pcm(const int16_t* pcm, size_t count) {
    AudioStats st{0, 0.0, 0, 0.0};
    if (count == 0) return st;

    double sq_sum = 0.0;
    for (size_t i = 0; i < count; ++i) {
        int32_t v = pcm[i];
        int32_t av = (v < 0) ? -v : v;
        if (av > st.peak) {
            st.peak = static_cast<int16_t>(av);
        }
        if (av >= 32760) {
            ++st.clipped;
        }
        double norm = static_cast<double>(v) / 32768.0;
        sq_sum += norm * norm;
    }
    st.rms = std::sqrt(sq_sum / static_cast<double>(count));
    st.duration_sec = static_cast<double>(count) / static_cast<double>(SAMPLE_RATE);
    return st;
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1: Original Mathematical Voice Engine ===\n");
    std::printf("Sample rate: %u Hz | Mono | 16-bit PCM\n\n", SAMPLE_RATE);

    // Honest memory footprint measurement (host sizeof; check again with xtensa-esp32-elf-size later)
    std::printf("[Memory Footprint Report]\n");
    std::printf("  sizeof(EdithEngine)    = %zu bytes\n", sizeof(EdithEngine));
    std::printf("  sizeof(EdithVoice)     = %zu bytes\n", sizeof(EdithVoice));
    std::printf("  sizeof(PhonemeEvent)   = %zu bytes\n", sizeof(PhonemeEvent));
    std::printf("  sizeof(PhonemeTarget)  = %zu bytes\n", sizeof(PhonemeTarget));
    std::printf("  Streaming 256-sample I2S chunk = %zu bytes\n\n", 256u * sizeof(int16_t));

    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    // ------------------------------------------------------------------------
    // TEST 1: Phoneme Primitives + Smooth Coarticulated Sequence
    // - 3 vowel-like sounds: /a/, /i/, /u/
    // - 1 voiced consonant-like sound: /z/ (plus /m/ in smooth sequence)
    // - 1 unvoiced consonant-like sound: /s/
    // - Smooth transition sequence: /m/ -> /a/ -> /i/ -> /s/ -> /u/
    // ------------------------------------------------------------------------
    const PhonemeEvent phoneme_test[] = {
        // Silence lead-in
        {PhonemeId::Silence, 120.0f, 1.00f, 1.00f, 0.0f},

        // 1) Three distinct vowels
        {PhonemeId::VowelA,  240.0f, 1.00f, 1.02f, 1.00f},
        {PhonemeId::Silence, 140.0f, 1.00f, 1.00f, 0.0f},

        {PhonemeId::VowelI,  240.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::Silence, 140.0f, 1.00f, 1.00f, 0.0f},

        {PhonemeId::VowelU,  240.0f, 0.98f, 0.96f, 1.00f},
        {PhonemeId::Silence, 200.0f, 1.00f, 1.00f, 0.0f},

        // 2) One voiced consonant-like sound (/z/)
        {PhonemeId::ConsZ,   220.0f, 0.98f, 1.00f, 1.00f},
        {PhonemeId::Silence, 160.0f, 1.00f, 1.00f, 0.0f},

        // 3) One unvoiced consonant-like sound (/s/)
        {PhonemeId::ConsS,   200.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::Silence, 240.0f, 1.00f, 1.00f, 0.0f},

        // 4) Smooth transition sequence ("ma-i-su" + "he-lo" cute synth phrase)
        {PhonemeId::ConsM,   95.0f,  0.96f, 1.02f, 0.95f},
        {PhonemeId::VowelA,  170.0f, 1.02f, 1.08f, 1.05f},
        {PhonemeId::VowelI,  160.0f, 1.08f, 1.12f, 1.00f},
        {PhonemeId::ConsS,   115.0f, 1.00f, 1.00f, 0.95f},
        {PhonemeId::VowelU,  230.0f, 1.06f, 0.98f, 1.00f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.0f},

        // Second smooth sequence ("he-lo" style cute greeting)
        {PhonemeId::ConsH,   80.0f,  1.00f, 1.02f, 0.90f},
        {PhonemeId::VowelE,  150.0f, 1.00f, 1.06f, 1.00f},
        {PhonemeId::ConsL,   95.0f,  1.06f, 1.08f, 0.95f},
        {PhonemeId::VowelO,  250.0f, 1.08f, 1.16f, 1.05f},
        {PhonemeId::Silence, 150.0f, 1.00f, 1.00f, 0.0f}
    };

    const size_t n1 = engine.render_sequence(
        phoneme_test,
        sizeof(phoneme_test) / sizeof(phoneme_test[0]),
        g_pcm_buffer,
        MAX_TEST_SAMPLES,
        28.0f);

    if (!write_wav_file("edith_phase1_phonemes.wav", g_pcm_buffer, n1, SAMPLE_RATE)) {
        std::fprintf(stderr, "Error: Failed to write edith_phase1_phonemes.wav\n");
        return 1;
    }

    const AudioStats st1 = analyze_pcm(g_pcm_buffer, n1);
    std::printf("[Test 1] edith_phase1_phonemes.wav\n");
    std::printf("  Samples: %zu | Duration: %.2f s | Peak: %d | RMS: %.4f | Clips: %zu\n\n",
                n1, st1.duration_sec, st1.peak, st1.rms, st1.clipped);

    // ------------------------------------------------------------------------
    // TEST 2: Emotion Modes & Pitch Expressiveness Demo
    // Plays a short cute phrase across Normal, Happy, Sleepy, Sad, Excited
    // followed by a 3-step pitch variation demo.
    // ------------------------------------------------------------------------
    const PhonemeEvent phrase[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.0f},
        {PhonemeId::ConsH,   75.0f,  1.00f, 1.02f, 0.90f},
        {PhonemeId::VowelE,  140.0f, 1.00f, 1.08f, 1.00f},
        {PhonemeId::ConsL,   85.0f,  1.08f, 1.10f, 0.95f},
        {PhonemeId::VowelI,  180.0f, 1.10f, 1.18f, 1.05f},
        {PhonemeId::Silence, 260.0f, 1.00f, 1.00f, 0.0f}
    };

    const EmotionMode modes[] = {
        EmotionMode::Normal,
        EmotionMode::Happy,
        EmotionMode::Sleepy,
        EmotionMode::Sad,
        EmotionMode::Excited
    };

    size_t total2 = 0;
    for (EmotionMode mode : modes) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, mode);
        const size_t wrote = engine.render_sequence(
            phrase,
            sizeof(phrase) / sizeof(phrase[0]),
            g_pcm_buffer + total2,
            MAX_TEST_SAMPLES - total2,
            26.0f);
        total2 += wrote;
        std::printf("  Rendered mode %-8s -> f0=%.1f Hz, speed=%.2fx, formant=%.2fx\n",
                    emotion_mode_name(mode),
                    engine.active_voice().pitch,
                    engine.active_voice().speed,
                    engine.active_voice().formant_scale);
    }

    // Explicit pitch variation demo (low, normal, high)
    const float pitch_steps[] = {215.0f, 272.0f, 345.0f};
    const PhonemeEvent chirp[] = {
        {PhonemeId::VowelA,  150.0f, 0.96f, 1.04f, 1.00f},
        {PhonemeId::VowelI,  170.0f, 1.04f, 1.12f, 1.00f},
        {PhonemeId::Silence, 160.0f, 1.00f, 1.00f, 0.0f}
    };
    for (float p : pitch_steps) {
        EdithVoice custom = EDITH_VOICE_V1;
        custom.pitch = p;
        engine.reset_state();
        engine.set_voice(custom, EmotionMode::Normal);
        total2 += engine.render_sequence(
            chirp,
            sizeof(chirp) / sizeof(chirp[0]),
            g_pcm_buffer + total2,
            MAX_TEST_SAMPLES - total2,
            24.0f);
    }

    if (!write_wav_file("edith_phase1_emotions.wav", g_pcm_buffer, total2, SAMPLE_RATE)) {
        std::fprintf(stderr, "Error: Failed to write edith_phase1_emotions.wav\n");
        return 1;
    }

    const AudioStats st2 = analyze_pcm(g_pcm_buffer, total2);
    std::printf("\n[Test 2] edith_phase1_emotions.wav\n");
    std::printf("  Samples: %zu | Duration: %.2f s | Peak: %d | RMS: %.4f | Clips: %zu\n",
                total2, st2.duration_sec, st2.peak, st2.rms, st2.clipped);

    std::printf("\nDone! Play the generated WAV files to verify EDITH_VOICE_V1.\n");
    return 0;
}
