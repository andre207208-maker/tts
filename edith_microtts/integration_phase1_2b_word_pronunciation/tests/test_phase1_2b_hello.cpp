#include "edith_engine.hpp"
#include "edith_phonemes.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include "wav_writer.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace edith;

namespace {

constexpr float TWO_PI_F = 6.28318530717958647692f;
constexpr size_t MAX_PCM = SAMPLE_RATE * 16;

int16_t g_pcm[MAX_PCM];
int16_t g_old_pcm[MAX_PCM];
int16_t g_comb_pcm[MAX_PCM];
int16_t g_ab_pcm[MAX_PCM * 2];

struct PcmStats {
    int16_t peak;
    double rms;
    double dc;
    size_t clips;
};

bool check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        return false;
    }
    return true;
}

int32_t abs_i32(int32_t v) {
    return (v < 0) ? -v : v;
}

PcmStats measure_pcm(const int16_t* pcm, size_t n) {
    PcmStats s{0, 0.0, 0.0, 0};
    if (n == 0) return s;
    double sq = 0.0;
    double sum = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const int32_t v = pcm[i];
        const int32_t av = abs_i32(v);
        if (av > s.peak) s.peak = static_cast<int16_t>(av);
        if (av >= 32760) ++s.clips;
        const double nf = static_cast<double>(v) / 32768.0;
        sq += nf * nf;
        sum += nf;
    }
    s.rms = std::sqrt(sq / static_cast<double>(n));
    s.dc = sum / static_cast<double>(n);
    return s;
}

int16_t max_abs_delta(const int16_t* pcm, size_t start, size_t end) {
    int32_t max_d = 0;
    for (size_t i = start + 1; i < end; ++i) {
        const int32_t d = abs_i32(static_cast<int32_t>(pcm[i]) - static_cast<int32_t>(pcm[i - 1]));
        if (d > max_d) max_d = d;
    }
    return static_cast<int16_t>(max_d);
}

size_t read_wav_mono16(const char* path, int16_t* out, size_t max_samples, uint32_t& out_sr) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return 0;
    uint8_t hdr[44];
    if (std::fread(hdr, 1, 44, f) != 44 ||
        std::memcmp(hdr, "RIFF", 4) != 0 ||
        std::memcmp(hdr + 8, "WAVE", 4) != 0) {
        std::fclose(f);
        return 0;
    }
    const uint16_t ch = static_cast<uint16_t>(hdr[22]) | (static_cast<uint16_t>(hdr[23]) << 8);
    out_sr = static_cast<uint32_t>(hdr[24]) |
             (static_cast<uint32_t>(hdr[25]) << 8) |
             (static_cast<uint32_t>(hdr[26]) << 16) |
             (static_cast<uint32_t>(hdr[27]) << 24);
    const uint16_t bps = static_cast<uint16_t>(hdr[34]) | (static_cast<uint16_t>(hdr[35]) << 8);
    if (ch != 1 || bps != 16) {
        std::fclose(f);
        return 0;
    }
    const uint32_t data_bytes = static_cast<uint32_t>(hdr[40]) |
                                (static_cast<uint32_t>(hdr[41]) << 8) |
                                (static_cast<uint32_t>(hdr[42]) << 16) |
                                (static_cast<uint32_t>(hdr[43]) << 24);
    size_t count = static_cast<size_t>(data_bytes / 2u);
    if (count > max_samples) count = max_samples;
    for (size_t i = 0; i < count; ++i) {
        uint8_t b[2];
        if (std::fread(b, 1, 2, f) != 2) {
            count = i;
            break;
        }
        const uint16_t u = static_cast<uint16_t>(b[0]) | (static_cast<uint16_t>(b[1]) << 8);
        out[i] = static_cast<int16_t>(u);
    }
    std::fclose(f);
    return count;
}

double dft_mag_i16(const int16_t* x, size_t n, float freq_hz) {
    double re = 0.0, im = 0.0;
    const double w = static_cast<double>(TWO_PI_F) * static_cast<double>(freq_hz) /
                     static_cast<double>(SAMPLE_RATE);
    for (size_t i = 0; i < n; ++i) {
        const double win = 0.5 - 0.5 * std::cos(static_cast<double>(TWO_PI_F) *
                                                static_cast<double>(i) /
                                                static_cast<double>(n));
        const double v = (static_cast<double>(x[i]) / 32768.0) * win;
        re += v * std::cos(w * static_cast<double>(i));
        im += v * std::sin(w * static_cast<double>(i));
    }
    return 4.0 * std::hypot(re, im) / static_cast<double>(n);
}

