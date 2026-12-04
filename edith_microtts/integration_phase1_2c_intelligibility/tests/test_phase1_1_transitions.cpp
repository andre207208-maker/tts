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

constexpr size_t MAX_BUF = SAMPLE_RATE * 6;
int16_t g_buf[MAX_BUF];

int32_t abs_i32(int32_t v) {
    return (v < 0) ? -v : v;
}

bool check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        return false;
    }
    return true;
}

size_t count_clips(const int16_t* pcm, size_t n) {
    size_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        if (abs_i32(pcm[i]) >= 32760) {
            ++c;
        }
    }
    return c;
}

int16_t max_abs_delta(const int16_t* pcm, size_t start, size_t end) {
    int32_t max_d = 0;
    for (size_t i = start + 1; i < end; ++i) {
        const int32_t d = abs_i32(static_cast<int32_t>(pcm[i]) - static_cast<int32_t>(pcm[i - 1]));
        if (d > max_d) {
            max_d = d;
        }
    }
    return static_cast<int16_t>(max_d);
}

bool test_silence_exact_zero() {
    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    // 1) Pure silence
    const PhonemeEvent pure_sil[] = {
        {PhonemeId::Silence, 150.0f, 1.0f, 1.0f, 0.0f}
    };
    const size_t n_pure = engine.render_sequence(pure_sil, 1, g_buf, MAX_BUF, 26.0f);
    if (!check(n_pure > 0, "pure silence wrote samples")) return false;
    for (size_t i = 0; i < n_pure; ++i) {
        if (!check(g_buf[i] == 0, "pure silence sample must be exact 0")) return false;
    }

    // 2) Sound -> Silence -> Sound exact boundary check
    engine.reset_state();
    const PhonemeEvent sandwich[] = {
        {PhonemeId::VowelA,  120.0f, 1.0f, 1.0f, 1.0f},
        {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::VowelI,  120.0f, 1.0f, 1.0f, 1.0f}
    };
    const size_t n_a = static_cast<size_t>(120.0f * static_cast<float>(SAMPLE_RATE) / 1000.0f);
    const size_t n_s = static_cast<size_t>(100.0f * static_cast<float>(SAMPLE_RATE) / 1000.0f);
    const size_t n_tot = engine.render_sequence(sandwich, 3, g_buf, MAX_BUF, 26.0f);

    if (!check(n_tot > n_a + n_s, "sandwich rendered all 3 events")) return false;
    for (size_t i = n_a; i < n_a + n_s; ++i) {
        if (!check(g_buf[i] == 0, "middle silence window must be exact 0")) return false;
    }
    // First sample of VowelI after silence starts softly from 0 envelope
    if (!check(abs_i32(g_buf[n_a + n_s]) < 350, "post-silence onset must start softly")) return false;

    std::printf("PASS: test_silence_exact_zero (pure=%zu, middle_sil=%zu samples)\n", n_pure, n_s);
    return true;
}

