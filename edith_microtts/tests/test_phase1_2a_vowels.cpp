#include "edith_engine.hpp"
#include "edith_phonemes.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include "wav_writer.hpp"

#include <cmath>
#include <cstdio>

using namespace edith;

namespace {

constexpr size_t MAX_SAMPLES = SAMPLE_RATE * 10;
int16_t g_pcm[MAX_SAMPLES];

struct Stats {
    int16_t peak;
    double rms;
    size_t clips;
    double dur_sec;
};

Stats measure_pcm(const int16_t* pcm, size_t n) {
    Stats s{0, 0.0, 0, 0.0};
    if (n == 0) return s;
    double sq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const int32_t v = pcm[i];
        const int32_t av = (v < 0) ? -v : v;
        if (av > s.peak) s.peak = static_cast<int16_t>(av);
        if (av >= 32760) ++s.clips;
        const double nf = static_cast<double>(v) / 32768.0;
        sq += nf * nf;
    }
    s.rms = std::sqrt(sq / static_cast<double>(n));
    s.dur_sec = static_cast<double>(n) / static_cast<double>(SAMPLE_RATE);
    return s;
}

bool append_seq(EdithEngine& engine,
                const PhonemeEvent* evs,
                size_t count,
                size_t& cursor,
                float trans_ms,
                size_t& out_start,
                size_t& out_end) {
    engine.reset_state();
    out_start = cursor;
    const size_t wrote = engine.render_sequence(evs, count, g_pcm + cursor, MAX_SAMPLES - cursor, trans_ms);
    if (wrote == 0) return false;
    cursor += wrote;
    out_end = cursor;
    return true;
}

