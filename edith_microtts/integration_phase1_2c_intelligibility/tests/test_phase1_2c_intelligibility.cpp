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
constexpr size_t MAX_PCM = SAMPLE_RATE * 20;

int16_t g_pcm[MAX_PCM];
int16_t g_tmp[MAX_PCM];
int16_t g_ab[MAX_PCM * 2];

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

float peak_dft_i16(const int16_t* x, size_t n, float lo_hz, float hi_hz, float step_hz) {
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

struct BandMetrics {
    double centroid_hz;
    double lo_pct;
    double mid_pct;
    double hi_pct;
};

BandMetrics measure_bands(const int16_t* x, size_t n) {
    double sum_e = 0.0, sum_fe = 0.0, e_lo = 0.0, e_mid = 0.0, e_hi = 0.0;
    for (float f = 100.0f; f <= 8500.0f; f += 40.0f) {
        const double m = dft_mag_i16(x, n, f);
        const double p = m * m;
        sum_e += p;
        sum_fe += static_cast<double>(f) * p;
        if (f < 1000.0f) e_lo += p;
        else if (f < 3000.0f) e_mid += p;
        else e_hi += p;
    }
    return {
        sum_fe / (sum_e + 1e-12),
        100.0 * e_lo / (sum_e + 1e-12),
        100.0 * e_mid / (sum_e + 1e-12),
        100.0 * e_hi / (sum_e + 1e-12)
    };
}

bool test_1_six_vowels_analysis() {
    std::printf("\n[Test 1] Six-Vowel Intelligibility & Loudness Balance (/a, e, i, o, u, @/)\n");
    EdithEngine engine;
    const PhonemeId v_ids[6] = {
        PhonemeId::VowelA, PhonemeId::VowelE, PhonemeId::VowelI,
        PhonemeId::VowelO, PhonemeId::VowelU, PhonemeId::VowelSchwa
    };

    double rel_env[6][12]{};
    double min_rms = 10.0, max_rms = 0.0;
    size_t wav_cur = 0;

    // Leading silence
    const PhonemeEvent lead = {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f};
    wav_cur += engine.render_sequence(&lead, 1, g_pcm + wav_cur, MAX_PCM - wav_cur, 24.0f);

    for (int k = 0; k < 6; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const PhonemeEvent seq[] = {
            {PhonemeId::Silence, 40.0f,  1.0f, 1.0f, 0.0f},
            {v_ids[k],           260.0f, 1.0f, 1.0f, 1.0f},
            {PhonemeId::Silence, 140.0f, 1.0f, 1.0f, 0.0f}
        };
        const size_t start = wav_cur;
        const size_t wrote = engine.render_sequence(seq, 3, g_pcm + wav_cur, MAX_PCM - wav_cur, 24.0f);
        wav_cur += wrote;

        const size_t s_v = start + static_cast<size_t>(0.040f * SAMPLE_RATE);
        const size_t n_v = static_cast<size_t>(0.260f * SAMPLE_RATE);
        const PcmStats st = measure_pcm(g_pcm + s_v, n_v);
        if (st.rms < min_rms) min_rms = st.rms;
        if (st.rms > max_rms) max_rms = st.rms;
        if (!check(st.clips == 0 && st.rms > 0.08, "vowel clean and audible")) return false;

        const int16_t* mid = g_pcm + s_v + n_v / 2 - 1024;
        const BandMetrics bm = measure_bands(mid, 2048);
        const float f1_pk = peak_dft_i16(mid, 2048, 180.0f, 1000.0f, 10.0f);
        const float f2_pk = peak_dft_i16(mid, 2048, 700.0f, 3000.0f, 15.0f);

        double h_db[12]{}, hmax = -200.0;
        for (int h = 1; h <= 12; ++h) {
            const double m = dft_mag_i16(mid, 2048, 272.0f * static_cast<float>(h));
            h_db[h - 1] = 20.0 * std::log10(m + 1e-9);
            if (h_db[h - 1] > hmax) hmax = h_db[h - 1];
        }
        for (int h = 0; h < 12; ++h) rel_env[k][h] = h_db[h] - hmax;

        std::printf("  %-3s | rms=%.4f pk=%5d | cent=%4.0fHz | E=%4.1f/%4.1f/%4.1f%% | F1~%4.0f F2~%4.0f | H1..6={%5.1f,%5.1f,%5.1f,%5.1f,%5.1f,%5.1f}\n",
                    phoneme_name(v_ids[k]), st.rms, st.peak, bm.centroid_hz,
                    bm.lo_pct, bm.mid_pct, bm.hi_pct, f1_pk, f2_pk,
                    rel_env[k][0], rel_env[k][1], rel_env[k][2], rel_env[k][3], rel_env[k][4], rel_env[k][5]);
    }

    double min_sep = 1e9, sum_sep = 0.0, sep_a_sch = 0.0, sep_o_u = 0.0, sep_i_u = 0.0;
    int pairs = 0;
    for (int i = 0; i < 6; ++i) {
        for (int j = i + 1; j < 6; ++j) {
            double sq = 0.0;
            for (int h = 0; h < 12; ++h) {
                const double d = rel_env[i][h] - rel_env[j][h];
                sq += d * d;
            }
            const double dist = std::sqrt(sq / 12.0);
            sum_sep += dist;
            ++pairs;
            if (dist < min_sep) min_sep = dist;
            if (i == 0 && j == 5) sep_a_sch = dist;
            if (i == 3 && j == 4) sep_o_u = dist;
            if (i == 2 && j == 4) sep_i_u = dist;
        }
    }
    const double spread = max_rms / (min_rms + 1e-12);
    std::printf("  Vowel Summary: RMS spread=%.2fx | MeanSep=%.2f dB | MinSep=%.2f dB | /a/-/@/=%.2f dB | /o/-/u/=%.2f dB | /i/-/u/=%.2f dB\n",
                spread, sum_sep / pairs, min_sep, sep_a_sch, sep_o_u, sep_i_u);

    if (!check(spread < 1.38, "6-vowel RMS spread tightened < 1.38x")) return false;
    if (!check(min_sep > 5.0, "every vowel pair distinct (> 5 dB harmonic RMS diff)")) return false;

    return check(write_wav_file("build/12c_vowels_6.wav", g_pcm, wav_cur, SAMPLE_RATE),
                 "write build/12c_vowels_6.wav");
}

bool test_2_seven_consonants_and_cv() {
    std::printf("\n[Test 2] Seven-Consonant Acoustic Distinction (/m, n, l, z, s, sh, h/) & CV Transitions\n");
    EdithEngine engine;
    const PhonemeId c_ids[7] = {
        PhonemeId::ConsM, PhonemeId::ConsN, PhonemeId::ConsL,
        PhonemeId::ConsZ, PhonemeId::ConsS, PhonemeId::ConsSh, PhonemeId::ConsH
    };

    size_t cur = 0;
    double cent[7]{}, rms[7]{};
    float f2_m = 0.0f, f2_n = 0.0f;

    for (int k = 0; k < 7; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const PhonemeEvent seq[] = {
            {PhonemeId::Silence, 40.0f,  1.0f, 1.0f, 0.0f},
            {c_ids[k],           220.0f, 1.0f, 1.0f, 1.0f},
            {PhonemeId::Silence, 140.0f, 1.0f, 1.0f, 0.0f}
        };
        const size_t start = cur;
        const size_t wrote = engine.render_sequence(seq, 3, g_pcm + cur, MAX_PCM - cur, 24.0f);
        cur += wrote;

        const size_t s_c = start + static_cast<size_t>(0.040f * SAMPLE_RATE);
        const size_t n_c = static_cast<size_t>(0.220f * SAMPLE_RATE);
        const PcmStats st = measure_pcm(g_pcm + s_c, n_c);
        rms[k] = st.rms;
        const int16_t* mid = g_pcm + s_c + n_c / 2 - 1024;
        const BandMetrics bm = measure_bands(mid, 2048);
        cent[k] = bm.centroid_hz;
        const float f2_pk = peak_dft_i16(mid, 2048, 800.0f, 2400.0f, 20.0f);
        if (k == 0) f2_m = f2_pk;
        if (k == 1) f2_n = f2_pk;

        std::printf("  %-4s | rms=%.4f pk=%5d | cent=%4.0fHz | E(lo/mid/hi)=%4.1f/%4.1f/%4.1f%% | F2_pk~%4.0fHz\n",
                    phoneme_name(c_ids[k]), st.rms, st.peak, bm.centroid_hz,
                    bm.lo_pct, bm.mid_pct, bm.hi_pct, f2_pk);
        if (!check(st.clips == 0 && st.rms > 0.035, "consonant audible and unclipped")) return false;
    }

    std::printf("  Consonant Distinctions: /n/-/m/ F2=%.0f vs %.0fHz | /s/-/sh/ cent=%.0f vs %.0fHz | /m/ vs /n/ rms=%.4f vs %.4f\n",
                f2_n, f2_m, cent[4], cent[5], rms[0], rms[1]);
    if (!check(f2_n >= f2_m + 350.0f, "/n/ F2 clearly higher than /m/ F2")) return false;
    if (!check(cent[4] > cent[5] + 2500.0, "/s/ centroid clearly above /sh/ centroid")) return false;
    if (!check(write_wav_file("build/12c_consonants_7.wav", g_pcm, cur, SAMPLE_RATE),
                 "write build/12c_consonants_7.wav")) return false;

    // CV pairs (/ma, na, la, za, sa, sha, ha/) to test consonant-vowel coarticulation contrast
    size_t cv_cur = 0;
    for (int k = 0; k < 7; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const PhonemeEvent cv[] = {
            {PhonemeId::Silence, 80.0f,  1.00f, 1.00f, 0.00f},
            {c_ids[k],           90.0f,  0.98f, 1.02f, 0.96f},
            {PhonemeId::VowelA,  190.0f, 1.02f, 0.98f, 1.04f},
            {PhonemeId::Silence, 160.0f, 1.00f, 1.00f, 0.00f}
        };
        const size_t start = cv_cur;
        const size_t wrote = engine.render_sequence(cv, 4, g_pcm + cv_cur, MAX_PCM - cv_cur, 24.0f);
        cv_cur += wrote;
        const size_t seam = start + static_cast<size_t>((80.0f + 90.0f) * SAMPLE_RATE / 1000.0f);
        const int16_t d_seam = max_abs_delta(g_pcm, seam - 3, seam + 3);
        const PcmStats st_cv = measure_pcm(g_pcm + start, wrote);
        if (!check(st_cv.clips == 0 && d_seam < 5500, "CV seam smooth without click or clipping")) return false;
    }
    return check(write_wav_file("build/12c_cv_distinction.wav", g_pcm, cv_cur, SAMPLE_RATE),
                 "write build/12c_cv_distinction.wav");
}

bool render_word_wav(EdithEngine& eng,
                     const char* wav_path,
                     const char* label,
                     const char* missing_note,
                     const PhonemeEvent* seq,
                     size_t count,
                     float transition_ms = 24.0f) {
    eng.reset_state();
    eng.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    const size_t n = eng.render_sequence(seq, count, g_pcm, MAX_PCM, transition_ms);
    const PcmStats st = measure_pcm(g_pcm, n);
    if (!check(n > 0 && st.clips == 0 && st.peak > 2000, "diagnostic word clean")) return false;
    if (!check(write_wav_file(wav_path, g_pcm, n, SAMPLE_RATE), wav_path)) return false;

    std::printf("  %-26s | %-12s | %5zu smp (%5.1fms) | pk=%5d rms=%.4f | %s\n",
                wav_path, label, n, 1000.0 * static_cast<double>(n) / SAMPLE_RATE,
                st.peak, st.rms, missing_note);
    return true;
}

bool test_3_diagnostic_words_and_hello_regression() {
    std::printf("\n[Test 3] Diagnostic Words (English & Bengali) + Phase 1.2B Hello Regression\n");
    EdithEngine engine;

    // English 1: Hello (/h@'loU/) - FULLY SUPPORTED
    const PhonemeEvent en_hello[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        48.0f, 0.95f, 0.96f, 0.68f},
        {PhonemeId::VowelSchwa,   60.0f, 0.96f, 0.99f, 0.74f},
        {PhonemeId::ConsL,        65.0f, 0.99f, 1.07f, 0.88f},
        {PhonemeId::DiphthongOU, 265.0f, 1.07f, 0.96f, 1.12f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_en_hello.wav", "Hello", "FULLY SUPPORTED (/h@'loU/)",
                         en_hello, sizeof(en_hello) / sizeof(en_hello[0]), 24.0f)) return false;

    // Verify Phase 1.2B Hello trajectory & continuity metrics on 1.2C Hello
    const size_t s_sil0 = static_cast<size_t>(100.0f * SAMPLE_RATE / 1000.0f);
    const size_t n_h    = static_cast<size_t>(48.0f  * SAMPLE_RATE / 1000.0f);
    const size_t n_sch  = static_cast<size_t>(60.0f  * SAMPLE_RATE / 1000.0f);
    const size_t n_l    = static_cast<size_t>(65.0f  * SAMPLE_RATE / 1000.0f);
    const size_t n_ou   = static_cast<size_t>(265.0f * SAMPLE_RATE / 1000.0f);
    const size_t s_sch  = s_sil0 + n_h;
    const size_t s_l    = s_sch + n_sch;
    const size_t s_ou   = s_l + n_l;

    const PcmStats st_h   = measure_pcm(g_pcm + s_sil0, n_h);
    const PcmStats st_sch = measure_pcm(g_pcm + s_sch,  n_sch);
    const PcmStats st_l   = measure_pcm(g_pcm + s_l,    n_l);
    const PcmStats st_ou  = measure_pcm(g_pcm + s_ou,   n_ou);
    double min_mid_rms = 10.0;
    const size_t win10 = SAMPLE_RATE / 100;
    for (size_t p = s_sch + n_sch / 3; p + win10 <= s_ou + n_ou - 400; p += win10 / 2) {
        const double r = measure_pcm(g_pcm + p, win10).rms;
        if (r < min_mid_rms) min_mid_rms = r;
    }
    const float f1_on  = peak_dft_i16(g_pcm + s_ou + 220, 768, 220.0f, 750.0f, 10.0f);
    const float f2_on  = peak_dft_i16(g_pcm + s_ou + 220, 768, 750.0f, 1450.0f, 15.0f);
    const float f1_end = peak_dft_i16(g_pcm + s_ou + n_ou - 768 - 440, 768, 220.0f, 750.0f, 10.0f);
    const float f2_end = peak_dft_i16(g_pcm + s_ou + n_ou - 768 - 440, 768, 750.0f, 1450.0f, 15.0f);
    std::printf("    [Hello Check] RMS={/h/:%.4f, /@/:%.4f, /l/:%.4f, /oU/:%.4f, min10=%.4f} | /oU/ (%3.0f,%4.0f)->(%3.0f,%4.0f)\n",
                st_h.rms, st_sch.rms, st_l.rms, st_ou.rms, min_mid_rms, f1_on, f2_on, f1_end, f2_end);
    if (!check(min_mid_rms > 0.065 && st_ou.rms > st_sch.rms * 1.15 &&
               f1_end < f1_on - 120.0f && f2_end < f2_on - 120.0f,
               "Phase 1.2B Hello continuity, stress & diphthong glide preserved")) return false;

    // Save 12B vs 12C Hello comparison
    uint32_t sr12b = 0;
    const size_t n12b = read_wav_mono16("../integration_phase1_2b_word_pronunciation/build/hello_combined.wav",
                                        g_tmp, MAX_PCM, sr12b);
    if (n12b > 0 && sr12b == SAMPLE_RATE) {
        const size_t n12c = static_cast<size_t>(s_ou + n_ou + static_cast<size_t>(180.0f * SAMPLE_RATE / 1000.0f));
        size_t ab = 0;
        const size_t gap = static_cast<size_t>(0.25f * SAMPLE_RATE);
        for (size_t i = 0; i < n12b; ++i) g_ab[ab++] = g_tmp[i];
        for (size_t i = 0; i < gap; ++i)  g_ab[ab++] = 0;
        for (size_t i = 0; i < n12c; ++i) g_ab[ab++] = g_pcm[i];
        write_wav_file("build/12c_hello_12b_vs_12c.wav", g_ab, ab, SAMPLE_RATE);
    }

    // English 2: Apurbo (APPROXIMATION - missing /p/, /b/, /r/)
    const PhonemeEvent en_apurbo[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelSchwa,   75.0f, 0.96f, 0.98f, 0.78f},
        {PhonemeId::Silence,      30.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelU,      150.0f, 1.06f, 1.04f, 1.10f},
        {PhonemeId::ConsL,        60.0f, 1.02f, 1.00f, 0.88f},
        {PhonemeId::Silence,      25.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::DiphthongOU, 220.0f, 1.00f, 0.94f, 0.96f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_en_apurbo.wav", "Apurbo", "APPROX (missing /p/, /b/, /r/)",
                         en_apurbo, sizeof(en_apurbo) / sizeof(en_apurbo[0]), 24.0f)) return false;

    // English 3: Edith (APPROXIMATION - missing /d/, /I/, /th/)
    const PhonemeEvent en_edith[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelI,  185.0f, 1.06f, 1.02f, 1.12f},
        {PhonemeId::Silence,  25.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelI,   90.0f, 0.98f, 0.95f, 0.82f},
        {PhonemeId::ConsS,    85.0f, 0.96f, 0.95f, 0.85f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_en_edith.wav", "Edith", "APPROX (missing /d/, /I/, /theta/)",
                         en_edith, sizeof(en_edith) / sizeof(en_edith[0]), 22.0f)) return false;

    // English 4: Mama (/mɑːmə/) - FULLY SUPPORTED
    const PhonemeEvent en_mama[] = {
        {PhonemeId::Silence,    100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsM,       80.0f, 0.98f, 1.02f, 0.92f},
        {PhonemeId::VowelA,     170.0f, 1.05f, 1.02f, 1.12f},
        {PhonemeId::ConsM,       75.0f, 0.98f, 0.96f, 0.88f},
        {PhonemeId::VowelSchwa, 130.0f, 0.96f, 0.92f, 0.80f},
        {PhonemeId::Silence,    180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_en_mama.wav", "Mama", "FULLY SUPPORTED (/ma:m@/)",
                         en_mama, sizeof(en_mama) / sizeof(en_mama[0]), 22.0f)) return false;

    // English 5: Music (APPROXIMATION - missing /j/, /I/, /k/)
    const PhonemeEvent en_music[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsM,    75.0f, 0.98f, 1.02f, 0.92f},
        {PhonemeId::VowelI,   45.0f, 1.03f, 1.06f, 0.96f},
        {PhonemeId::VowelU,  155.0f, 1.06f, 1.02f, 1.10f},
        {PhonemeId::ConsZ,   105.0f, 1.00f, 0.98f, 0.94f},
        {PhonemeId::VowelI,   95.0f, 0.97f, 0.94f, 0.82f},
        {PhonemeId::Silence,  30.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_en_music.wav", "Music", "APPROX (missing /j/, /I/, /k/)",
                         en_music, sizeof(en_music) / sizeof(en_music[0]), 22.0f)) return false;

    // English 6: Hello Edith (Hello supported; Edith approx missing /d/, /I/, /theta/)
    const PhonemeEvent en_hello_edith[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        48.0f, 0.95f, 0.96f, 0.68f},
        {PhonemeId::VowelSchwa,   60.0f, 0.96f, 0.99f, 0.74f},
        {PhonemeId::ConsL,        65.0f, 0.99f, 1.07f, 0.88f},
        {PhonemeId::DiphthongOU, 240.0f, 1.07f, 0.98f, 1.10f},
        {PhonemeId::Silence,      95.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelI,      180.0f, 1.05f, 1.01f, 1.12f},
        {PhonemeId::Silence,      25.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelI,       90.0f, 0.97f, 0.94f, 0.82f},
        {PhonemeId::ConsS,        85.0f, 0.95f, 0.94f, 0.85f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_en_hello_edith.wav", "Hello Edith", "Edith approx (missing /d/, /I/, /theta/)",
                         en_hello_edith, sizeof(en_hello_edith) / sizeof(en_hello_edith[0]), 24.0f)) return false;

    // Bengali 1: আমি (/ami/) - FULLY SUPPORTED
    const PhonemeEvent bn_ami[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelA,  165.0f, 1.04f, 1.02f, 1.08f},
        {PhonemeId::ConsM,    75.0f, 1.00f, 0.98f, 0.90f},
        {PhonemeId::VowelI,  180.0f, 0.98f, 0.95f, 1.00f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_bn_ami.wav", "Bengali Ami", "FULLY SUPPORTED (/ami/)",
                         bn_ami, sizeof(bn_ami) / sizeof(bn_ami[0]), 22.0f)) return false;

    // Bengali 2: তুমি (APPROXIMATION - missing dental stop /t_d/)
    const PhonemeEvent bn_tumi[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::Silence,  25.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelU,  155.0f, 1.04f, 1.00f, 1.08f},
        {PhonemeId::ConsM,    75.0f, 0.98f, 0.97f, 0.90f},
        {PhonemeId::VowelI,  175.0f, 0.97f, 0.94f, 0.98f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_bn_tumi.wav", "Bengali Tumi", "APPROX (missing dental stop /t_d/)",
                         bn_tumi, sizeof(bn_tumi) / sizeof(bn_tumi[0]), 22.0f)) return false;

    // Bengali 3: হ্যালো (APPROXIMATION - missing /ae/)
    const PhonemeEvent bn_hello[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,    55.0f, 0.96f, 0.98f, 0.72f},
        {PhonemeId::VowelE,  140.0f, 1.02f, 1.04f, 1.04f},
        {PhonemeId::ConsL,    65.0f, 1.02f, 1.05f, 0.92f},
        {PhonemeId::VowelO,  210.0f, 1.05f, 0.96f, 1.06f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    if (!render_word_wav(engine, "build/word_bn_hello.wav", "Bengali Hyalo", "APPROX (missing /ae/)",
                         bn_hello, sizeof(bn_hello) / sizeof(bn_hello[0]), 24.0f)) return false;

    // Bengali 4: এডিথ (APPROXIMATION - missing retroflex /d_r/ & aspirated /t_dh/ or /theta/)
    const PhonemeEvent bn_edith[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelE,  155.0f, 1.04f, 1.01f, 1.08f},
        {PhonemeId::Silence,  25.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelI,  135.0f, 1.00f, 0.96f, 0.94f},
        {PhonemeId::ConsS,    80.0f, 0.96f, 0.95f, 0.85f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    return render_word_wav(engine, "build/word_bn_edith.wav", "Bengali Edith", "APPROX (missing /d_r/, /t_dh/)",
                           bn_edith, sizeof(bn_edith) / sizeof(bn_edith[0]), 22.0f);
}

bool test_4_emotions_stability_boundaries_and_memory() {
    std::printf("\n[Test 4] Emotions, Edges, 60s Stability, Memory & CPU\n");
    EdithEngine engine;
    const PhonemeEvent phrase[] = {
        {PhonemeId::Silence,     60.0f,  1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,       48.0f,  0.95f, 0.96f, 0.68f},
        {PhonemeId::VowelSchwa,  60.0f,  0.96f, 0.99f, 0.74f},
        {PhonemeId::ConsL,       65.0f,  0.99f, 1.07f, 0.88f},
        {PhonemeId::DiphthongOU, 265.0f, 1.07f, 0.96f, 1.12f},
        {PhonemeId::Silence,     140.0f, 1.00f, 1.00f, 0.00f}
    };
    const EmotionMode modes[5] = {
        EmotionMode::Normal, EmotionMode::Happy, EmotionMode::Sleepy, EmotionMode::Sad, EmotionMode::Excited
    };
    size_t emo_cur = 0;
    for (EmotionMode m : modes) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, m);
        const size_t w = engine.render_sequence(phrase, 6, g_pcm + emo_cur, MAX_PCM - emo_cur, 24.0f);
        const PcmStats st = measure_pcm(g_pcm + emo_cur, w);
        std::printf("  Emotion %-7s | f0=%5.1fHz speed=%.2fx | peak=%5d rms=%.4f clips=%zu\n",
                    emotion_mode_name(m), engine.active_voice().pitch, engine.active_voice().speed,
                    st.peak, st.rms, st.clips);
        if (!check(w > 0 && st.clips == 0 && st.peak > 2000, "emotion clean")) return false;
        emo_cur += w;
    }
    if (!check(write_wav_file("build/12c_emotions_hello.wav", g_pcm, emo_cur, SAMPLE_RATE),
               "write build/12c_emotions_hello.wav")) return false;

    // 60-second stability across mixed vowels, nasals, fricatives, schwa & diphthong
    const PhonemeEvent cycle[] = {
        {PhonemeId::ConsM,       75.0f,  0.98f, 1.02f, 0.92f},
        {PhonemeId::VowelA,      145.0f, 1.02f, 1.04f, 1.02f},
        {PhonemeId::ConsN,       75.0f,  1.00f, 1.02f, 0.92f},
        {PhonemeId::VowelE,      140.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::ConsS,       95.0f,  1.00f, 1.00f, 0.95f},
        {PhonemeId::VowelI,      140.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::ConsSh,      95.0f,  1.00f, 1.00f, 0.95f},
        {PhonemeId::VowelSchwa,  70.0f,  0.98f, 1.00f, 0.80f},
        {PhonemeId::ConsL,       65.0f,  1.00f, 1.05f, 0.90f},
        {PhonemeId::DiphthongOU, 180.0f, 1.05f, 0.96f, 1.08f}
    }; // ~1.08s per cycle -> 56 cycles = ~60.5s
    engine.reset_state();
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    size_t total_60 = 0, clips_60 = 0;
    int16_t max_pk_60 = 0;
    double rms_first = 0.0, rms_last = 0.0, max_dc_60 = 0.0;
    for (int rep = 0; rep < 56; ++rep) {
        const size_t n = engine.render_sequence(cycle, sizeof(cycle) / sizeof(cycle[0]), g_pcm, MAX_PCM, 24.0f);
        const PcmStats st = measure_pcm(g_pcm, n);
        if (st.peak > max_pk_60) max_pk_60 = st.peak;
        clips_60 += st.clips;
        total_60 += n;
        if (std::fabs(st.dc) > max_dc_60) max_dc_60 = std::fabs(st.dc);
        if (rep == 0) rms_first = st.rms;
        if (rep == 55) rms_last = st.rms;
    }
    std::printf("  60s stability: %.2fs (%zu smp) | pk=%d | clips=%zu | max|DC|=%.5f | rms=%.4f->%.4f\n",
                static_cast<double>(total_60) / SAMPLE_RATE, total_60, max_pk_60, clips_60, max_dc_60,
                rms_first, rms_last);
    if (!check(clips_60 == 0 && std::fabs(rms_first - rms_last) < 0.01 && max_dc_60 < 0.01,
               "60s stability passed")) return false;

    // Memory footprint & host CPU benchmark
    std::printf("  sizeof(EdithEngine) = %zu bytes (baseline = 348 bytes)\n", sizeof(EdithEngine));
    if (!check(sizeof(EdithEngine) == 348u, "EdithEngine fixed 348-byte footprint preserved")) return false;

    const auto t0 = std::chrono::steady_clock::now();
    size_t b_smp = 0;
    for (int i = 0; i < 100; ++i) {
        engine.reset_state();
        b_smp += engine.render_sequence(phrase, 6, g_pcm, MAX_PCM, 24.0f);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
    const double ms_per_s = us / ((static_cast<double>(b_smp) / SAMPLE_RATE) * 1000.0);
    std::printf("  Host x86_64 CPU cost: %.3f ms / 1.0s audio (%.1fx realtime)\n",
                ms_per_s, 1000.0 / ms_per_s);

    return true;
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2C Speech Intelligibility Test Suite ===\n");
    bool ok = true;
    ok = test_1_six_vowels_analysis() && ok;
    ok = test_2_seven_consonants_and_cv() && ok;
    ok = test_3_diagnostic_words_and_hello_regression() && ok;
    ok = test_4_emotions_stability_boundaries_and_memory() && ok;

    if (!ok) {
        std::fprintf(stderr, "\nPHASE 1.2C INTELLIGIBILITY SUITE FAILED.\n");
        return 1;
    }
    std::printf("\nALL PHASE 1.2C INTELLIGIBILITY TESTS PASSED.\n");
    return 0;
}
