#include "edith_engine.hpp"
#include "edith_tuning.hpp"
#include <cmath>
#include <cstdio>

using namespace edith;

namespace {
constexpr float TWO_PI_F = 6.28318530717958647692f;
constexpr size_t MAX_PCM = SAMPLE_RATE * 10;
int16_t g_pcm[MAX_PCM];

double dft_mag(const int16_t* x, size_t n, float freq_hz) {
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

double measure_rms(const int16_t* x, size_t n) {
    double sq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double v = static_cast<double>(x[i]) / 32768.0;
        sq += v * v;
    }
    return std::sqrt(sq / static_cast<double>(n));
}

double measure_zcr_hz(const int16_t* x, size_t n) {
    size_t zc = 0;
    for (size_t i = 1; i < n; ++i) {
        if ((x[i - 1] >= 0 && x[i] < 0) || (x[i - 1] < 0 && x[i] >= 0)) ++zc;
    }
    return 0.5 * static_cast<double>(zc) * static_cast<double>(SAMPLE_RATE) / static_cast<double>(n);
}

void eval_profile(const VoiceTuningProfile& p) {
    EdithEngine eng;
    const PhonemeId v_ids[6] = {
        PhonemeId::VowelA, PhonemeId::VowelE, PhonemeId::VowelI,
        PhonemeId::VowelO, PhonemeId::VowelU, PhonemeId::VowelSchwa
    };
    double rel[6][14]{};
    double min_rms = 10.0, max_rms = 0.0;
    double hi_i = 0.0, mid_u = 0.0, a_h1 = 0.0;

    for (int k = 0; k < 6; ++k) {
        eng.reset_state();
        eng.set_tuning(p, EmotionMode::Normal);
        const PhonemeEvent seq[] = {
            {PhonemeId::Silence, 40.0f, 1.0f, 1.0f, 0.0f},
            {v_ids[k], 240.0f, 1.0f, 1.0f, 1.0f},
            {PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}
        };
        eng.render_sequence(seq, 3, g_pcm, MAX_PCM, 24.0f);
        const size_t s = static_cast<size_t>(0.040f * SAMPLE_RATE);
        const size_t n = static_cast<size_t>(0.240f * SAMPLE_RATE);
        const double r = measure_rms(g_pcm + s, n);
        if (r < min_rms) min_rms = r;
        if (r > max_rms) max_rms = r;

        const int16_t* mid = g_pcm + s + n / 2 - 1024;
        double h_db[14]{}, hmax = -200.0;
        for (int h = 1; h <= 14; ++h) {
            h_db[h - 1] = 20.0 * std::log10(dft_mag(mid, 2048, p.voice.pitch * static_cast<float>(h)) + 1e-9);
            if (h_db[h - 1] > hmax) hmax = h_db[h - 1];
        }
        for (int h = 0; h < 14; ++h) rel[k][h] = h_db[h] - hmax;

        double e_lo = 0, e_mid = 0, e_hi = 0, e_tot = 0;
        for (float f = 100.0f; f <= 8500.0f; f += 50.0f) {
            const double m = dft_mag(mid, 2048, f);
            const double pw = m * m;
            e_tot += pw;
            if (f < 1000.0f) e_lo += pw;
            else if (f < 3000.0f) e_mid += pw;
            else e_hi += pw;
        }
        if (k == 0) a_h1 = rel[0][0];
        if (k == 2) hi_i = 100.0 * e_hi / (e_tot + 1e-12);
        if (k == 4) mid_u = 100.0 * e_mid / (e_tot + 1e-12);
    }

    double min_sep = 1e9, sum_sep = 0.0;
    int pairs = 0;
    for (int i = 0; i < 6; ++i) {
        for (int j = i + 1; j < 6; ++j) {
            double sq = 0.0;
            for (int h = 0; h < 14; ++h) {
                const double d = rel[i][h] - rel[j][h];
                sq += d * d;
            }
            const double dist = std::sqrt(sq / 14.0);
            sum_sep += dist;
            ++pairs;
            if (dist < min_sep) min_sep = dist;
        }
    }

    // Measure Mama /m/ vs /a/ ZCR & RMS
    eng.reset_state();
    eng.set_tuning(p, EmotionMode::Normal);
    const PhonemeEvent mama[] = {
        {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::ConsM, 80.0f, 0.98f, 1.02f, 0.92f},
        {PhonemeId::VowelA, 170.0f, 1.05f, 1.02f, 1.12f},
        {PhonemeId::ConsM, 75.0f, 0.98f, 0.96f, 0.88f},
        {PhonemeId::VowelSchwa, 130.0f, 0.96f, 0.92f, 0.80f},
        {PhonemeId::Silence, 180.0f, 1.0f, 1.0f, 0.0f}
    };
    eng.render_sequence(mama, 6, g_pcm, MAX_PCM, 22.0f);
    const size_t s_m = static_cast<size_t>(0.115f * SAMPLE_RATE);
    const size_t n_m = static_cast<size_t>(0.050f * SAMPLE_RATE);
    const size_t s_a = static_cast<size_t>(0.210f * SAMPLE_RATE);
    const size_t n_a = static_cast<size_t>(0.100f * SAMPLE_RATE);
    const double rms_m = measure_rms(g_pcm + s_m, n_m);
    const double rms_a = measure_rms(g_pcm + s_a, n_a);
    const double zcr_m = measure_zcr_hz(g_pcm + s_m, n_m);

    std::printf("%-24s | spread=%.2fx | meanSep=%5.2f minSep=%5.2f | /a/H1=%5.1fdB /i/hi=%4.1f%% /u/mid=%4.1f%% | /m/zcr=%4.0fHz a/m=%.2fx\n",
                p.label, max_rms / (min_rms + 1e-12), sum_sep / pairs, min_sep,
                a_h1, hi_i, mid_u, zcr_m, rms_a / (rms_m + 1e-12));
}
} // namespace

int main() {
    VoiceTuningProfile base = TUNING_VARIANT_A_REF;
    base.label = "0_Ref_12C";
    eval_profile(base);

    VoiceTuningProfile p1 = base;
    p1.label = "1_LipRad_0.80";
    p1.lip_rad_r = 0.80f;
    eval_profile(p1);

    VoiceTuningProfile p2 = base;
    p2.label = "2_LipRad_0.72";
    p2.lip_rad_r = 0.72f;
    eval_profile(p2);

    VoiceTuningProfile p3 = base;
    p3.label = "3_Glottal_0.70_0.30";
    p3.glottal_saw_weight = 0.70f;
    p3.glottal_sine_weight = 0.30f;
    eval_profile(p3);

    VoiceTuningProfile p4 = base;
    p4.label = "4_Tilt_950_2000";
    p4.tilt_base_hz = 950.0f;
    p4.tilt_span_hz = 2000.0f;
    eval_profile(p4);

    VoiceTuningProfile p5 = base;
    p5.label = "5_BW_1.20_fl115";
    p5.bw_scale = 1.20f;
    p5.bw_floor_hz = 115.0f;
    eval_profile(p5);

    VoiceTuningProfile p6 = base;
    p6.label = "6_F34_atten_0.70";
    p6.f34_attenuation = 0.70f;
    eval_profile(p6);

    VoiceTuningProfile p7 = base;
    p7.label = "7_NasalF2_0.55";
    p7.nasal_f2_mul = 0.55f;
    eval_profile(p7);

    VoiceTuningProfile p8 = base;
    p8.label = "8_Pitch_265Hz";
    p8.voice.pitch = 265.0f;
    eval_profile(p8);

    return 0;
}
