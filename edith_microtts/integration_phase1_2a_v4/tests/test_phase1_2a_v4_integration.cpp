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
int16_t g_v4_ref[MAX_PCM];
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

PcmStats measure_pcm(const int16_t* pcm, size_t n) {
    PcmStats s{0, 0.0, 0.0, 0};
    if (n == 0) return s;
    double sq = 0.0;
    double sum = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const int32_t v = pcm[i];
        const int32_t av = (v < 0) ? -v : v;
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
    out_sr = static_cast<uint32_t>(hdr[24]) |
             (static_cast<uint32_t>(hdr[25]) << 8) |
             (static_cast<uint32_t>(hdr[26]) << 16) |
             (static_cast<uint32_t>(hdr[27]) << 24);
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

double peak_dft_i16(const int16_t* x, size_t n, float center_hz, float span_hz, float step_hz, float& out_hz) {
    double best = -1.0;
    float best_hz = center_hz;
    for (float f = center_hz - span_hz; f <= center_hz + span_hz + 0.01f; f += step_hz) {
        if (f <= 20.0f) continue;
        const double m = dft_mag_i16(x, n, f);
        if (m > best) {
            best = m;
            best_hz = f;
        }
    }
    out_hz = best_hz;
    return best;
}

void measure_vowel_block(const char* tag, const int16_t* pcm) {
    const size_t mid_samples[5] = {
        static_cast<size_t>(0.260f * SAMPLE_RATE),
        static_cast<size_t>(0.760f * SAMPLE_RATE),
        static_cast<size_t>(1.260f * SAMPLE_RATE),
        static_cast<size_t>(1.760f * SAMPLE_RATE),
        static_cast<size_t>(2.260f * SAMPLE_RATE)
    };
    const size_t sound_start[5] = {
        static_cast<size_t>(0.120f * SAMPLE_RATE),
        static_cast<size_t>(0.620f * SAMPLE_RATE),
        static_cast<size_t>(1.120f * SAMPLE_RATE),
        static_cast<size_t>(1.620f * SAMPLE_RATE),
        static_cast<size_t>(2.120f * SAMPLE_RATE)
    };
    const size_t sound_len = static_cast<size_t>(0.280f * SAMPLE_RATE);
    const char* names[5] = {"/a/", "/e/", "/i/", "/o/", "/u/"};

    double rel_env[5][12]{};
    double min_rms = 10.0, max_rms = 0.0;
    std::printf("  [%s]\n", tag);

    for (int k = 0; k < 5; ++k) {
        const PcmStats st = measure_pcm(pcm + sound_start[k], sound_len);
        if (st.rms < min_rms) min_rms = st.rms;
        if (st.rms > max_rms) max_rms = st.rms;

        const size_t win_n = 2048;
        const int16_t* ptr = pcm + (mid_samples[k] - win_n / 2);
        float f0_est = 272.0f;
        peak_dft_i16(ptr, win_n, 272.0f, 15.0f, 1.0f, f0_est);

        double h_db[12]{}, max_db = -200.0;
        double e_lo = 0.0, e_hi = 0.0, sum_fh = 0.0, sum_e = 0.0;
        for (int h = 1; h <= 12; ++h) {
            const float target_f = f0_est * static_cast<float>(h);
            float actual_f = target_f;
            const double m = peak_dft_i16(ptr, win_n, target_f,
                                          12.0f * static_cast<float>(h) / 5.0f + 4.0f,
                                          2.0f, actual_f);
            h_db[h - 1] = 20.0 * std::log10(m + 1e-9);
            if (h_db[h - 1] > max_db) max_db = h_db[h - 1];
            const double pwr = m * m;
            sum_e += pwr;
            sum_fh += static_cast<double>(actual_f) * pwr;
            if (actual_f < 1100.0f) e_lo += pwr;
            else e_hi += pwr;
        }
        for (int h = 0; h < 12; ++h) rel_env[k][h] = h_db[h] - max_db;

        const double cent = sum_fh / (sum_e + 1e-12);
        const double hi_lo = 10.0 * std::log10((e_hi + 1e-12) / (e_lo + 1e-12));
        std::printf("    %-3s rms=%.4f pk=%5d cent=%4.0fHz hi/lo=%+5.1fdB H1/H2=%+5.1fdB H1..4={%+5.1f,%+5.1f,%+5.1f,%+5.1f} H8=%+5.1f H10=%+5.1f\n",
                    names[k], st.rms, st.peak, cent, hi_lo,
                    h_db[0] - h_db[1], h_db[0], h_db[1], h_db[2], h_db[3], h_db[7], h_db[9]);
    }

    double min_sep = 1e9, sum_sep = 0.0, sep_iu = 0.0, sep_ou = 0.0;
    int cnt = 0;
    for (int i = 0; i < 5; ++i) {
        for (int j = i + 1; j < 5; ++j) {
            double sq = 0.0;
            for (int h = 0; h < 12; ++h) {
                const double d = rel_env[i][h] - rel_env[j][h];
                sq += d * d;
            }
            const double dist = std::sqrt(sq / 12.0);
            sum_sep += dist;
            ++cnt;
            if (dist < min_sep) min_sep = dist;
            if (i == 2 && j == 4) sep_iu = dist;
            if (i == 3 && j == 4) sep_ou = dist;
        }
    }
    std::printf("    Summary: RMS spread=%.2fx | MeanSep=%.2f dB | MinSep=%.2f dB | /i/-/u/=%.2f dB | /o/-/u/=%.2f dB\n",
                max_rms / (min_rms + 1e-12), sum_sep / cnt, min_sep, sep_iu, sep_ou);
}

bool test_1_vowels_and_old_vs_v4() {
    std::printf("\n[Test 1] Five Vowels + V4 Parity + Old vs V4 Comparison\n");
    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    // 1A. Connected vowel sweep -> build/v4_vowel_sweep.wav
    const PhonemeEvent sweep[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelA,  220.0f, 1.00f, 1.02f, 1.00f},
        {PhonemeId::VowelE,  220.0f, 1.02f, 1.05f, 1.00f},
        {PhonemeId::VowelI,  220.0f, 1.05f, 1.08f, 1.00f},
        {PhonemeId::VowelO,  220.0f, 1.04f, 1.00f, 1.00f},
        {PhonemeId::VowelU,  240.0f, 1.00f, 0.96f, 1.00f},
        {PhonemeId::Silence, 220.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelA,  260.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::Silence, 140.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelE,  260.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::Silence, 140.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelI,  260.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::Silence, 140.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelO,  260.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::Silence, 140.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelU,  260.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    const size_t n_sweep = engine.render_sequence(sweep, sizeof(sweep) / sizeof(sweep[0]), g_pcm, MAX_PCM, 26.0f);
    const PcmStats st_sweep = measure_pcm(g_pcm, n_sweep);
    if (!check(n_sweep > 0 && st_sweep.clips == 0, "vowel sweep rendered without clipping")) return false;
    if (!check(write_wav_file("build/v4_vowel_sweep.wav", g_pcm, n_sweep, SAMPLE_RATE), "write build/v4_vowel_sweep.wav")) return false;
    std::printf("  v4_vowel_sweep.wav: %zu samples, peak=%d, rms=%.4f, clips=%zu\n",
                n_sweep, st_sweep.peak, st_sweep.rms, st_sweep.clips);

    // 1B. Identical-condition Old vs V4 isolated vowels -> build/old_vs_v4_vowels.wav
    const PhonemeEvent ev_a[] = {{PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelA, 280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_e[] = {{PhonemeId::VowelE,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_i[] = {{PhonemeId::VowelI,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_o[] = {{PhonemeId::VowelO,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_u[] = {{PhonemeId::VowelU,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent* list[] = {ev_a, ev_e, ev_i, ev_o, ev_u};
    const size_t counts[] = {3, 2, 2, 2, 2};

    size_t cursor = 0;
    size_t seg_start[5]{}, seg_end[5]{};
    for (int k = 0; k < 5; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        seg_start[k] = cursor;
        cursor += engine.render_sequence(list[k], counts[k], g_pcm + cursor, MAX_PCM - cursor, 26.0f);
        seg_end[k] = cursor;
    }

    // Verify 100% bit-exact parity with ../build_phase1_2a_fix/v4_new_osc_new_fmt_272.wav
    uint32_t v4_sr = 0;
    const size_t n_v4ref = read_wav_mono16("../build_phase1_2a_fix/v4_new_osc_new_fmt_272.wav", g_v4_ref, MAX_PCM, v4_sr);
    if (!check(n_v4ref == cursor && v4_sr == SAMPLE_RATE, "read experimental V4 reference WAV")) return false;
    size_t v4_diff = 0;
    for (size_t i = 0; i < cursor; ++i) {
        if (g_pcm[i] != g_v4_ref[i]) ++v4_diff;
    }
    std::printf("  V4 integration parity vs experimental V4: %zu / %zu differing samples\n", v4_diff, cursor);
    if (!check(v4_diff == 0, "integrated V4 must match experimental V4 bit-for-bit")) return false;

    // Load pre-integration Phase 1.2A baseline WAV (identical 280ms/220ms timing)
    uint32_t old_sr = 0;
    const size_t n_old = read_wav_mono16("../build_phase1_2a/vowels_1_2a.wav", g_old_pcm, MAX_PCM, old_sr);
    if (!check(n_old == cursor && old_sr == SAMPLE_RATE, "read ../build_phase1_2a/vowels_1_2a.wav")) return false;

    measure_vowel_block("OLD (Pre-Integration Phase 1.2A)", g_old_pcm);
    measure_vowel_block("V4  (Integrated Phase 1.2A V4)", g_pcm);

    // Interleave [OLD /a/, V4 /a/, OLD /e/, V4 /e/, ...]
    size_t ab_cur = 0;
    for (int k = 0; k < 5; ++k) {
        for (size_t i = seg_start[k]; i < seg_end[k] && ab_cur < MAX_PCM * 2; ++i) {
            g_ab_pcm[ab_cur++] = g_old_pcm[i];
        }
        for (size_t i = seg_start[k]; i < seg_end[k] && ab_cur < MAX_PCM * 2; ++i) {
            g_ab_pcm[ab_cur++] = g_pcm[i];
        }
    }
    if (!check(write_wav_file("build/old_vs_v4_vowels.wav", g_ab_pcm, ab_cur, SAMPLE_RATE), "write build/old_vs_v4_vowels.wav")) return false;
    return true;
}

bool test_2_individual_phonemes() {
    std::printf("\n[Test 2] Individual Vowels + All 7 Consonants (/m/, /n/, /l/, /z/, /s/, /sh/, /h/)\n");
    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    const PhonemeId ids[] = {
        PhonemeId::VowelA, PhonemeId::VowelE, PhonemeId::VowelI, PhonemeId::VowelO, PhonemeId::VowelU,
        PhonemeId::ConsM,  PhonemeId::ConsN,  PhonemeId::ConsL,  PhonemeId::ConsZ,
        PhonemeId::ConsS,  PhonemeId::ConsSh, PhonemeId::ConsH
    };

    size_t cursor = 0;
    const PhonemeEvent sil = {PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f};
    cursor += engine.render_sequence(&sil, 1, g_pcm + cursor, MAX_PCM - cursor, 18.0f);

    for (PhonemeId id : ids) {
        engine.reset_state();
        const PhonemeEvent seq[2] = {
            {id, 240.0f, 1.0f, 1.0f, 1.0f},
            {PhonemeId::Silence, 140.0f, 1.0f, 1.0f, 0.0f}
        };
        const size_t start = cursor;
        const size_t wrote = engine.render_sequence(seq, 2, g_pcm + cursor, MAX_PCM - cursor, 20.0f);
        cursor += wrote;
        const PcmStats st = measure_pcm(g_pcm + start, wrote);
        std::printf("  %-4s | samples=%zu | peak=%5d | rms=%.4f | clips=%zu\n",
                    phoneme_name(id), wrote, st.peak, st.rms, st.clips);
        if (!check(wrote > 0 && st.rms > 0.005 && st.clips == 0, "phoneme produced clean non-silent audio")) return false;
    }
    return check(write_wav_file("build/v4_individual_phonemes.wav", g_pcm, cursor, SAMPLE_RATE),
                 "write build/v4_individual_phonemes.wav");
}

bool test_3_sequences() {
    std::printf("\n[Test 3] Connected Sequences (ma-i-su, he-lo, a-i-a-i-a, o-u-o-u-o)\n");
    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    // 3A: ma-i-su
    const PhonemeEvent ma_i_su[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsM,   95.0f,  0.96f, 1.02f, 0.95f},
        {PhonemeId::VowelA,  170.0f, 1.02f, 1.08f, 1.05f},
        {PhonemeId::VowelI,  160.0f, 1.08f, 1.12f, 1.00f},
        {PhonemeId::ConsS,   115.0f, 1.00f, 1.00f, 0.95f},
        {PhonemeId::VowelU,  230.0f, 1.06f, 0.98f, 1.00f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    engine.reset_state();
    const size_t n1 = engine.render_sequence(ma_i_su, sizeof(ma_i_su) / sizeof(ma_i_su[0]), g_pcm, MAX_PCM, 28.0f);
    const PcmStats st1 = measure_pcm(g_pcm, n1);
    std::printf("  v4_ma_i_su.wav : %zu samples, peak=%5d, rms=%.4f, clips=%zu\n", n1, st1.peak, st1.rms, st1.clips);
    if (!check(n1 > 0 && st1.clips == 0, "ma-i-su clean")) return false;
    if (!check(write_wav_file("build/v4_ma_i_su.wav", g_pcm, n1, SAMPLE_RATE), "write build/v4_ma_i_su.wav")) return false;

    // 3B: he-lo
    const PhonemeEvent he_lo[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,   85.0f,  1.00f, 1.02f, 0.90f},
        {PhonemeId::VowelE,  160.0f, 1.00f, 1.06f, 1.00f},
        {PhonemeId::ConsL,   95.0f,  1.06f, 1.08f, 0.95f},
        {PhonemeId::VowelO,  250.0f, 1.08f, 1.14f, 1.05f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    engine.reset_state();
    const size_t n2 = engine.render_sequence(he_lo, sizeof(he_lo) / sizeof(he_lo[0]), g_pcm, MAX_PCM, 28.0f);
    const PcmStats st2 = measure_pcm(g_pcm, n2);
    std::printf("  v4_he_lo.wav   : %zu samples, peak=%5d, rms=%.4f, clips=%zu\n", n2, st2.peak, st2.rms, st2.clips);
    if (!check(n2 > 0 && st2.clips == 0, "he-lo clean")) return false;
    if (!check(write_wav_file("build/v4_he_lo.wav", g_pcm, n2, SAMPLE_RATE), "write build/v4_he_lo.wav")) return false;

    // 3C: a-i-a-i-a + o-u-o-u-o
    const PhonemeEvent rep[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelA,  160.0f, 1.00f, 1.02f, 1.00f},
        {PhonemeId::VowelI,  160.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::VowelA,  160.0f, 1.02f, 1.00f, 1.00f},
        {PhonemeId::VowelI,  160.0f, 1.00f, 1.04f, 1.00f},
        {PhonemeId::VowelA,  180.0f, 1.00f, 0.98f, 1.00f},
        {PhonemeId::Silence, 240.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelO,  160.0f, 1.00f, 1.02f, 1.00f},
        {PhonemeId::VowelU,  160.0f, 1.02f, 0.98f, 1.00f},
        {PhonemeId::VowelO,  160.0f, 0.98f, 1.02f, 1.00f},
        {PhonemeId::VowelU,  160.0f, 1.02f, 0.98f, 1.00f},
        {PhonemeId::VowelO,  180.0f, 1.00f, 0.96f, 1.00f},
        {PhonemeId::Silence, 240.0f, 1.00f, 1.00f, 0.00f}
    };
    engine.reset_state();
    const size_t n3 = engine.render_sequence(rep, sizeof(rep) / sizeof(rep[0]), g_pcm, MAX_PCM, 28.0f);
    const PcmStats st3 = measure_pcm(g_pcm, n3);
    std::printf("  v4_repeated_transitions.wav: %zu samples, peak=%5d, rms=%.4f, clips=%zu\n", n3, st3.peak, st3.rms, st3.clips);
    if (!check(n3 > 0 && st3.clips == 0, "repeated transitions clean")) return false;
    return check(write_wav_file("build/v4_repeated_transitions.wav", g_pcm, n3, SAMPLE_RATE),
                 "write build/v4_repeated_transitions.wav");
}

bool test_4_emotions() {
    std::printf("\n[Test 4] All 5 Emotion Modes\n");
    EdithEngine engine;
    const PhonemeEvent phrase[] = {
        {PhonemeId::Silence, 80.0f,  1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,   75.0f,  1.00f, 1.02f, 0.90f},
        {PhonemeId::VowelE,  140.0f, 1.00f, 1.06f, 1.00f},
        {PhonemeId::ConsL,   85.0f,  1.06f, 1.08f, 0.95f},
        {PhonemeId::VowelO,  190.0f, 1.08f, 1.14f, 1.05f},
        {PhonemeId::Silence, 200.0f, 1.00f, 1.00f, 0.00f}
    };
    const EmotionMode modes[5] = {
        EmotionMode::Normal, EmotionMode::Happy, EmotionMode::Sleepy, EmotionMode::Sad, EmotionMode::Excited
    };

    size_t cursor = 0;
    for (EmotionMode m : modes) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, m);
        const size_t wrote = engine.render_sequence(phrase, sizeof(phrase) / sizeof(phrase[0]),
                                                    g_pcm + cursor, MAX_PCM - cursor, 26.0f);
        const PcmStats st = measure_pcm(g_pcm + cursor, wrote);
        std::printf("  %-8s | f0=%5.1fHz speed=%.2fx scale=%.2fx | peak=%5d rms=%.4f clips=%zu\n",
                    emotion_mode_name(m),
                    engine.active_voice().pitch, engine.active_voice().speed, engine.active_voice().formant_scale,
                    st.peak, st.rms, st.clips);
        if (!check(wrote > 0 && st.clips == 0, "emotion mode clean")) return false;
        cursor += wrote;
    }
    return check(write_wav_file("build/v4_emotion_comparison.wav", g_pcm, cursor, SAMPLE_RATE),
                 "write build/v4_emotion_comparison.wav");
}

bool test_5_6_7_safety_and_boundaries() {
    std::printf("\n[Test 5, 6, 7] Silence, Short Phonemes, Null/Zero Guards, Single-Event API\n");
    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    // Test 5: Exact-zero silence
    const PhonemeEvent sil_seq[] = {
        {PhonemeId::VowelA,  80.0f, 1.0f, 1.0f, 1.0f},
        {PhonemeId::Silence, 90.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::VowelI,  80.0f, 1.0f, 1.0f, 1.0f}
    };
    const size_t n_a = static_cast<size_t>(80.0f * 22050.0f / 1000.0f);
    const size_t n_s = static_cast<size_t>(90.0f * 22050.0f / 1000.0f);
    const size_t n_tot = engine.render_sequence(sil_seq, 3, g_pcm, MAX_PCM, 26.0f);
    if (!check(n_tot > n_a + n_s, "silence sandwich rendered")) return false;
    for (size_t i = n_a; i < n_a + n_s; ++i) {
        if (!check(g_pcm[i] == 0, "silence window must be exact 0")) return false;
    }

    // Single phoneme API check
    engine.reset_state();
    const size_t n_single = engine.render_phoneme({PhonemeId::VowelO, 150.0f, 1.0f, 1.0f, 1.0f}, g_pcm, MAX_PCM);
    if (!check(n_single > 0 && measure_pcm(g_pcm, n_single).clips == 0, "render_phoneme works without clipping")) return false;

    // Test 6: Short phonemes at max speed & truncation caps
    EdithVoice fast = EDITH_VOICE_V1;
    fast.speed = 2.20f;
    engine.set_voice(fast, EmotionMode::Excited);
    const PhonemeEvent tiny[] = {
        {PhonemeId::VowelA, 1.0f,  1.0f, 1.05f, 1.0f},
        {PhonemeId::ConsS,  4.0f,  1.0f, 1.00f, 1.0f},
        {PhonemeId::VowelU, 10.0f, 1.0f, 0.95f, 1.0f}
    };
    int16_t cap_buf[128];
    const size_t caps[] = {0, 1, 2, 3, 64, 65};
    for (size_t c : caps) {
        engine.reset_state();
        if (!check(engine.render_sequence(tiny, 3, cap_buf, c, 40.0f) == c, "exact cap honored")) return false;
    }

    // Test 7: Nullptr, zero-length, out-of-range PhonemeId
    if (!check(engine.render_sequence(nullptr, 2, cap_buf, 16, 26.0f) == 0, "nullptr events guard")) return false;
    if (!check(engine.render_sequence(tiny, 0, cap_buf, 16, 26.0f) == 0, "zero event_count guard")) return false;
    if (!check(engine.render_sequence(tiny, 3, nullptr, 16, 26.0f) == 0, "nullptr out_pcm guard")) return false;
    if (!check(engine.render_sequence(tiny, 3, cap_buf, 0, 26.0f) == 0, "zero max_samples guard")) return false;
    if (!check(get_phoneme_target(static_cast<PhonemeId>(250)).gain == 0.0f, "out-of-range PhonemeId safe fallback")) return false;

    std::printf("  PASS: Silence exact-zero, short phonemes, caps 0..65, and null/zero guards verified.\n");
    return true;
}

bool test_8_9_long_duration_stability() {
    std::printf("\n[Test 8 & 9] Long-Duration Stability (60s Continuous Render) & Clipping Check\n");
    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    const PhonemeEvent cycle[] = {
        {PhonemeId::ConsM,  90.0f,  0.98f, 1.02f, 0.95f},
        {PhonemeId::VowelA, 160.0f, 1.00f, 1.04f, 1.00f},
        {PhonemeId::VowelE, 160.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::VowelI, 160.0f, 1.04f, 1.06f, 1.00f},
        {PhonemeId::ConsS,  110.0f, 1.00f, 1.00f, 0.95f},
        {PhonemeId::VowelO, 160.0f, 1.02f, 0.98f, 1.00f},
        {PhonemeId::VowelU, 160.0f, 0.98f, 0.95f, 1.00f}
    }; // ~1.00s per cycle

    int16_t chunk[SAMPLE_RATE * 2];
    int16_t max_peak = 0;
    size_t total_clips = 0;
    size_t total_samples = 0;
    double first_rms = 0.0, last_rms = 0.0, max_dc = 0.0;

    for (int sec = 0; sec < 60; ++sec) {
        const size_t n = engine.render_sequence(cycle, sizeof(cycle) / sizeof(cycle[0]),
                                                chunk, sizeof(chunk) / sizeof(chunk[0]), 26.0f);
        const PcmStats st = measure_pcm(chunk, n);
        if (st.peak > max_peak) max_peak = st.peak;
        total_clips += st.clips;
        total_samples += n;
        if (std::fabs(st.dc) > max_dc) max_dc = std::fabs(st.dc);
        if (sec == 0) first_rms = st.rms;
        if (sec == 59) last_rms = st.rms;
    }

    std::printf("  60s continuous: samples=%zu | max_peak=%d | clips=%zu | max|DC|=%.5f | rms(t=0)=%.4f vs rms(t=59)=%.4f\n",
                total_samples, max_peak, total_clips, max_dc, first_rms, last_rms);
    return check(total_clips == 0 && max_peak > 5000 && std::fabs(first_rms - last_rms) < 0.015 && max_dc < 0.01,
                 "60s continuous stability without drift, overflow, or clipping");
}

void test_10_memory_and_cpu() {
    std::printf("\n[Test 10] Memory Footprint & CPU Benchmark\n");
    std::printf("  sizeof(EdithEngine)   = %zu bytes (baseline V1 = 348 bytes; delta = %+zd bytes)\n",
                sizeof(EdithEngine), static_cast<ssize_t>(sizeof(EdithEngine)) - 348);
    std::printf("  sizeof(EdithVoice)    = %zu bytes\n", sizeof(EdithVoice));
    std::printf("  sizeof(PhonemeTarget) = %zu bytes\n", sizeof(PhonemeTarget));
    std::printf("  sizeof(PhonemeEvent)  = %zu bytes\n", sizeof(PhonemeEvent));

    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    const PhonemeEvent seq[] = {
        {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::VowelA,  210.0f, 1.0f, 1.02f, 1.0f},
        {PhonemeId::VowelE,  200.0f, 1.02f, 1.05f, 1.0f},
        {PhonemeId::VowelI,  210.0f, 1.05f, 1.08f, 1.0f},
        {PhonemeId::VowelO,  210.0f, 1.04f, 1.00f, 1.0f},
        {PhonemeId::VowelU,  240.0f, 1.00f, 0.96f, 1.0f},
        {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}
    };

    const auto t0 = std::chrono::steady_clock::now();
    size_t total = 0;
    for (int i = 0; i < 100; ++i) {
        engine.reset_state();
        total += engine.render_sequence(seq, sizeof(seq) / sizeof(seq[0]), g_pcm, MAX_PCM, 26.0f);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
    const double audio_s = static_cast<double>(total) / static_cast<double>(SAMPLE_RATE);
    const double ms_per_s = us / (audio_s * 1000.0);
    std::printf("  Host x86_64 render cost: %.3f ms CPU / 1.0s audio (%.1fx realtime)\n",
                ms_per_s, 1000.0 / ms_per_s);
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2A V4 Isolated Integration Test Suite ===\n");
    bool ok = true;
    ok = test_1_vowels_and_old_vs_v4() && ok;
    ok = test_2_individual_phonemes() && ok;
    ok = test_3_sequences() && ok;
    ok = test_4_emotions() && ok;
    ok = test_5_6_7_safety_and_boundaries() && ok;
    ok = test_8_9_long_duration_stability() && ok;
    test_10_memory_and_cpu();

    if (!ok) {
        std::fprintf(stderr, "\nV4 INTEGRATION SUITE FAILED.\n");
        return 1;
    }
    std::printf("\nALL PHASE 1.2A V4 INTEGRATION TESTS PASSED.\n");
    return 0;
}