bool test_head_tail_transitions() {
    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    const PhonemeEvent seq[] = {
        {PhonemeId::Silence, 60.0f,  1.00f, 1.00f, 0.0f},
        {PhonemeId::ConsM,   100.0f, 0.98f, 1.02f, 0.95f},
        {PhonemeId::VowelA,  180.0f, 1.02f, 1.08f, 1.00f},
        {PhonemeId::VowelI,  180.0f, 1.08f, 1.12f, 1.00f},
        {PhonemeId::ConsZ,   140.0f, 1.00f, 1.00f, 0.95f},
        {PhonemeId::VowelU,  200.0f, 1.04f, 0.98f, 1.00f},
        {PhonemeId::Silence, 80.0f,  1.00f, 1.00f, 0.0f}
    };

    const size_t n = engine.render_sequence(seq, sizeof(seq) / sizeof(seq[0]), g_buf, MAX_BUF, 28.0f);
    if (!check(n > 0, "transition sequence rendered samples")) return false;
    if (!check(count_clips(g_buf, n) == 0, "transition sequence has 0 clipped samples")) return false;

    // Check internal transition boundaries do not exhibit large step discontinuities
    const size_t s0 = static_cast<size_t>(60.0f * 22050.0f / 1000.0f);   // Silence -> ConsM
    const size_t n_m = static_cast<size_t>(100.0f * 22050.0f / 1000.0f); // ConsM len
    const size_t s1 = s0 + n_m;                                          // ConsM -> VowelA
    const size_t n_a = static_cast<size_t>(180.0f * 22050.0f / 1000.0f); // VowelA len
    const size_t s2 = s1 + n_a;                                          // VowelA -> VowelI
    const size_t trans_n = static_cast<size_t>(28.0f * 22050.0f / 1000.0f);

    const int16_t max_d = max_abs_delta(g_buf, s0, s2 + n_a);
    const int16_t d_a_mid = max_abs_delta(g_buf, s1 + n_a / 2 - 45, s1 + n_a / 2 + 45);
    const int16_t d_i_mid = max_abs_delta(g_buf, s2 + n_a / 2 - 45, s2 + n_a / 2 + 45);
    const int16_t d_ref = (d_i_mid > d_a_mid) ? d_i_mid : d_a_mid;
    const int16_t d_m_a = max_abs_delta(g_buf, s1 - 2, s1 + 2);
    const int16_t d_a_head_end = max_abs_delta(g_buf, s1 + trans_n - 2, s1 + trans_n + 2);
    const int16_t d_a_tail_start = max_abs_delta(g_buf, s2 - trans_n - 2, s2 - trans_n + 2);
    const int16_t d_a_i = max_abs_delta(g_buf, s2 - 2, s2 + 2);

    std::printf("  [diag] max_d=%d, vowel_a_mid=%d, vowel_i_mid=%d, seams=[%d, %d, %d, %d]\n",
                max_d, d_a_mid, d_i_mid, d_m_a, d_a_head_end, d_a_tail_start, d_a_i);

    if (!check(max_d <= d_ref + 800, "no sharp step spikes beyond steady vowel resonance slope")) return false;
    if (!check(d_m_a <= d_a_mid && d_a_i <= d_ref, "phoneme seam deltas stay within normal interior slope")) return false;
    if (!check(d_a_head_end <= d_a_mid + 500 && d_a_tail_start <= d_a_mid + 500,
               "head-end and tail-start ramp seams do not exceed normal vowel glottal slope")) return false;

    if (!check(write_wav_file("build/phase1_1_test_transitions.wav", g_buf, n, SAMPLE_RATE),
               "write build/phase1_1_test_transitions.wav")) {
        return false;
    }

    std::printf("PASS: test_head_tail_transitions (samples=%zu, max_voiced_delta=%d, seams=[%d,%d,%d,%d], clips=0)\n",
                n, max_d, d_m_a, d_a_head_end, d_a_tail_start, d_a_i);
    return true;
}

bool test_short_phonemes_and_truncation() {
    EdithEngine engine;

    // High speed + tiny durations + extreme transition_ms values
    EdithVoice fast = EDITH_VOICE_V1;
    fast.speed = 2.20f;
    engine.set_voice(fast, EmotionMode::Excited);

    const PhonemeEvent tiny_seq[] = {
        {PhonemeId::VowelA,  1.0f,   1.0f, 1.05f, 1.0f},
        {PhonemeId::ConsS,   5.0f,   1.0f, 1.00f, 1.0f},
        {PhonemeId::VowelI,  12.0f,  1.0f, 1.10f, 1.0f},
        {PhonemeId::ConsM,   15.0f,  1.0f, 1.00f, 1.0f},
        {PhonemeId::Silence, 50.0f,  1.0f, 1.00f, 0.0f}
    };

    // Test tiny transition_ms and huge transition_ms
    const size_t n_a = engine.render_sequence(tiny_seq, 5, g_buf, MAX_BUF, 0.0f);
    engine.reset_state();
    const size_t n_b = engine.render_sequence(tiny_seq, 5, g_buf, MAX_BUF, 500.0f);
    if (!check(n_a > 0 && n_b > 0, "tiny sequence renders under clamped transition_ms")) return false;
    if (!check(count_clips(g_buf, n_b) == 0, "tiny sequence has 0 clips")) return false;

    if (!check(write_wav_file("build/phase1_1_test_short_phonemes.wav", g_buf, n_b, SAMPLE_RATE),
               "write build/phase1_1_test_short_phonemes.wav")) {
        return false;
    }

    // Test max_samples truncation boundaries (0, 1, 2, 3, 64, 65)
    // Specifically exercises total_samples == 1 (head + tail overlap) and block edges.
    const PhonemeEvent overlap_seq[] = {
        {PhonemeId::VowelA, 100.0f, 1.0f, 1.0f, 1.0f},
        {PhonemeId::VowelI, 100.0f, 1.0f, 1.0f, 1.0f},
        {PhonemeId::VowelU, 100.0f, 1.0f, 1.0f, 1.0f}
    };

    int16_t small_buf[128];
    const size_t caps[] = {0, 1, 2, 3, 64, 65};
    for (size_t cap : caps) {
        engine.reset_state();
        const size_t wrote = engine.render_sequence(overlap_seq, 3, small_buf, cap, 40.0f);
        if (!check(wrote == cap, "render_sequence must honor exact max_samples cap")) return false;
        if (wrote > 0 && !check(count_clips(small_buf, wrote) == 0, "small cap has 0 clips")) return false;
    }

    // Test single-sample second phoneme (head AND tail active simultaneously when total_samples==1)
    // 2205 samples for VowelA + 1 sample remaining for VowelI
    const size_t exact_one_rem = 2205u + 1u;
    int16_t edge_buf[2300];
    engine.reset_state();
    const size_t wrote_edge = engine.render_sequence(overlap_seq, 3, edge_buf, exact_one_rem, 26.0f);
    if (!check(wrote_edge == exact_one_rem, "exact 1-sample tail phoneme truncation succeeded")) return false;
    if (!check(count_clips(edge_buf, wrote_edge) == 0, "1-sample overlap phoneme has 0 clips")) return false;

    // Test nullptr / 0 count guards
    if (!check(engine.render_sequence(nullptr, 3, small_buf, 16, 26.0f) == 0, "nullptr events returns 0")) return false;
    if (!check(engine.render_sequence(overlap_seq, 0, small_buf, 16, 26.0f) == 0, "zero events returns 0")) return false;
    if (!check(engine.render_sequence(overlap_seq, 3, nullptr, 16, 26.0f) == 0, "nullptr buffer returns 0")) return false;

    std::printf("PASS: test_short_phonemes_and_truncation (caps 0..65 & 1-sample overlap verified)\n");
    return true;
}