float estimate_spectral_peak(const int16_t* x, size_t n, float lo_hz, float hi_hz, float step_hz) {
    double best = -1.0;
    float best_hz = lo_hz;
    for (float f = lo_hz; f <= hi_hz + 0.01f; f += step_hz) {
        const double m = dft_mag_i16(x, n, f);
        if (m > best) {
            best = m;
            best_hz = f;
        }
    }
    return best_hz;
}

size_t expected_samples_for(const PhonemeEvent* evs, size_t count, float speed) {
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        float ms = evs[i].duration_ms / speed;
        if (ms < 12.0f) ms = 12.0f;
        if (ms > 3000.0f) ms = 3000.0f;
        uint32_t s = static_cast<uint32_t>(ms * static_cast<float>(SAMPLE_RATE) / 1000.0f);
        if (s == 0u) s = 1u;
        total += s;
    }
    return total;
}

bool generate_all_hello_wavs() {
    std::printf("\n[1] Generating Phase 1.2B Word-Level HELLO Comparison WAVs\n");

    // 1. Copy authentic baseline V4 he-lo WAV into build/hello_old_v4.wav
    uint32_t old_sr = 0;
    const size_t n_old = read_wav_mono16("../integration_phase1_2a_v4/build/v4_he_lo.wav", g_old_pcm, MAX_PCM, old_sr);
    if (!check(n_old > 0 && old_sr == SAMPLE_RATE, "read authentic ../integration_phase1_2a_v4/build/v4_he_lo.wav")) {
        return false;
    }
    if (!check(write_wav_file("build/hello_old_v4.wav", g_old_pcm, n_old, SAMPLE_RATE),
               "write build/hello_old_v4.wav")) {
        return false;
    }
    const PcmStats st_old = measure_pcm(g_old_pcm, n_old);
    std::printf("  hello_old_v4.wav       : %zu samples (%.1f ms) | peak=%5d | rms=%.4f | clips=%zu\n",
                n_old, 1000.0 * static_cast<double>(n_old) / SAMPLE_RATE, st_old.peak, st_old.rms, st_old.clips);

    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    // 2. Schwa only (replacing VowelE with short unstressed VowelSchwa, keeping old ConsH/ConsL/VowelO)
    const PhonemeEvent seq_schwa[] = {
        {PhonemeId::Silence,    100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,       85.0f, 1.00f, 1.02f, 0.90f},
        {PhonemeId::VowelSchwa,  65.0f, 0.98f, 1.00f, 0.72f},
        {PhonemeId::ConsL,       95.0f, 1.02f, 1.06f, 0.95f},
        {PhonemeId::VowelO,     250.0f, 1.06f, 1.02f, 1.08f},
        {PhonemeId::Silence,    180.0f, 1.00f, 1.00f, 0.00f}
    };
    engine.reset_state();
    const size_t n_schwa = engine.render_sequence(seq_schwa, sizeof(seq_schwa) / sizeof(seq_schwa[0]),
                                                  g_pcm, MAX_PCM, 26.0f);
    const PcmStats st_schwa = measure_pcm(g_pcm, n_schwa);
    if (!check(n_schwa == expected_samples_for(seq_schwa, 6, 1.0f) && st_schwa.clips == 0,
               "hello_schwa_only exact length & no clipping")) return false;
    if (!check(write_wav_file("build/hello_schwa_only.wav", g_pcm, n_schwa, SAMPLE_RATE),
               "write build/hello_schwa_only.wav")) return false;
    std::printf("  hello_schwa_only.wav   : %zu samples (%.1f ms) | peak=%5d | rms=%.4f | clips=%zu\n",
                n_schwa, 1000.0 * static_cast<double>(n_schwa) / SAMPLE_RATE, st_schwa.peak, st_schwa.rms, st_schwa.clips);

    // 3. Diphthong only (replacing final VowelO with DiphthongOU, keeping old ConsH/VowelE/ConsL)
    const PhonemeEvent seq_diph[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        85.0f, 1.00f, 1.02f, 0.90f},
        {PhonemeId::VowelE,      160.0f, 1.00f, 1.06f, 1.00f},
        {PhonemeId::ConsL,        95.0f, 1.06f, 1.08f, 0.95f},
        {PhonemeId::DiphthongOU, 250.0f, 1.07f, 0.96f, 1.12f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    engine.reset_state();
    const size_t n_diph = engine.render_sequence(seq_diph, sizeof(seq_diph) / sizeof(seq_diph[0]),
                                                 g_pcm, MAX_PCM, 26.0f);
    const PcmStats st_diph = measure_pcm(g_pcm, n_diph);
    if (!check(n_diph == expected_samples_for(seq_diph, 6, 1.0f) && st_diph.clips == 0,
               "hello_diphthong_only exact length & no clipping")) return false;
    if (!check(write_wav_file("build/hello_diphthong_only.wav", g_pcm, n_diph, SAMPLE_RATE),
               "write build/hello_diphthong_only.wav")) return false;
    std::printf("  hello_diphthong_only.wav: %zu samples (%.1f ms) | peak=%5d | rms=%.4f | clips=%zu\n",
                n_diph, 1000.0 * static_cast<double>(n_diph) / SAMPLE_RATE, st_diph.peak, st_diph.rms, st_diph.clips);

    // 4 & 5. Full combined /həˈloʊ/ (Schwa + DiphthongOU + Coarticulated /h/ & /l/ + Word Prosody)
    const PhonemeEvent seq_hello[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        48.0f, 0.95f, 0.96f, 0.68f},
        {PhonemeId::VowelSchwa,   60.0f, 0.96f, 0.99f, 0.72f},
        {PhonemeId::ConsL,        65.0f, 0.99f, 1.07f, 0.88f},
        {PhonemeId::DiphthongOU, 265.0f, 1.07f, 0.96f, 1.12f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    engine.reset_state();
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    const size_t n_comb = engine.render_sequence(seq_hello, sizeof(seq_hello) / sizeof(seq_hello[0]),
                                                 g_comb_pcm, MAX_PCM, 24.0f);
    const PcmStats st_comb = measure_pcm(g_comb_pcm, n_comb);
    if (!check(n_comb == expected_samples_for(seq_hello, 6, 1.0f) && st_comb.clips == 0,
               "hello_combined exact length & no clipping")) return false;
    if (!check(write_wav_file("build/hello_combined.wav", g_comb_pcm, n_comb, SAMPLE_RATE),
               "write build/hello_combined.wav")) return false;
    if (!check(write_wav_file("build/hello_normal.wav", g_comb_pcm, n_comb, SAMPLE_RATE),
               "write build/hello_normal.wav")) return false;
    std::printf("  hello_combined/normal  : %zu samples (%.1f ms) | peak=%5d | rms=%.4f | clips=%zu\n",
                n_comb, 1000.0 * static_cast<double>(n_comb) / SAMPLE_RATE, st_comb.peak, st_comb.rms, st_comb.clips);

    // 6. Slow articulation version (speed = 0.72x)
    EdithVoice slow_voice = EDITH_VOICE_V1;
    slow_voice.speed = 0.72f;
    engine.reset_state();
    engine.set_voice(slow_voice, EmotionMode::Normal);
    const size_t n_slow = engine.render_sequence(seq_hello, sizeof(seq_hello) / sizeof(seq_hello[0]),
                                                 g_pcm, MAX_PCM, 24.0f);
    const PcmStats st_slow = measure_pcm(g_pcm, n_slow);
    if (!check(n_slow == expected_samples_for(seq_hello, 6, slow_voice.speed) && st_slow.clips == 0,
               "hello_slow exact scaled length & no clipping")) return false;
    if (!check(n_slow > n_comb + 3000, "hello_slow noticeably slower than hello_normal")) return false;
    if (!check(write_wav_file("build/hello_slow.wav", g_pcm, n_slow, SAMPLE_RATE),
               "write build/hello_slow.wav")) return false;
    std::printf("  hello_slow.wav         : %zu samples (%.1f ms) | peak=%5d | rms=%.4f | clips=%zu\n",
                n_slow, 1000.0 * static_cast<double>(n_slow) / SAMPLE_RATE, st_slow.peak, st_slow.rms, st_slow.clips);

    // 7. A/B Comparison WAV: [old_v4, 250ms silence, combined, 350ms silence, old_v4, 250ms silence, combined]
    size_t ab_cur = 0;
    const size_t gap_short = static_cast<size_t>(0.25f * SAMPLE_RATE);
    const size_t gap_long  = static_cast<size_t>(0.35f * SAMPLE_RATE);
    for (int rep = 0; rep < 2; ++rep) {
        for (size_t i = 0; i < n_old && ab_cur < MAX_PCM * 2; ++i) g_ab_pcm[ab_cur++] = g_old_pcm[i];
        for (size_t i = 0; i < gap_short && ab_cur < MAX_PCM * 2; ++i) g_ab_pcm[ab_cur++] = 0;
        for (size_t i = 0; i < n_comb && ab_cur < MAX_PCM * 2; ++i) g_ab_pcm[ab_cur++] = g_comb_pcm[i];
        if (rep == 0) {
            for (size_t i = 0; i < gap_long && ab_cur < MAX_PCM * 2; ++i) g_ab_pcm[ab_cur++] = 0;
        }
    }
    if (!check(write_wav_file("build/he-lo-vs-hello.wav", g_ab_pcm, ab_cur, SAMPLE_RATE),
               "write build/he-lo-vs-hello.wav")) return false;
    std::printf("  he-lo-vs-hello.wav     : %zu samples (%.2f s)\n",
                ab_cur, static_cast<double>(ab_cur) / SAMPLE_RATE);
    return true;
}

bool test_acoustic_trajectory_and_prosody() {
    std::printf("\n[2] Acoustic Trajectory, Diphthong Glide & Word Prosody Verification\n");

    const size_t s_sil0 = static_cast<size_t>(100.0f * SAMPLE_RATE / 1000.0f);
    const size_t n_h    = static_cast<size_t>(48.0f  * SAMPLE_RATE / 1000.0f);
    const size_t n_sch  = static_cast<size_t>(60.0f  * SAMPLE_RATE / 1000.0f);
    const size_t n_l    = static_cast<size_t>(65.0f  * SAMPLE_RATE / 1000.0f);
    const size_t n_ou   = static_cast<size_t>(265.0f * SAMPLE_RATE / 1000.0f);
    const size_t s_sil1 = s_sil0 + n_h + n_sch + n_l + n_ou;
    const size_t n_sil1 = static_cast<size_t>(180.0f * SAMPLE_RATE / 1000.0f);

    // Exact-zero silence lead-in & trailing
    for (size_t i = 0; i < s_sil0; ++i) {
        if (!check(g_comb_pcm[i] == 0, "lead silence must be exact 0")) return false;
    }
    for (size_t i = s_sil1; i < s_sil1 + n_sil1; ++i) {
        if (!check(g_comb_pcm[i] == 0, "trailing silence must be exact 0")) return false;
    }

    // No unwanted mid-word silence/dropout across /ə/ -> /l/ -> /oʊ/
    const size_t s_sch = s_sil0 + n_h;
    const size_t s_l   = s_sch + n_sch;
    const size_t s_ou  = s_l + n_l;

    const PcmStats st_h   = measure_pcm(g_comb_pcm + s_sil0, n_h);
    const PcmStats st_sch = measure_pcm(g_comb_pcm + s_sch,  n_sch);
    const PcmStats st_l   = measure_pcm(g_comb_pcm + s_l,    n_l);
    const PcmStats st_ou  = measure_pcm(g_comb_pcm + s_ou,   n_ou);

    // Verify no silent 10ms frame anywhere from steady /@/ nucleus through /oU/
    const size_t win10 = SAMPLE_RATE / 100;
    double min_mid_rms = 10.0;
    for (size_t p = s_sch + (n_sch / 3); p + win10 <= s_ou + n_ou - 400; p += win10 / 2) {
        const PcmStats st_w = measure_pcm(g_comb_pcm + p, win10);
        if (st_w.rms < min_mid_rms) min_mid_rms = st_w.rms;
    }

    // Verify smooth transitions without seam spikes
    const int16_t d_h_sch  = max_abs_delta(g_comb_pcm, s_sch - 3, s_sch + 3);
    const int16_t d_sch_l  = max_abs_delta(g_comb_pcm, s_l - 3, s_l + 3);
    const int16_t d_l_ou   = max_abs_delta(g_comb_pcm, s_ou - 3, s_ou + 3);
    const int16_t d_ou_mid = max_abs_delta(g_comb_pcm, s_ou + n_ou / 2 - 60, s_ou + n_ou / 2 + 60);

    std::printf("  Segment RMS: /h/=%.4f, /@/=%.4f, /l/=%.4f, /oU/=%.4f (min 10ms mid=%.4f)\n",
                st_h.rms, st_sch.rms, st_l.rms, st_ou.rms, min_mid_rms);
    std::printf("  Seam deltas: h->@=%d, @->l=%d, l->oU=%d (steady /oU/ max delta=%d)\n",
                d_h_sch, d_sch_l, d_l_ou, d_ou_mid);

    if (!check(min_mid_rms > 0.065, "continuous voiced energy across /@/-/l/-/oU/ without mid-word dip")) return false;
    if (!check(st_ou.rms > st_sch.rms * 1.15, "stressed syllable 2 (/oU/) louder than unstressed /@/")) return false;
    if (!check(d_h_sch < d_ou_mid + 1800 && d_sch_l < d_ou_mid + 1800 && d_l_ou < d_ou_mid + 1800,
               "no abrupt step spikes at phoneme boundaries")) return false;

    // Verify time-varying diphthong glide [o -> U] inside single DiphthongOU event
    const size_t dft_n = 768;
    const float f1_onset = estimate_spectral_peak(g_comb_pcm + s_ou + 220, dft_n, 220.0f, 750.0f, 10.0f);
    const float f1_end   = estimate_spectral_peak(g_comb_pcm + s_ou + n_ou - dft_n - 440, dft_n, 220.0f, 750.0f, 10.0f);
    const float f2_onset = estimate_spectral_peak(g_comb_pcm + s_ou + 220, dft_n, 750.0f, 1450.0f, 15.0f);
    const float f2_end   = estimate_spectral_peak(g_comb_pcm + s_ou + n_ou - dft_n - 440, dft_n, 750.0f, 1450.0f, 15.0f);
    std::printf("  DiphthongOU trajectory: onset(F1=%.0fHz, F2=%.0fHz) -> end(F1=%.0fHz, F2=%.0fHz)\n",
                f1_onset, f2_onset, f1_end, f2_end);
    if (!check(f1_end < f1_onset - 120.0f, "DiphthongOU F1 glides downward from [o] toward [U]")) return false;
    if (!check(f2_end < f2_onset - 120.0f, "DiphthongOU F2 glides downward from [o] toward [U]")) return false;

    return true;
}

bool test_emotions_stability_and_v4_preservation() {
    std::printf("\n[3] Emotion Modes, Long-Run Stability, Memory & V4 Vowel Preservation\n");
    EdithEngine engine;
    const PhonemeEvent seq_hello[] = {
        {PhonemeId::Silence,      60.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        48.0f, 0.95f, 0.96f, 0.68f},
        {PhonemeId::VowelSchwa,   60.0f, 0.96f, 0.99f, 0.72f},
        {PhonemeId::ConsL,        65.0f, 0.99f, 1.07f, 0.88f},
        {PhonemeId::DiphthongOU, 265.0f, 1.07f, 0.96f, 1.12f},
        {PhonemeId::Silence,     120.0f, 1.00f, 1.00f, 0.00f}
    };

    const EmotionMode modes[5] = {
        EmotionMode::Normal, EmotionMode::Happy, EmotionMode::Sleepy, EmotionMode::Sad, EmotionMode::Excited
    };
    for (EmotionMode m : modes) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, m);
        const size_t w = engine.render_sequence(seq_hello, 6, g_pcm, MAX_PCM, 24.0f);
        const PcmStats st = measure_pcm(g_pcm, w);
        std::printf("  Emotion %-7s | f0=%5.1fHz speed=%.2fx | samples=%zu | peak=%5d | rms=%.4f | clips=%zu\n",
                    emotion_mode_name(m), engine.active_voice().pitch, engine.active_voice().speed,
                    w, st.peak, st.rms, st.clips);
        if (!check(w > 0 && st.clips == 0 && st.peak > 2000, "emotion renders clean hello")) return false;
    }

    // 30s stability test of repeated hello rendering
    engine.reset_state();
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    double rms0 = 0.0, rms_last = 0.0;
    size_t total_clips = 0;
    for (int rep = 0; rep < 50; ++rep) {
        const size_t w = engine.render_sequence(seq_hello, 6, g_pcm, MAX_PCM, 24.0f);
        const PcmStats st = measure_pcm(g_pcm, w);
        total_clips += st.clips;
        if (rep == 0) rms0 = st.rms;
        if (rep == 49) rms_last = st.rms;
    }
    std::printf("  50x continuous hello (~31s): clips=%zu | rms(0)=%.4f vs rms(49)=%.4f\n",
                total_clips, rms0, rms_last);
    if (!check(total_clips == 0 && std::fabs(rms0 - rms_last) < 0.005,
               "continuous repeated hello is stable without drift or clipping")) return false;

    // Verify zero-RAM growth & V4 5-vowel preservation vs V4 reference WAV
    std::printf("  sizeof(EdithEngine) = %zu bytes (baseline = 348 bytes)\n", sizeof(EdithEngine));
    if (!check(sizeof(EdithEngine) == 348u, "EdithEngine RAM size preserved at 348 bytes")) return false;

    const PhonemeEvent ev_a[] = {{PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelA, 280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_e[] = {{PhonemeId::VowelE,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_i[] = {{PhonemeId::VowelI,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_o[] = {{PhonemeId::VowelO,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_u[] = {{PhonemeId::VowelU,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent* list[] = {ev_a, ev_e, ev_i, ev_o, ev_u};
    const size_t counts[] = {3, 2, 2, 2, 2};
    size_t cur = 0;
    for (int k = 0; k < 5; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        cur += engine.render_sequence(list[k], counts[k], g_pcm + cur, MAX_PCM - cur, 26.0f);
    }
    uint32_t v4_sr = 0;
    const size_t n_v4 = read_wav_mono16("../integration_phase1_2a_v4/build/old_vs_v4_vowels.wav",
                                        g_ab_pcm, MAX_PCM * 2, v4_sr);
    if (!check(n_v4 > 0 && v4_sr == SAMPLE_RATE, "read V4 vowel comparison WAV")) return false;
    // Compare isolated V4 reference directly against experimental V4 WAV
    const size_t n_ref = read_wav_mono16("../build_phase1_2a_fix/v4_new_osc_new_fmt_272.wav",
                                         g_old_pcm, MAX_PCM, v4_sr);
    if (!check(n_ref == cur, "read V4 5-vowel reference")) return false;
    size_t diffs = 0;
    for (size_t i = 0; i < cur; ++i) {
        if (g_pcm[i] != g_old_pcm[i]) ++diffs;
    }
    std::printf("  V4 5-vowel preservation parity: %zu / %zu differing samples\n", diffs, cur);
    if (!check(diffs == 0, "V4 5 vowels remain 100%% bit-exact")) return false;

    // CPU cost check
    const auto t0 = std::chrono::steady_clock::now();
    size_t bench_samples = 0;
    for (int i = 0; i < 100; ++i) {
        engine.reset_state();
        bench_samples += engine.render_sequence(seq_hello, 6, g_pcm, MAX_PCM, 24.0f);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
    const double ms_per_s = us / ((static_cast<double>(bench_samples) / SAMPLE_RATE) * 1000.0);
    std::printf("  Host x86_64 CPU cost: %.3f ms / 1.0s audio (%.1fx realtime)\n",
                ms_per_s, 1000.0 / ms_per_s);

    return true;
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2B Word-Level HELLO (/h@'loU/) Test Suite ===\n");
    bool ok = true;
    ok = generate_all_hello_wavs() && ok;
    ok = test_acoustic_trajectory_and_prosody() && ok;
    ok = test_emotions_stability_and_v4_preservation() && ok;

    if (!ok) {
        std::fprintf(stderr, "\nPHASE 1.2B HELLO TEST SUITE FAILED.\n");
        return 1;
    }
    std::printf("\nALL PHASE 1.2B HELLO TESTS PASSED.\n");
    return 0;
}