bool test_isolated_vowels(EdithEngine& engine) {
    std::printf("\n[Phase 1.2A Test 1] Isolated Vowels (/a/, /e/, /i/, /o/, /u/) -> build_phase1_2a/vowels_1_2a.wav\n");
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    size_t cursor = 0;
    size_t s0[5]{}, s1[5]{};
    const char* names[5] = {"/a/", "/e/", "/i/", "/o/", "/u/"};

    const PhonemeEvent ev_a[] = {{PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelA, 280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_e[] = {{PhonemeId::VowelE,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_i[] = {{PhonemeId::VowelI,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_o[] = {{PhonemeId::VowelO,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_u[] = {{PhonemeId::VowelU,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};

    if (!append_seq(engine, ev_a, 3, cursor, 26.0f, s0[0], s1[0])) return false;
    if (!append_seq(engine, ev_e, 2, cursor, 26.0f, s0[1], s1[1])) return false;
    if (!append_seq(engine, ev_i, 2, cursor, 26.0f, s0[2], s1[2])) return false;
    if (!append_seq(engine, ev_o, 2, cursor, 26.0f, s0[3], s1[3])) return false;
    if (!append_seq(engine, ev_u, 2, cursor, 26.0f, s0[4], s1[4])) return false;

    double min_rms = 10.0, max_rms = 0.0;
    for (int k = 0; k < 5; ++k) {
        const Stats st = measure_pcm(g_pcm + s0[k], s1[k] - s0[k]);
        if (st.rms < min_rms) min_rms = st.rms;
        if (st.rms > max_rms) max_rms = st.rms;
        std::printf("  Vowel %-4s | peak=%5d | rms=%.4f | clips=%zu\n", names[k], st.peak, st.rms, st.clips);
        if (st.clips > 0) return false;
    }

    const double ratio = (min_rms > 0.0) ? (max_rms / min_rms) : 999.0;
    std::printf("  Loudness spread (max/min RMS ratio) = %.2fx (target <= 1.60x)\n", ratio);

    // Verify exact zero silence in lead-in (120 ms)
    const size_t sil_samples = static_cast<size_t>(120.0f * static_cast<float>(SAMPLE_RATE) / 1000.0f);
    for (size_t i = 0; i < sil_samples; ++i) {
        if (g_pcm[i] != 0) {
            std::fprintf(stderr, "FAIL: Silence not exact zero at sample %zu\n", i);
            return false;
        }
    }

    const Stats tot = measure_pcm(g_pcm, cursor);
    std::printf("  TOTAL: %zu samples (%.2fs), peak=%d, rms=%.4f, clips=%zu\n",
                cursor, tot.dur_sec, tot.peak, tot.rms, tot.clips);

    return write_wav_file("build_phase1_2a/vowels_1_2a.wav", g_pcm, cursor, SAMPLE_RATE);
}

bool test_vowel_sequences(EdithEngine& engine) {
    std::printf("\n[Phase 1.2A Test 2] Connected Vowel Sequences -> build_phase1_2a/vowel_sequence_1_2a.wav\n");
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    engine.reset_state();

    const PhonemeEvent seq[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.0f},
        // Smooth 5-vowel progression: /a/ -> /e/ -> /i/ -> /o/ -> /u/
        {PhonemeId::VowelA,  210.0f, 1.00f, 1.02f, 1.00f},
        {PhonemeId::VowelE,  200.0f, 1.02f, 1.05f, 1.00f},
        {PhonemeId::VowelI,  210.0f, 1.05f, 1.08f, 1.00f},
        {PhonemeId::VowelO,  210.0f, 1.04f, 1.00f, 1.00f},
        {PhonemeId::VowelU,  240.0f, 1.00f, 0.96f, 1.00f},
        {PhonemeId::Silence, 220.0f, 1.00f, 1.00f, 0.0f},
        // Alternating front/back contrast: /i/ -> /a/ -> /u/ -> /e/ -> /o/
        {PhonemeId::VowelI,  200.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::VowelA,  200.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::VowelU,  210.0f, 0.98f, 0.96f, 1.00f},
        {PhonemeId::VowelE,  200.0f, 1.00f, 1.04f, 1.00f},
        {PhonemeId::VowelO,  240.0f, 1.04f, 1.08f, 1.00f},
        {PhonemeId::Silence, 150.0f, 1.00f, 1.00f, 0.0f}
    };

    const size_t n = engine.render_sequence(seq, sizeof(seq) / sizeof(seq[0]), g_pcm, MAX_SAMPLES, 28.0f);
    const Stats st = measure_pcm(g_pcm, n);
    std::printf("  Samples: %zu (%.2fs) | peak=%d | rms=%.4f | clips=%zu\n",
                n, st.dur_sec, st.peak, st.rms, st.clips);
    if (n == 0 || st.clips > 0) return false;

    return write_wav_file("build_phase1_2a/vowel_sequence_1_2a.wav", g_pcm, n, SAMPLE_RATE);
}

bool test_vowels_across_emotions(EdithEngine& engine) {
    std::printf("\n[Phase 1.2A Test 3] Vowels Across Emotion Modes -> build_phase1_2a/vowels_emotions_1_2a.wav\n");

    const PhonemeEvent seq[] = {
        {PhonemeId::Silence, 80.0f,  1.00f, 1.00f, 0.0f},
        {PhonemeId::VowelA,  160.0f, 1.00f, 1.03f, 1.00f},
        {PhonemeId::VowelI,  160.0f, 1.03f, 1.06f, 1.00f},
        {PhonemeId::VowelU,  170.0f, 1.00f, 0.96f, 1.00f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.0f}
    };

    const EmotionMode modes[] = {
        EmotionMode::Normal,
        EmotionMode::Happy,
        EmotionMode::Sleepy,
        EmotionMode::Sad,
        EmotionMode::Excited
    };

    size_t cursor = 0;
    for (EmotionMode m : modes) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, m);
        const size_t wrote = engine.render_sequence(
            seq, sizeof(seq) / sizeof(seq[0]), g_pcm + cursor, MAX_SAMPLES - cursor, 26.0f);
        if (wrote == 0) return false;
        const Stats st = measure_pcm(g_pcm + cursor, wrote);
        std::printf("  Mode %-8s | f0=%.1f Hz | peak=%5d | rms=%.4f | clips=%zu\n",
                    emotion_mode_name(m), engine.active_voice().pitch, st.peak, st.rms, st.clips);
        if (st.clips > 0) return false;
        cursor += wrote;
    }

    return write_wav_file("build_phase1_2a/vowels_emotions_1_2a.wav", g_pcm, cursor, SAMPLE_RATE);
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2A: Vowel Clarity Verification ===\n");
    std::printf("sizeof(EdithEngine) = %zu bytes | Voice f0 = %.1f Hz | Formant scale = %.2fx\n",
                sizeof(EdithEngine), EDITH_VOICE_V1.pitch, EDITH_VOICE_V1.formant_scale);

    EdithEngine engine;
    bool ok = true;
    ok = test_isolated_vowels(engine) && ok;
    ok = test_vowel_sequences(engine) && ok;
    ok = test_vowels_across_emotions(engine) && ok;

    if (!ok) {
        std::fprintf(stderr, "Phase 1.2A verification FAILED.\n");
        return 1;
    }
    std::printf("\nALL PHASE 1.2A TESTS PASSED.\n");
    return 0;
}