bool test_voice_identity_and_emotions() {
    // Verify EDITH_VOICE_V1 constants remain unchanged
    if (!check(std::fabs(EDITH_VOICE_V1.pitch - 272.0f) < 1e-4f, "EDITH_VOICE_V1 pitch == 272.0f")) return false;
    if (!check(std::fabs(EDITH_VOICE_V1.speed - 1.00f) < 1e-4f, "EDITH_VOICE_V1 speed == 1.00f")) return false;
    if (!check(std::fabs(EDITH_VOICE_V1.formant_scale - 1.22f) < 1e-4f, "EDITH_VOICE_V1 formant_scale == 1.22f")) return false;

    EdithEngine engine;
    const PhonemeEvent phrase[] = {
        {PhonemeId::Silence, 50.0f,  1.00f, 1.00f, 0.0f},
        {PhonemeId::ConsH,   75.0f,  1.00f, 1.02f, 0.90f},
        {PhonemeId::VowelE,  140.0f, 1.00f, 1.08f, 1.00f},
        {PhonemeId::ConsL,   85.0f,  1.08f, 1.10f, 0.95f},
        {PhonemeId::VowelI,  180.0f, 1.10f, 1.18f, 1.05f},
        {PhonemeId::Silence, 120.0f, 1.00f, 1.00f, 0.0f}
    };

    const EmotionMode modes[] = {
        EmotionMode::Normal,
        EmotionMode::Happy,
        EmotionMode::Sleepy,
        EmotionMode::Sad,
        EmotionMode::Excited
    };

    size_t offset = 0;
    for (EmotionMode m : modes) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, m);
        const size_t wrote = engine.render_sequence(
            phrase, sizeof(phrase) / sizeof(phrase[0]),
            g_buf + offset, MAX_BUF - offset, 26.0f);
        if (!check(wrote > 0, "emotion mode produced audio")) return false;
        offset += wrote;
    }
    if (!check(count_clips(g_buf, offset) == 0, "all emotion modes have 0 clips")) return false;
    if (!check(write_wav_file("build/phase1_1_test_emotions_regression.wav", g_buf, offset, SAMPLE_RATE),
               "write build/phase1_1_test_emotions_regression.wav")) {
        return false;
    }

    std::printf("PASS: test_voice_identity_and_emotions (samples=%zu, clips=0)\n", offset);
    return true;
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.1 Transition & Boundary Test Suite ===\n");
    bool ok = true;
    ok = test_silence_exact_zero() && ok;
    ok = test_head_tail_transitions() && ok;
    ok = test_short_phonemes_and_truncation() && ok;
    ok = test_voice_identity_and_emotions() && ok;

    if (!ok) {
        std::fprintf(stderr, "Phase 1.1 test suite FAILED.\n");
        return 1;
    }
    std::printf("ALL PHASE 1.1 TESTS PASSED.\n");
    return 0;
}
