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
constexpr size_t MAX_PCM = SAMPLE_RATE * 24;

int16_t g_pcm[MAX_PCM];
int16_t g_12c[MAX_PCM];
int16_t g_ab[MAX_PCM];

struct PcmStats {
    int16_t peak;
    double rms;
    double dc;
    size_t clips;
};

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

PcmStats measure_pcm(const int16_t* pcm, size_t n) {
    PcmStats s{0, 0.0, 0.0, 0};
    if (n == 0) return s;
    double sq = 0.0, sum = 0.0;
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

double measure_zcr_hz(const int16_t* x, size_t n) {
    if (n < 2) return 0.0;
    size_t zc = 0;
    for (size_t i = 1; i < n; ++i) {
        if ((x[i - 1] >= 0 && x[i] < 0) || (x[i - 1] < 0 && x[i] >= 0)) ++zc;
    }
    return 0.5 * static_cast<double>(zc) * static_cast<double>(SAMPLE_RATE) / static_cast<double>(n);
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

double centroid_i16(const int16_t* x, size_t n) {
    double sum_e = 0.0, sum_fe = 0.0;
    for (float f = 100.0f; f <= 8500.0f; f += 50.0f) {
        const double m = dft_mag_i16(x, n, f);
        const double p = m * m;
        sum_e += p;
        sum_fe += static_cast<double>(f) * p;
    }
    return sum_fe / (sum_e + 1e-12);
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

bool test_1_stops_incremental() {
    std::printf("\n[Step 3.1] Stop Consonants (/p, b, t, d, k, g/) — Closure, Burst & VOT Verification\n");
    EdithEngine engine;
    const PhonemeId stops[6] = {
        PhonemeId::ConsP, PhonemeId::ConsB,
        PhonemeId::ConsT, PhonemeId::ConsD,
        PhonemeId::ConsK, PhonemeId::ConsG
    };
    double burst_cent[6]{};
    size_t cur = 0;

    for (int k = 0; k < 6; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const PhonemeEvent cv[] = {
            {PhonemeId::Silence, 60.0f,  1.00f, 1.00f, 0.00f},
            {PhonemeId::VowelA,  110.0f, 1.00f, 1.00f, 0.96f},
            {stops[k],           85.0f,  1.00f, 1.00f, 1.00f},
            {PhonemeId::VowelA,  160.0f, 1.02f, 0.98f, 1.05f},
            {PhonemeId::Silence, 120.0f, 1.00f, 1.00f, 0.00f}
        };
        const size_t start = cur;
        const size_t n = engine.render_sequence(cv, 5, g_pcm + cur, MAX_PCM - cur, 22.0f);
        cur += n;

        const size_t s_stop = start + static_cast<size_t>((60.0f + 110.0f) * SAMPLE_RATE / 1000.0f);
        const size_t n_stop = static_cast<size_t>(85.0f * SAMPLE_RATE / 1000.0f);
        const bool is_vl = (k % 2 == 0);
        const float close_end = is_vl ? 0.54f : 0.56f;
        const size_t s_mid_close = s_stop + static_cast<size_t>(0.25f * static_cast<float>(n_stop));
        const size_t n_mid_close = static_cast<size_t>(0.20f * static_cast<float>(n_stop));
        const size_t s_burst = s_stop + static_cast<size_t>((close_end + 0.02f) * static_cast<float>(n_stop));
        const size_t n_burst = static_cast<size_t>(0.13f * static_cast<float>(n_stop));

        const PcmStats st_close = measure_pcm(g_pcm + s_mid_close, n_mid_close);
        const PcmStats st_burst = measure_pcm(g_pcm + s_burst, n_burst);
        const PcmStats st_all   = measure_pcm(g_pcm + start, n);
        burst_cent[k] = centroid_i16(g_pcm + s_burst, n_burst);

        std::printf("  /a%s a/ | close_rms=%.4f burst_rms=%.4f burst_cent=%4.0fHz pk=%5d clips=%zu\n",
                    phoneme_name(stops[k]), st_close.rms, st_burst.rms, burst_cent[k], st_all.peak, st_all.clips);

        if (!check(st_all.clips == 0, "stop CV unclipped")) return false;
        if (is_vl) {
            if (!check(st_close.rms < 0.004 && st_burst.rms > 0.025, "voiceless stop silent closure + clear burst")) return false;
        } else {
            if (!check(st_close.rms > 0.015 && st_close.rms < 0.08 && st_burst.rms > st_close.rms * 0.9,
                       "voiced stop voice-bar + burst")) return false;
        }
    }

    // Place ordering on voiceless bursts: bilabial (/p/) < velar (/k/) < alveolar (/t/)
    if (!check(burst_cent[0] < burst_cent[4] && burst_cent[4] < burst_cent[2],
               "stop burst centroid ordering /p/ < /k/ < /t/")) return false;

    return check(write_wav_file("build/diag_12e_stops_cv.wav", g_pcm, cur, SAMPLE_RATE),
                 "write build/diag_12e_stops_cv.wav");
}

bool test_2_nasals_liquids_glides_vowels() {
    std::printf("\n[Step 3.2] Nasals (/m, n, ng/), Liquids (/l, r/), Glides (/w, j/), Dental /th/ & 9 Vowels\n");
    EdithEngine engine;

    // 1. Nasals /m, n, ng/ + Liquids /l, r/ + Glides /w, j/
    const PhonemeId son[7] = {
        PhonemeId::ConsM, PhonemeId::ConsN, PhonemeId::ConsNg,
        PhonemeId::ConsL, PhonemeId::ConsR, PhonemeId::ConsW, PhonemeId::ConsY
    };
    size_t cur = 0;
    float r_f3 = 0.0f, l_f3 = 0.0f;
    float w_f2_start = 0.0f, w_f2_end = 0.0f, y_f2_start = 0.0f, y_f2_end = 0.0f;
    for (int k = 0; k < 7; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const PhonemeEvent seq[] = {
            {PhonemeId::Silence, 50.0f,  1.00f, 1.00f, 0.00f},
            {son[k],             95.0f,  1.00f, 1.02f, 0.92f},
            {PhonemeId::VowelA,  170.0f, 1.02f, 0.98f, 1.05f},
            {PhonemeId::Silence, 110.0f, 1.00f, 1.00f, 0.00f}
        };
        const size_t start = cur;
        const size_t n = engine.render_sequence(seq, 4, g_pcm + cur, MAX_PCM - cur, 22.0f);
        cur += n;

        const size_t s_c = start + static_cast<size_t>(0.050f * SAMPLE_RATE);
        const size_t n_c = static_cast<size_t>(0.095f * SAMPLE_RATE);
        const PcmStats st_c = measure_pcm(g_pcm + s_c + 200, n_c - 400);
        const float f2_c = peak_dft_i16(g_pcm + s_c + 200, n_c - 400, 500.0f, 2900.0f, 25.0f);
        const float f3_c = peak_dft_i16(g_pcm + s_c + 200, n_c - 400, 1500.0f, 3600.0f, 30.0f);
        if (k == 3) l_f3 = f3_c;
        if (k == 4) r_f3 = f3_c;
        if (k == 5) {
            w_f2_start = peak_dft_i16(g_pcm + s_c + 150, 512, 500.0f, 2000.0f, 25.0f);
            w_f2_end   = peak_dft_i16(g_pcm + s_c + n_c - 512, 512, 500.0f, 2000.0f, 25.0f);
        }
        if (k == 6) {
            y_f2_start = peak_dft_i16(g_pcm + s_c + 150, 512, 900.0f, 3000.0f, 25.0f);
            y_f2_end   = peak_dft_i16(g_pcm + s_c + n_c - 512, 512, 900.0f, 3000.0f, 25.0f);
        }
        std::printf("  %-4s+/a/ | rms=%.4f cent=%4.0fHz F2_pk=%4.0fHz F3_pk=%4.0fHz\n",
                    phoneme_name(son[k]), st_c.rms, centroid_i16(g_pcm + s_c + 200, n_c - 400), f2_c, f3_c);
        if (!check(st_c.clips == 0 && st_c.rms > 0.045, "sonorant audible & clean")) return false;
    }
    std::printf("  /w/ F2 glide: %.0f -> %.0f Hz | /j/ F2 glide: %.0f -> %.0f Hz | /r/ F3=%.0f vs /l/ F3=%.0f Hz\n",
                w_f2_start, w_f2_end, y_f2_start, y_f2_end, r_f3, l_f3);
    if (!check(r_f3 < l_f3 - 600.0f, "/r/ exhibits lowered rhotic F3 vs /l/")) return false;
    if (!check(w_f2_end > w_f2_start + 150.0f && y_f2_start > y_f2_end + 300.0f,
               "glides /w/ and /j/ move in opposite F2 directions")) return false;
    if (!check(write_wav_file("build/diag_12e_sonorants.wav", g_pcm, cur, SAMPLE_RATE),
                 "write build/diag_12e_sonorants.wav")) return false;

    // 2. Nine vowels (/a, e, i, o, u, @, I, ae, U/) + /th/ vs /s/ check
    const PhonemeId v9[9] = {
        PhonemeId::VowelA, PhonemeId::VowelE, PhonemeId::VowelI,
        PhonemeId::VowelO, PhonemeId::VowelU, PhonemeId::VowelSchwa,
        PhonemeId::VowelIH, PhonemeId::VowelAE, PhonemeId::VowelUH
    };
    cur = 0;
    for (int k = 0; k < 9; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const PhonemeEvent seq[] = {
            {PhonemeId::Silence, 40.0f, 1.0f, 1.0f, 0.0f},
            {v9[k], 240.0f, 1.0f, 1.0f, 1.0f},
            {PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}
        };
        const size_t start = cur;
        cur += engine.render_sequence(seq, 3, g_pcm + cur, MAX_PCM - cur, 22.0f);
        const size_t s_v = start + static_cast<size_t>(0.040f * SAMPLE_RATE);
        const size_t n_v = static_cast<size_t>(0.240f * SAMPLE_RATE);
        const PcmStats st = measure_pcm(g_pcm + s_v, n_v);
        const int16_t* mid = g_pcm + s_v + n_v / 2 - 1024;
        std::printf("  Vowel %-4s | rms=%.4f cent=%4.0fHz F1~%4.0f F2~%4.0f\n",
                    phoneme_name(v9[k]), st.rms, centroid_i16(mid, 2048),
                    peak_dft_i16(mid, 2048, 200.0f, 950.0f, 15.0f),
                    peak_dft_i16(mid, 2048, 700.0f, 3000.0f, 20.0f));
        if (!check(st.clips == 0 && st.rms > 0.08, "vowel audible & clean")) return false;
    }
    return check(write_wav_file("build/diag_12e_vowels_9.wav", g_pcm, cur, SAMPLE_RATE),
                 "write build/diag_12e_vowels_9.wav");
}

bool test_3_hello_diagnostic_12e() {
    std::printf("\n[Step 2/3.3] Phase 1.2E Hello (/h/ -> /@/ -> /l/ -> /oU/) Diagnostic & Trajectory\n");
    EdithEngine engine;

    const PhonemeEvent p_h[]   = {{PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::ConsH,       160.0f, 0.96f, 0.96f, 0.85f}, {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent p_sch[] = {{PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelSchwa,  180.0f, 0.98f, 0.99f, 0.90f}, {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent p_l[]   = {{PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::ConsL,       180.0f, 1.00f, 1.02f, 0.95f}, {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent p_ou[]  = {{PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::DiphthongOU, 255.0f, 1.06f, 0.96f, 1.10f}, {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent pair_1[] = {
        {PhonemeId::Silence, 80.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::ConsH, 60.0f, 0.96f, 0.97f, 0.85f},
        {PhonemeId::VowelSchwa, 72.0f, 0.97f, 0.99f, 0.82f},
        {PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent pair_2[] = {
        {PhonemeId::Silence, 80.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::VowelSchwa, 72.0f, 0.97f, 0.99f, 0.82f},
        {PhonemeId::ConsL, 76.0f, 0.99f, 1.04f, 0.86f},
        {PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent pair_3[] = {
        {PhonemeId::Silence, 80.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::ConsL, 76.0f, 0.99f, 1.04f, 0.86f},
        {PhonemeId::DiphthongOU, 255.0f, 1.06f, 0.95f, 1.12f},
        {PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}
    };

    auto save = [&](const char* path, const PhonemeEvent* seq, size_t cnt) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const size_t n = engine.render_sequence(seq, cnt, g_pcm, MAX_PCM, 22.0f);
        return write_wav_file(path, g_pcm, n, SAMPLE_RATE);
    };
    if (!check(save("build/diag_12e_hello_1_h.wav", p_h, 3) &&
               save("build/diag_12e_hello_2_schwa.wav", p_sch, 3) &&
               save("build/diag_12e_hello_3_l.wav", p_l, 3) &&
               save("build/diag_12e_hello_4_oU.wav", p_ou, 3) &&
               save("build/diag_12e_pair_1_h_schwa.wav", pair_1, 4) &&
               save("build/diag_12e_pair_2_schwa_l.wav", pair_2, 4) &&
               save("build/diag_12e_pair_3_l_oU.wav", pair_3, 4),
               "write 1.2E Hello diagnostic files")) return false;

    const PhonemeEvent hello_12e[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        60.0f, 0.96f, 0.97f, 0.85f},
        {PhonemeId::VowelSchwa,   72.0f, 0.97f, 0.99f, 0.82f},
        {PhonemeId::ConsL,        76.0f, 0.99f, 1.04f, 0.86f},
        {PhonemeId::DiphthongOU, 255.0f, 1.06f, 0.95f, 1.12f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    engine.reset_state();
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    const size_t n = engine.render_sequence(hello_12e, 6, g_pcm, MAX_PCM, 22.0f);
    if (!check(write_wav_file("build/hello.wav", g_pcm, n, SAMPLE_RATE), "write build/hello.wav")) return false;

    std::printf("  15ms Trajectory across Phase 1.2E Hello (active speech @ 100ms):\n");
    std::printf("    t(ms) | Phoneme |   RMS  | ZCR(Hz) |  F1(Hz) |  F2(Hz)\n");
    const size_t hop = static_cast<size_t>(0.015f * SAMPLE_RATE);
    const size_t win = static_cast<size_t>(0.024f * SAMPLE_RATE);
    for (size_t pos = static_cast<size_t>(0.090f * SAMPLE_RATE);
         pos + win <= static_cast<size_t>(0.570f * SAMPLE_RATE);
         pos += hop) {
        const float ms = 1000.0f * static_cast<float>(pos) / static_cast<float>(SAMPLE_RATE);
        const char* seg = "SIL";
        if (ms >= 100.0f && ms < 160.0f) seg = "/h/";
        else if (ms < 232.0f) seg = "/@/";
        else if (ms < 308.0f) seg = "/l/";
        else if (ms < 563.0f) seg = "/oU/";
        std::printf("    %5.1f | %-7s | %.4f | %7.0f | %7.0f | %7.0f\n",
                    ms, seg, measure_pcm(g_pcm + pos, win).rms, measure_zcr_hz(g_pcm + pos, win),
                    peak_dft_i16(g_pcm + pos, win, 180.0f, 950.0f, 20.0f),
                    peak_dft_i16(g_pcm + pos, win, 700.0f, 2600.0f, 25.0f));
    }
    return true;
}

bool test_4_seven_words_and_before_after() {
    std::printf("\n[Step 5] Generating 7 Target Words & 1.2C->1.2E Before/After Comparisons\n");

    const PhonemeEvent w_hello[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        60.0f, 0.96f, 0.97f, 0.85f},
        {PhonemeId::VowelSchwa,   72.0f, 0.97f, 0.99f, 0.82f},
        {PhonemeId::ConsL,        76.0f, 0.99f, 1.04f, 0.86f},
        {PhonemeId::DiphthongOU, 255.0f, 1.06f, 0.95f, 1.12f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    const PhonemeEvent w_mama[] = {
        {PhonemeId::Silence,    100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsM,       85.0f, 0.98f, 1.02f, 0.92f},
        {PhonemeId::VowelA,     170.0f, 1.05f, 1.02f, 1.12f},
        {PhonemeId::ConsM,       78.0f, 0.98f, 0.96f, 0.88f},
        {PhonemeId::VowelSchwa, 135.0f, 0.96f, 0.92f, 0.82f},
        {PhonemeId::Silence,    180.0f, 1.00f, 1.00f, 0.00f}
    };
    // Edith: /i: d I th/
    const PhonemeEvent w_edith[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelI,  155.0f, 1.06f, 1.02f, 1.12f},
        {PhonemeId::ConsD,    72.0f, 0.99f, 1.01f, 0.96f},
        {PhonemeId::VowelIH, 105.0f, 0.98f, 0.95f, 0.86f},
        {PhonemeId::ConsTh,  105.0f, 0.96f, 0.94f, 0.92f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    // Apurbo: /@ p U r b oU/
    const PhonemeEvent w_apurbo[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelSchwa,   72.0f, 0.96f, 0.98f, 0.80f},
        {PhonemeId::ConsP,        80.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::VowelUH,     125.0f, 1.06f, 1.04f, 1.12f},
        {PhonemeId::ConsR,        62.0f, 1.02f, 1.00f, 0.92f},
        {PhonemeId::ConsB,        74.0f, 0.98f, 1.00f, 0.96f},
        {PhonemeId::DiphthongOU, 220.0f, 1.01f, 0.94f, 0.98f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    // Music: /m j u: z I k/
    const PhonemeEvent w_music[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsM,    75.0f, 0.98f, 1.01f, 0.90f},
        {PhonemeId::ConsY,    62.0f, 1.03f, 1.06f, 0.96f},
        {PhonemeId::VowelU,  145.0f, 1.06f, 1.02f, 1.12f},
        {PhonemeId::ConsZ,    98.0f, 1.00f, 0.98f, 0.96f},
        {PhonemeId::VowelIH,  95.0f, 0.97f, 0.94f, 0.88f},
        {PhonemeId::ConsK,    95.0f, 0.96f, 0.95f, 1.00f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    // Bengali Ami: /a m i/
    const PhonemeEvent w_ami[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelA,  165.0f, 1.04f, 1.02f, 1.08f},
        {PhonemeId::ConsM,    75.0f, 1.00f, 0.98f, 0.90f},
        {PhonemeId::VowelI,  180.0f, 0.98f, 0.95f, 1.00f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };
    // Bengali Tumi: /t u m i/
    const PhonemeEvent w_tumi[] = {
        {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsT,    72.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::VowelU,  148.0f, 1.05f, 1.00f, 1.10f},
        {PhonemeId::ConsM,    75.0f, 0.98f, 0.97f, 0.90f},
        {PhonemeId::VowelI,  175.0f, 0.97f, 0.94f, 0.98f},
        {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
    };

    struct WordSpec {
        const char* label;
        const char* out_wav;
        const char* ref_12c_wav;
        const char* ab_wav;
        const PhonemeEvent* seq;
        size_t count;
    };

    const WordSpec words[7] = {
        {"Hello",        "build/hello.wav",        "../integration_phase1_2c_intelligibility/build/word_en_hello.wav",  "build/ab_12c_vs_12e_hello.wav",  w_hello,  sizeof(w_hello) / sizeof(w_hello[0])},
        {"Mama",         "build/mama.wav",         "../integration_phase1_2c_intelligibility/build/word_en_mama.wav",   "build/ab_12c_vs_12e_mama.wav",   w_mama,   sizeof(w_mama) / sizeof(w_mama[0])},
        {"Edith",        "build/edith.wav",        "../integration_phase1_2c_intelligibility/build/word_en_edith.wav",  "build/ab_12c_vs_12e_edith.wav",  w_edith,  sizeof(w_edith) / sizeof(w_edith[0])},
        {"Apurbo",       "build/apurbo.wav",       "../integration_phase1_2c_intelligibility/build/word_en_apurbo.wav", "build/ab_12c_vs_12e_apurbo.wav", w_apurbo, sizeof(w_apurbo) / sizeof(w_apurbo[0])},
        {"Music",        "build/music.wav",        "../integration_phase1_2c_intelligibility/build/word_en_music.wav",  "build/ab_12c_vs_12e_music.wav",  w_music,  sizeof(w_music) / sizeof(w_music[0])},
        {"Bengali Ami",  "build/bengali_ami.wav",  "../integration_phase1_2c_intelligibility/build/word_bn_ami.wav",    "build/ab_12c_vs_12e_ami.wav",    w_ami,    sizeof(w_ami) / sizeof(w_ami[0])},
        {"Bengali Tumi", "build/bengali_tumi.wav", "../integration_phase1_2c_intelligibility/build/word_bn_tumi.wav",   "build/ab_12c_vs_12e_tumi.wav",   w_tumi,   sizeof(w_tumi) / sizeof(w_tumi[0])}
    };

    EdithEngine engine;
    size_t all_ab_cur = 0;
    const size_t gap = static_cast<size_t>(0.35f * SAMPLE_RATE);
    const size_t word_gap = static_cast<size_t>(0.65f * SAMPLE_RATE);

    for (size_t k = 0; k < 7; ++k) {
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const size_t n = engine.render_sequence(words[k].seq, words[k].count, g_pcm, MAX_PCM, 22.0f);
        const PcmStats st = measure_pcm(g_pcm, n);
        if (!check(n > 0 && st.clips == 0 && st.peak > 2000 && std::fabs(st.dc) < 0.005, "word clean")) return false;
        if (!check(write_wav_file(words[k].out_wav, g_pcm, n, SAMPLE_RATE), words[k].out_wav)) return false;

        std::printf("  %-14s -> %-23s | %5zu smp (%5.1fms) | pk=%5d rms=%.4f dc=%.5f\n",
                    words[k].label, words[k].out_wav, n, 1000.0 * static_cast<double>(n) / SAMPLE_RATE,
                    st.peak, st.rms, st.dc);

        // Before (1.2C) vs After (1.2E) comparison
        uint32_t sr12c = 0;
        const size_t n12c = read_wav_mono16(words[k].ref_12c_wav, g_12c, MAX_PCM, sr12c);
        if (!check(n12c > 0 && sr12c == SAMPLE_RATE, "read 1.2C reference WAV")) return false;
        size_t ab_cur = 0;
        for (size_t i = 0; i < n12c; ++i) g_ab[ab_cur++] = g_12c[i];
        for (size_t i = 0; i < gap; ++i)  g_ab[ab_cur++] = 0;
        for (size_t i = 0; i < n; ++i)    g_ab[ab_cur++] = g_pcm[i];
        if (!check(write_wav_file(words[k].ab_wav, g_ab, ab_cur, SAMPLE_RATE), words[k].ab_wav)) return false;

        if (all_ab_cur + ab_cur + word_gap < MAX_PCM) {
            for (size_t i = 0; i < ab_cur; ++i) g_pcm[all_ab_cur++] = g_ab[i];
            if (k < 6) {
                for (size_t i = 0; i < word_gap; ++i) {
                    // Wait: g_pcm is overwritten on next loop, accumulate into g_ab or separate buffer
                }
            }
        }
    }

    // Build combined all-7 before/after comparison WAV cleanly
    size_t combined_cur = 0;
    for (size_t k = 0; k < 7; ++k) {
        uint32_t sr12c = 0;
        const size_t n12c = read_wav_mono16(words[k].ref_12c_wav, g_12c, MAX_PCM, sr12c);
        engine.reset_state();
        engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
        const size_t n = engine.render_sequence(words[k].seq, words[k].count, g_pcm, MAX_PCM, 22.0f);
        for (size_t i = 0; i < n12c && combined_cur < MAX_PCM; ++i) g_ab[combined_cur++] = g_12c[i];
        for (size_t i = 0; i < gap && combined_cur < MAX_PCM; ++i)  g_ab[combined_cur++] = 0;
        for (size_t i = 0; i < n && combined_cur < MAX_PCM; ++i)    g_ab[combined_cur++] = g_pcm[i];
        if (k < 6) {
            for (size_t i = 0; i < word_gap && combined_cur < MAX_PCM; ++i) g_ab[combined_cur++] = 0;
        }
    }
    return check(write_wav_file("build/ab_12c_vs_12e_all_7_words.wav", g_ab, combined_cur, SAMPLE_RATE),
                 "write build/ab_12c_vs_12e_all_7_words.wav");
}

bool test_5_regression_memory_cpu_and_stability() {
    std::printf("\n[Regression] 60s Stability (incl. Stops/Glides), All Emotions, Memory & CPU\n");
    std::printf("  sizeof(EdithEngine) = %zu bytes (1.2C baseline = 348 bytes, delta = %+zd bytes, 0 heap)\n",
                sizeof(EdithEngine), static_cast<ssize_t>(sizeof(EdithEngine)) - 348);

    EdithEngine engine;
    const PhonemeEvent cycle[] = {
        {PhonemeId::ConsP,       75.0f,  1.00f, 1.02f, 0.96f},
        {PhonemeId::VowelA,      140.0f, 1.02f, 1.04f, 1.02f},
        {PhonemeId::ConsB,       70.0f,  0.98f, 1.00f, 0.94f},
        {PhonemeId::VowelE,      135.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::ConsT,       72.0f,  1.00f, 1.02f, 0.96f},
        {PhonemeId::VowelI,      135.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::ConsD,       70.0f,  0.98f, 1.00f, 0.94f},
        {PhonemeId::VowelIH,     105.0f, 1.00f, 1.00f, 0.90f},
        {PhonemeId::ConsK,       80.0f,  0.98f, 1.00f, 0.96f},
        {PhonemeId::VowelUH,     115.0f, 1.00f, 0.98f, 0.95f},
        {PhonemeId::ConsR,       60.0f,  1.00f, 1.02f, 0.90f},
        {PhonemeId::ConsL,       70.0f,  1.00f, 1.04f, 0.88f},
        {PhonemeId::DiphthongOU, 180.0f, 1.04f, 0.96f, 1.08f}
    };
    engine.reset_state();
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    size_t total_60 = 0, clips_60 = 0;
    double max_dc = 0.0, rms_first = 0.0, rms_last = 0.0;
    for (int rep = 0; rep < 46; ++rep) {
        const size_t n = engine.render_sequence(cycle, sizeof(cycle) / sizeof(cycle[0]), g_pcm, MAX_PCM, 22.0f);
        const PcmStats st = measure_pcm(g_pcm, n);
        clips_60 += st.clips;
        total_60 += n;
        if (std::fabs(st.dc) > max_dc) max_dc = std::fabs(st.dc);
        if (rep == 0) rms_first = st.rms;
        if (rep == 45) rms_last = st.rms;
    }
    std::printf("  60s stability: %.2fs (%zu smp) | clips=%zu | max|DC|=%.5f | rms=%.4f->%.4f\n",
                static_cast<double>(total_60) / SAMPLE_RATE, total_60, clips_60, max_dc, rms_first, rms_last);
    if (!check(clips_60 == 0 && max_dc < 0.01 && std::fabs(rms_first - rms_last) < 0.01, "60s stability passed")) {
        return false;
    }

    // Tiny stop truncation & emotion check
    const PhonemeEvent tiny_stops[] = {
        {PhonemeId::ConsP, 12.0f, 1.0f, 1.0f, 1.0f},
        {PhonemeId::ConsD, 12.0f, 1.0f, 1.0f, 1.0f},
        {PhonemeId::ConsK, 12.0f, 1.0f, 1.0f, 1.0f},
        {PhonemeId::ConsY, 12.0f, 1.0f, 1.0f, 1.0f},
        {PhonemeId::VowelA, 15.0f, 1.0f, 1.0f, 1.0f}
    };
    engine.reset_state();
    const size_t nt = engine.render_sequence(tiny_stops, 5, g_pcm, 1000, 22.0f);
    if (!check(nt > 0 && measure_pcm(g_pcm, nt).clips == 0, "tiny stop durations clean")) return false;

    const PhonemeEvent bench_seq[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        60.0f, 0.96f, 0.97f, 0.85f},
        {PhonemeId::VowelSchwa,   72.0f, 0.97f, 0.99f, 0.82f},
        {PhonemeId::ConsL,        76.0f, 0.99f, 1.04f, 0.86f},
        {PhonemeId::DiphthongOU, 255.0f, 1.06f, 0.95f, 1.12f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    const auto t0 = std::chrono::steady_clock::now();
    size_t b_smp = 0;
    for (int i = 0; i < 100; ++i) {
        engine.reset_state();
        b_smp += engine.render_sequence(bench_seq, 6, g_pcm, MAX_PCM, 22.0f);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
    const double ms_per_s = us / ((static_cast<double>(b_smp) / SAMPLE_RATE) * 1000.0);
    std::printf("  Host x86_64 CPU cost: %.3f ms / 1.0s audio (%.0fx realtime)\n", ms_per_s, 1000.0 / ms_per_s);
    return true;
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2E Phonetic Accuracy & Intelligibility Suite ===\n");
    bool ok = true;
    ok = test_1_stops_incremental() && ok;
    ok = test_2_nasals_liquids_glides_vowels() && ok;
    ok = test_3_hello_diagnostic_12e() && ok;
    ok = test_4_seven_words_and_before_after() && ok;
    ok = test_5_regression_memory_cpu_and_stability() && ok;

    if (!ok) {
        std::fprintf(stderr, "\nPHASE 1.2E SUITE FAILED.\n");
        return 1;
    }
    std::printf("\nALL PHASE 1.2E PHONETIC TESTS PASSED.\n");
    return 0;
}
