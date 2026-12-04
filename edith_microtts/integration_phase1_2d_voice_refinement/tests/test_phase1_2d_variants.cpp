#include "edith_engine.hpp"
#include "edith_phonemes.hpp"
#include "edith_tuning.hpp"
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
int16_t g_tmp[MAX_PCM];
int16_t g_phrase_buf[4][MAX_PCM / 4];
size_t g_phrase_len[4]{};
int16_t g_variant_buf[4][MAX_PCM];
size_t g_variant_len[4]{};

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

// Shared test phrase definitions (identical phoneme sequences & timing across A, B, C, D)
const PhonemeEvent SEQ_HELLO[] = {
    {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
    {PhonemeId::ConsH,        48.0f, 0.95f, 0.96f, 0.68f},
    {PhonemeId::VowelSchwa,   60.0f, 0.96f, 0.99f, 0.74f},
    {PhonemeId::ConsL,        65.0f, 0.99f, 1.07f, 0.88f},
    {PhonemeId::DiphthongOU, 265.0f, 1.07f, 0.96f, 1.12f},
    {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
};

const PhonemeEvent SEQ_MAMA[] = {
    {PhonemeId::Silence,    100.0f, 1.00f, 1.00f, 0.00f},
    {PhonemeId::ConsM,       80.0f, 0.98f, 1.02f, 0.92f},
    {PhonemeId::VowelA,     170.0f, 1.05f, 1.02f, 1.12f},
    {PhonemeId::ConsM,       75.0f, 0.98f, 0.96f, 0.88f},
    {PhonemeId::VowelSchwa, 130.0f, 0.96f, 0.92f, 0.80f},
    {PhonemeId::Silence,    180.0f, 1.00f, 1.00f, 0.00f}
};

const PhonemeEvent SEQ_HELLO_EDITH[] = {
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

const PhonemeEvent SEQ_BN_AMI[] = {
    {PhonemeId::Silence, 100.0f, 1.00f, 1.00f, 0.00f},
    {PhonemeId::VowelA,  165.0f, 1.04f, 1.02f, 1.08f},
    {PhonemeId::ConsM,    75.0f, 1.00f, 0.98f, 0.90f},
    {PhonemeId::VowelI,  180.0f, 0.98f, 0.95f, 1.00f},
    {PhonemeId::Silence, 180.0f, 1.00f, 1.00f, 0.00f}
};

struct PhraseSpec {
    const char* name;
    const char* ab_wav;
    const char* ref_12c_wav;
    const PhonemeEvent* seq;
    size_t count;
    float trans_ms;
};

const PhraseSpec PHRASES[4] = {
    {"Hello",       "build/ab_hello.wav",       "../integration_phase1_2c_intelligibility/build/word_en_hello.wav",       SEQ_HELLO,       sizeof(SEQ_HELLO) / sizeof(SEQ_HELLO[0]),             24.0f},
    {"Mama",        "build/ab_mama.wav",        "../integration_phase1_2c_intelligibility/build/word_en_mama.wav",        SEQ_MAMA,        sizeof(SEQ_MAMA) / sizeof(SEQ_MAMA[0]),               22.0f},
    {"Hello EDITH", "build/ab_hello_edith.wav", "../integration_phase1_2c_intelligibility/build/word_en_hello_edith.wav", SEQ_HELLO_EDITH, sizeof(SEQ_HELLO_EDITH) / sizeof(SEQ_HELLO_EDITH[0]), 24.0f},
    {"Bengali Ami", "build/ab_bn_ami.wav",      "../integration_phase1_2c_intelligibility/build/word_bn_ami.wav",         SEQ_BN_AMI,      sizeof(SEQ_BN_AMI) / sizeof(SEQ_BN_AMI[0]),           22.0f}
};

const char VARIANT_IDS[4] = {'A', 'B', 'C', 'D'};
const char* VARIANT_WAVS[4] = {
    "build/variant_A_12c_ref.wav",
    "build/variant_B_smoother.wav",
    "build/variant_C_warmer.wav",
    "build/variant_D_articulate.wav"
};

bool evaluate_vowels_and_consonants(const VoiceTuningProfile& p) {
    EdithEngine engine;
    const PhonemeId v_ids[6] = {
        PhonemeId::VowelA, PhonemeId::VowelE, PhonemeId::VowelI,
        PhonemeId::VowelO, PhonemeId::VowelU, PhonemeId::VowelSchwa
    };

    double rel_env[6][14]{};
    double min_rms = 10.0, max_rms = 0.0;
    double a_h1 = 0.0, i_hi = 0.0, u_mid = 0.0;
    double v_rms[6]{};
    double v_cent[6]{};
    size_t total_clips = 0;
    double max_dc = 0.0;

    std::printf("\n--- Variant %s (%s) | f0=%.1fHz fscl=%.2fx bright=%.2f breath=%.2f saw/sin=%.2f/%.2f r=%.2f ---\n",
                p.id, p.label, p.voice.pitch, p.voice.formant_scale, p.voice.brightness, p.voice.breathiness,
                p.glottal_saw_weight, p.glottal_sine_weight, p.lip_rad_r);

    for (int k = 0; k < 6; ++k) {
        engine.reset_state();
        engine.set_tuning(p, EmotionMode::Normal);
        const PhonemeEvent seq[] = {
            {PhonemeId::Silence, 40.0f,  1.0f, 1.0f, 0.0f},
            {v_ids[k],           260.0f, 1.0f, 1.0f, 1.0f},
            {PhonemeId::Silence, 140.0f, 1.0f, 1.0f, 0.0f}
        };
        engine.render_sequence(seq, 3, g_pcm, MAX_PCM, 24.0f);
        const size_t s_v = static_cast<size_t>(0.040f * SAMPLE_RATE);
        const size_t n_v = static_cast<size_t>(0.260f * SAMPLE_RATE);
        const PcmStats st = measure_pcm(g_pcm + s_v, n_v);
        v_rms[k] = st.rms;
        total_clips += st.clips;
        if (std::fabs(st.dc) > max_dc) max_dc = std::fabs(st.dc);
        if (st.rms < min_rms) min_rms = st.rms;
        if (st.rms > max_rms) max_rms = st.rms;
        if (!check(st.clips == 0 && st.rms > 0.08, "vowel clean and audible")) return false;

        const int16_t* mid = g_pcm + s_v + n_v / 2 - 1024;
        const BandMetrics bm = measure_bands(mid, 2048);
        v_cent[k] = bm.centroid_hz;
        double h_db[14]{}, hmax = -200.0;
        for (int h = 1; h <= 14; ++h) {
            const double m = dft_mag_i16(mid, 2048, p.voice.pitch * static_cast<float>(h));
            h_db[h - 1] = 20.0 * std::log10(m + 1e-9);
            if (h_db[h - 1] > hmax) hmax = h_db[h - 1];
        }
        for (int h = 0; h < 14; ++h) rel_env[k][h] = h_db[h] - hmax;

        if (k == 0) a_h1 = rel_env[k][0];
        if (k == 2) i_hi = bm.hi_pct;
        if (k == 4) u_mid = bm.mid_pct;

        std::printf("  %-3s | rms=%.4f pk=%5d | cent=%4.0fHz | E=%4.1f/%4.1f/%4.1f%% | H1..6={%5.1f,%5.1f,%5.1f,%5.1f,%5.1f,%5.1f}\n",
                    phoneme_name(v_ids[k]), st.rms, st.peak, bm.centroid_hz,
                    bm.lo_pct, bm.mid_pct, bm.hi_pct,
                    rel_env[k][0], rel_env[k][1], rel_env[k][2], rel_env[k][3], rel_env[k][4], rel_env[k][5]);
    }

    double min_sep = 1e9, sum_sep = 0.0, sep_a_sch = 0.0, sep_o_u = 0.0, sep_i_e = 0.0;
    int pairs = 0;
    for (int i = 0; i < 6; ++i) {
        for (int j = i + 1; j < 6; ++j) {
            double sq = 0.0;
            for (int h = 0; h < 14; ++h) {
                const double d = rel_env[i][h] - rel_env[j][h];
                sq += d * d;
            }
            const double dist = std::sqrt(sq / 14.0);
            sum_sep += dist;
            ++pairs;
            if (dist < min_sep) min_sep = dist;
            if (i == 0 && j == 5) sep_a_sch = dist;
            if (i == 3 && j == 4) sep_o_u = dist;
            if (i == 1 && j == 2) sep_i_e = dist;
        }
    }
    const double spread = max_rms / (min_rms + 1e-12);
    std::printf("  Vowels: RMS spread=%.2fx | MeanSep=%.2fdB MinSep=%.2fdB | /a/-/@/=%.2fdB /o/-/u/=%.2fdB /e/-/i/=%.2fdB | /a/H1=%.1fdB /i/hi=%.1f%% /u/mid=%.1f%%\n",
                spread, sum_sep / pairs, min_sep, sep_a_sch, sep_o_u, sep_i_e, a_h1, i_hi, u_mid);
    if (!check(spread < 1.38 && min_sep > 5.0, "6-vowel balance & distinctiveness check")) return false;

    // 7 consonants
    const PhonemeId c_ids[7] = {
        PhonemeId::ConsM, PhonemeId::ConsN, PhonemeId::ConsL,
        PhonemeId::ConsZ, PhonemeId::ConsS, PhonemeId::ConsSh, PhonemeId::ConsH
    };
    double c_rms[7]{}, c_cent[7]{};
    float f2_m = 0.0f, f2_n = 0.0f;
    for (int k = 0; k < 7; ++k) {
        engine.reset_state();
        engine.set_tuning(p, EmotionMode::Normal);
        const PhonemeEvent seq[] = {
            {PhonemeId::Silence, 40.0f,  1.0f, 1.0f, 0.0f},
            {c_ids[k],           220.0f, 1.0f, 1.0f, 1.0f},
            {PhonemeId::Silence, 140.0f, 1.0f, 1.0f, 0.0f}
        };
        engine.render_sequence(seq, 3, g_pcm, MAX_PCM, 24.0f);
        const size_t s_c = static_cast<size_t>(0.040f * SAMPLE_RATE);
        const size_t n_c = static_cast<size_t>(0.220f * SAMPLE_RATE);
        const PcmStats st = measure_pcm(g_pcm + s_c, n_c);
        c_rms[k] = st.rms;
        total_clips += st.clips;
        const int16_t* mid = g_pcm + s_c + n_c / 2 - 1024;
        c_cent[k] = measure_bands(mid, 2048).centroid_hz;
        const float f2_pk = peak_dft_i16(mid, 2048, 700.0f, 2400.0f, 20.0f);
        if (k == 0) f2_m = f2_pk;
        if (k == 1) f2_n = f2_pk;
        if (!check(st.clips == 0 && st.rms > 0.035, "consonant audible & unclipped")) return false;
    }
    std::printf("  Consonants: /m/ rms=%.4f cent=%.0fHz F2=%.0f | /n/ rms=%.4f cent=%.0fHz F2=%.0f | /l/=%.4f | /z/=%.4f | /s/ cent=%.0f | /sh/ cent=%.0f | /h/ rms=%.4f cent=%.0f\n",
                c_rms[0], c_cent[0], f2_m, c_rms[1], c_cent[1], f2_n, c_rms[2], c_rms[3], c_cent[4], c_cent[5], c_rms[6], c_cent[6]);
    if (!check(f2_n >= f2_m + 350.0f && c_cent[4] > c_cent[5] + 2500.0, "consonant place contrast preserved")) return false;
    (void)v_rms;
    (void)v_cent;
    return true;
}

bool render_and_measure_variants() {
    std::printf("\n[Phase 1.2D] Generating & Measuring Variants A, B, C, D Across Identical Phrases\n");
    EdithEngine engine;
    const size_t phrase_gap = static_cast<size_t>(0.35f * SAMPLE_RATE);

    for (size_t v = 0; v < 4; ++v) {
        const VoiceTuningProfile& p = get_variant_profile(VARIANT_IDS[v]);
        if (!evaluate_vowels_and_consonants(p)) return false;

        size_t var_cur = 0;
        double phrase_rms[4]{};
        for (size_t ph = 0; ph < 4; ++ph) {
            engine.reset_state();
            engine.set_tuning(p, EmotionMode::Normal);
            const size_t n = engine.render_sequence(PHRASES[ph].seq, PHRASES[ph].count,
                                                    g_phrase_buf[ph], MAX_PCM / 4, PHRASES[ph].trans_ms);
            g_phrase_len[ph] = n;
            const PcmStats st = measure_pcm(g_phrase_buf[ph], n);
            phrase_rms[ph] = st.rms;
            const int16_t max_d = max_abs_delta(g_phrase_buf[ph], 0, n);
            if (!check(n > 0 && st.clips == 0 && std::fabs(st.dc) < 0.005, "phrase clean")) return false;

            // Verify Variant A bit-exact parity against Phase 1.2C WAVs
            if (v == 0) {
                uint32_t sr12c = 0;
                const size_t n12c = read_wav_mono16(PHRASES[ph].ref_12c_wav, g_tmp, MAX_PCM, sr12c);
                const bool exact = (n12c == n) && (sr12c == SAMPLE_RATE) &&
                                   (std::memcmp(g_tmp, g_phrase_buf[ph], n * sizeof(int16_t)) == 0);
                if (!check(exact, "Variant A bit-exact parity with Phase 1.2C WAV")) return false;
            }

            // Phrase-specific transition & C-V contrast telemetry
            if (ph == 0) { // Hello: /h/ /@/ /l/ /oU/
                const size_t s_h   = static_cast<size_t>(0.100f * SAMPLE_RATE);
                const size_t n_h   = static_cast<size_t>(0.048f * SAMPLE_RATE);
                const size_t s_sch = s_h + n_h;
                const size_t n_sch = static_cast<size_t>(0.060f * SAMPLE_RATE);
                const size_t s_l   = s_sch + n_sch;
                const size_t n_l   = static_cast<size_t>(0.065f * SAMPLE_RATE);
                const size_t s_ou  = s_l + n_l;
                const size_t n_ou  = static_cast<size_t>(0.265f * SAMPLE_RATE);
                const double r_h   = measure_pcm(g_phrase_buf[ph] + s_h, n_h).rms;
                const double r_sch = measure_pcm(g_phrase_buf[ph] + s_sch, n_sch).rms;
                const double r_l   = measure_pcm(g_phrase_buf[ph] + s_l, n_l).rms;
                const double r_ou  = measure_pcm(g_phrase_buf[ph] + s_ou, n_ou).rms;
                const double r_end = measure_pcm(g_phrase_buf[ph] + s_ou + n_ou - 1400, 1000).rms;
                const double z_h   = measure_zcr_hz(g_phrase_buf[ph] + s_h + 200, n_h - 300);
                const float f1_on  = peak_dft_i16(g_phrase_buf[ph] + s_ou + 220, 768, 220.0f, 750.0f, 10.0f);
                const float f2_on  = peak_dft_i16(g_phrase_buf[ph] + s_ou + 220, 768, 750.0f, 1450.0f, 15.0f);
                const float f1_end = peak_dft_i16(g_phrase_buf[ph] + s_ou + n_ou - 768 - 440, 768, 220.0f, 750.0f, 10.0f);
                const float f2_end = peak_dft_i16(g_phrase_buf[ph] + s_ou + n_ou - 768 - 440, 768, 750.0f, 1450.0f, 15.0f);
                std::printf("  [Phrase Hello] pk=%5d rms=%.4f dc=%.5f max_d=%4d | /h/=%.4f(zcr=%.0f) /@/=%.4f /l/=%.4f /oU/=%.4f(end=%.4f) | (%3.0f,%4.0f)->(%3.0f,%4.0f)\n",
                            st.peak, st.rms, st.dc, max_d, r_h, z_h, r_sch, r_l, r_ou, r_end, f1_on, f2_on, f1_end, f2_end);
            } else if (ph == 1) { // Mama: /m/ /a/ /m/ /@/
                const size_t s_m1 = static_cast<size_t>(0.100f * SAMPLE_RATE);
                const size_t n_m1 = static_cast<size_t>(0.080f * SAMPLE_RATE);
                const size_t s_a  = s_m1 + n_m1;
                const size_t n_a  = static_cast<size_t>(0.170f * SAMPLE_RATE);
                const double r_m1 = measure_pcm(g_phrase_buf[ph] + s_m1 + 250, n_m1 - 500).rms;
                const double r_a  = measure_pcm(g_phrase_buf[ph] + s_a + 400, n_a - 800).rms;
                const double z_m1 = measure_zcr_hz(g_phrase_buf[ph] + s_m1 + 250, n_m1 - 500);
                const int16_t seam = max_abs_delta(g_phrase_buf[ph], s_a - 3, s_a + 3);
                std::printf("  [Phrase Mama ] pk=%5d rms=%.4f dc=%.5f max_d=%4d seam=%4d | /m/=%.4f(zcr=%.0fHz) /a/=%.4f | a/m=%.2fx\n",
                            st.peak, st.rms, st.dc, max_d, seam, r_m1, z_m1, r_a, r_a / (r_m1 + 1e-12));
            } else if (ph == 2) { // Hello EDITH
                std::printf("  [Phrase H-ED ] pk=%5d rms=%.4f dc=%.5f max_d=%4d | len=%zu smp (%.1fms)\n",
                            st.peak, st.rms, st.dc, max_d, n, 1000.0 * static_cast<double>(n) / SAMPLE_RATE);
            } else if (ph == 3) { // Bengali Ami
                const size_t s_a  = static_cast<size_t>(0.100f * SAMPLE_RATE);
                const size_t n_a  = static_cast<size_t>(0.165f * SAMPLE_RATE);
                const size_t s_m  = s_a + n_a;
                const size_t n_m  = static_cast<size_t>(0.075f * SAMPLE_RATE);
                const size_t s_i  = s_m + n_m;
                const size_t n_i  = static_cast<size_t>(0.180f * SAMPLE_RATE);
                const double r_a  = measure_pcm(g_phrase_buf[ph] + s_a + 350, n_a - 700).rms;
                const double r_m  = measure_pcm(g_phrase_buf[ph] + s_m + 220, n_m - 440).rms;
                const double r_i  = measure_pcm(g_phrase_buf[ph] + s_i + 350, n_i - 700).rms;
                const double z_i  = measure_zcr_hz(g_phrase_buf[ph] + s_i + 350, n_i - 700);
                std::printf("  [Phrase BN   ] pk=%5d rms=%.4f dc=%.5f max_d=%4d | /a/=%.4f /m/=%.4f /i/=%.4f(zcr=%.0fHz)\n",
                            st.peak, st.rms, st.dc, max_d, r_a, r_m, r_i, z_i);
            }

            // Append phrase to per-variant combined WAV
            for (size_t i = 0; i < n; ++i) g_variant_buf[v][var_cur++] = g_phrase_buf[ph][i];
            if (ph < 3) {
                for (size_t i = 0; i < phrase_gap; ++i) g_variant_buf[v][var_cur++] = 0;
            }
        }
        g_variant_len[v] = var_cur;
        if (!check(write_wav_file(VARIANT_WAVS[v], g_variant_buf[v], var_cur, SAMPLE_RATE), VARIANT_WAVS[v])) {
            return false;
        }
        double pmin = phrase_rms[0], pmax = phrase_rms[0];
        for (int k = 1; k < 4; ++k) {
            if (phrase_rms[k] < pmin) pmin = phrase_rms[k];
            if (phrase_rms[k] > pmax) pmax = phrase_rms[k];
        }
        std::printf("  -> Wrote %-32s (%zu smp) | Phrase RMS spread=%.2fx\n",
                    VARIANT_WAVS[v], var_cur, pmax / (pmin + 1e-12));
    }

    // Now write per-phrase side-by-side A -> B -> C -> D comparison WAVs (identical phrase lengths!)
    for (size_t ph = 0; ph < 4; ++ph) {
        size_t ab_cur = 0;
        for (size_t v = 0; v < 4; ++v) {
            const VoiceTuningProfile& p = get_variant_profile(VARIANT_IDS[v]);
            engine.reset_state();
            engine.set_tuning(p, EmotionMode::Normal);
            const size_t n = engine.render_sequence(PHRASES[ph].seq, PHRASES[ph].count,
                                                    g_tmp, MAX_PCM, PHRASES[ph].trans_ms);
            for (size_t i = 0; i < n; ++i) g_pcm[ab_cur++] = g_tmp[i];
            if (v < 3) {
                for (size_t i = 0; i < phrase_gap; ++i) g_pcm[ab_cur++] = 0;
            }
        }
        if (!check(write_wav_file(PHRASES[ph].ab_wav, g_pcm, ab_cur, SAMPLE_RATE), PHRASES[ph].ab_wav)) {
            return false;
        }
        std::printf("  -> Wrote A->B->C->D %-26s (%zu smp, %.2fs)\n",
                    PHRASES[ph].ab_wav, ab_cur, static_cast<double>(ab_cur) / SAMPLE_RATE);
    }

    // Also create one combined A-B-C-D master sequence for quick sequential listening
    size_t master_cur = 0;
    const size_t block_gap = static_cast<size_t>(0.65f * SAMPLE_RATE);
    for (size_t ph = 0; ph < 4; ++ph) {
        for (size_t v = 0; v < 4; ++v) {
            const VoiceTuningProfile& p = get_variant_profile(VARIANT_IDS[v]);
            engine.reset_state();
            engine.set_tuning(p, EmotionMode::Normal);
            const size_t n = engine.render_sequence(PHRASES[ph].seq, PHRASES[ph].count,
                                                    g_tmp, MAX_PCM, PHRASES[ph].trans_ms);
            for (size_t i = 0; i < n && master_cur < MAX_PCM; ++i) g_pcm[master_cur++] = g_tmp[i];
            if (v < 3) {
                for (size_t i = 0; i < phrase_gap && master_cur < MAX_PCM; ++i) g_pcm[master_cur++] = 0;
            }
        }
        if (ph < 3) {
            for (size_t i = 0; i < block_gap && master_cur < MAX_PCM; ++i) g_pcm[master_cur++] = 0;
        }
    }
    if (!check(write_wav_file("build/ab_all_phrases_ABCD.wav", g_pcm, master_cur, SAMPLE_RATE),
               "write build/ab_all_phrases_ABCD.wav")) return false;
    std::printf("  -> Wrote master A->B->C->D %-18s (%zu smp, %.2fs)\n",
                "build/ab_all_phrases_ABCD.wav", master_cur, static_cast<double>(master_cur) / SAMPLE_RATE);

    return true;
}

bool test_regression_emotions_stability_cpu_and_memory() {
    std::printf("\n[Regression] Emotions (5), 60s Stability, Memory & CPU Across Variants A..D\n");
    std::printf("  sizeof(EdithEngine) = %zu bytes (1.2C baseline = 348 bytes, delta = %+zd bytes, 0 heap)\n",
                sizeof(EdithEngine), static_cast<ssize_t>(sizeof(EdithEngine)) - 348);
    if (!check(sizeof(EdithEngine) <= 368u, "EdithEngine footprint bounded (<= 368 bytes)")) return false;

    const EmotionMode modes[5] = {
        EmotionMode::Normal, EmotionMode::Happy, EmotionMode::Sleepy, EmotionMode::Sad, EmotionMode::Excited
    };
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
    };

    EdithEngine engine;
    for (size_t v = 0; v < 4; ++v) {
        const VoiceTuningProfile& p = get_variant_profile(VARIANT_IDS[v]);

        // Phase 1.1 transition & silence-exact-zero regression on this variant
        const PhonemeEvent trans_seq[] = {
            {PhonemeId::Silence, 60.0f,  1.00f, 1.00f, 0.0f},
            {PhonemeId::ConsM,   100.0f, 0.98f, 1.02f, 0.95f},
            {PhonemeId::VowelA,  180.0f, 1.02f, 1.08f, 1.00f},
            {PhonemeId::VowelI,  180.0f, 1.08f, 1.12f, 1.00f},
            {PhonemeId::Silence, 80.0f,  1.00f, 1.00f, 0.0f}
        };
        engine.reset_state();
        engine.set_tuning(p, EmotionMode::Normal);
        const size_t nt = engine.render_sequence(trans_seq, 5, g_pcm, MAX_PCM, 28.0f);
        const size_t s0 = static_cast<size_t>(60.0f * 22050.0f / 1000.0f);
        const size_t s1 = s0 + static_cast<size_t>(100.0f * 22050.0f / 1000.0f);
        const size_t n_a = static_cast<size_t>(180.0f * 22050.0f / 1000.0f);
        const size_t s2 = s1 + n_a;
        const size_t s3 = s2 + n_a;
        for (size_t i = 0; i < s0; ++i) {
            if (!check(g_pcm[i] == 0, "leading silence exact 0")) return false;
        }
        for (size_t i = s3; i < nt; ++i) {
            if (!check(g_pcm[i] == 0, "trailing silence exact 0")) return false;
        }
        const int16_t d_a_mid = max_abs_delta(g_pcm, s1 + n_a / 2 - 45, s1 + n_a / 2 + 45);
        const int16_t d_i_mid = max_abs_delta(g_pcm, s2 + n_a / 2 - 45, s2 + n_a / 2 + 45);
        const int16_t d_ref = (d_i_mid > d_a_mid) ? d_i_mid : d_a_mid;
        const int16_t d_m_a = max_abs_delta(g_pcm, s1 - 2, s1 + 2);
        const int16_t d_a_i = max_abs_delta(g_pcm, s2 - 2, s2 + 2);
        if (!check(d_m_a <= d_a_mid && d_a_i <= d_ref + 200, "variant seam deltas smooth")) return false;

        // All 5 emotions clean
        for (EmotionMode m : modes) {
            engine.reset_state();
            engine.set_tuning(p, m);
            const size_t n = engine.render_sequence(SEQ_HELLO, sizeof(SEQ_HELLO) / sizeof(SEQ_HELLO[0]),
                                                    g_pcm, MAX_PCM, p.cv_transition_ms);
            const PcmStats st = measure_pcm(g_pcm, n);
            if (!check(n > 0 && st.clips == 0 && st.peak > 2000 && std::fabs(st.dc) < 0.005,
                       "variant emotion mode clean")) return false;
        }

        // 60s stability
        engine.reset_state();
        engine.set_tuning(p, EmotionMode::Normal);
        size_t total_60 = 0, clips_60 = 0;
        double max_dc_60 = 0.0, rms0 = 0.0, rms55 = 0.0;
        for (int rep = 0; rep < 56; ++rep) {
            const size_t n = engine.render_sequence(cycle, sizeof(cycle) / sizeof(cycle[0]),
                                                    g_pcm, MAX_PCM, p.cv_transition_ms);
            const PcmStats st = measure_pcm(g_pcm, n);
            clips_60 += st.clips;
            total_60 += n;
            if (std::fabs(st.dc) > max_dc_60) max_dc_60 = std::fabs(st.dc);
            if (rep == 0) rms0 = st.rms;
            if (rep == 55) rms55 = st.rms;
        }

        // CPU benchmark
        const auto t0 = std::chrono::steady_clock::now();
        size_t b_smp = 0;
        for (int i = 0; i < 100; ++i) {
            engine.reset_state();
            b_smp += engine.render_sequence(SEQ_HELLO, sizeof(SEQ_HELLO) / sizeof(SEQ_HELLO[0]),
                                            g_pcm, MAX_PCM, p.cv_transition_ms);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        const double ms_per_s = us / ((static_cast<double>(b_smp) / SAMPLE_RATE) * 1000.0);

        std::printf("  Variant %s | 5 emotions OK | 60s=%.1fs clips=%zu max|DC|=%.5f rms=%.4f->%.4f | CPU=%.3f ms/s (%.0fx RT)\n",
                    p.id, static_cast<double>(total_60) / SAMPLE_RATE, clips_60, max_dc_60,
                    rms0, rms55, ms_per_s, 1000.0 / ms_per_s);

        if (!check(clips_60 == 0 && std::fabs(rms0 - rms55) < 0.01 && max_dc_60 < 0.01,
                   "60s stability passed")) return false;
    }

    return true;
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2D Voice Identity & Speech Clarity Refinement ===\n");
    bool ok = true;
    ok = render_and_measure_variants() && ok;
    ok = test_regression_emotions_stability_cpu_and_memory() && ok;

    if (!ok) {
        std::fprintf(stderr, "\nPHASE 1.2D VARIANT SUITE FAILED.\n");
        return 1;
    }
    std::printf("\nALL PHASE 1.2D VARIANT & REGRESSION TESTS PASSED.\n");
    return 0;
}
