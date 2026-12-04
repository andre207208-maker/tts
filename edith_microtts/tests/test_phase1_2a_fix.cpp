#include "edith_engine.hpp"
#include "edith_experimental.hpp"
#include "edith_phonemes.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include "wav_writer.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>

using namespace edith;
using namespace edith_exp;

namespace {

constexpr float TWO_PI_F = 6.28318530717958647692f;
constexpr size_t MAX_PCM = SAMPLE_RATE * 16;

int16_t g_ref_pcm[MAX_PCM];
int16_t g_var_pcm[5][MAX_PCM];
int16_t g_mix_pcm[MAX_PCM * 2];

struct PcmStats {
    int16_t peak;
    double rms;
    size_t clips;
};

PcmStats calc_stats(const int16_t* pcm, size_t n) {
    PcmStats st{0, 0.0, 0};
    if (n == 0) return st;
    double sq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const int32_t v = pcm[i];
        const int32_t av = (v < 0) ? -v : v;
        if (av > st.peak) st.peak = static_cast<int16_t>(av);
        if (av >= 32760) ++st.clips;
        const double nf = static_cast<double>(v) / 32768.0;
        sq += nf * nf;
    }
    st.rms = std::sqrt(sq / static_cast<double>(n));
    return st;
}

double dft_mag_f32(const float* x, size_t n, float freq_hz) {
    double re = 0.0, im = 0.0;
    const double w = static_cast<double>(TWO_PI_F) * static_cast<double>(freq_hz) /
                     static_cast<double>(SAMPLE_RATE);
    for (size_t i = 0; i < n; ++i) {
        const double win = 0.5 - 0.5 * std::cos(static_cast<double>(TWO_PI_F) *
                                                static_cast<double>(i) /
                                                static_cast<double>(n));
        const double v = static_cast<double>(x[i]) * win;
        re += v * std::cos(w * static_cast<double>(i));
        im += v * std::sin(w * static_cast<double>(i));
    }
    return 4.0 * std::hypot(re, im) / static_cast<double>(n);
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

void test_oscillator_harmonics() {
    std::printf("=== STEP 1: ExpGlottalOscillator Fourier Verification @ 272.0 Hz ===\n");
    constexpr size_t N = 2048;
    float raw_old[N], rad_old[N];
    float raw_fix[N], rad_fix[N];

    ExpGlottalOscillator o1, o2;
    o1.reset();
    o2.reset();
    float p1 = 0.0f, p2 = 0.0f;
    for (int i = 0; i < 512; ++i) {
        p1 = o1.process(272.0f, EDITH_VOICE_V1.brightness, 0.0f, 0.0f, OscVariant::OldPhase12A);
        p2 = o2.process(272.0f, EDITH_VOICE_V1.brightness, 0.0f, 0.0f, OscVariant::FixedFourier);
    }
    for (size_t i = 0; i < N; ++i) {
        const float g1 = o1.process(272.0f, EDITH_VOICE_V1.brightness, 0.0f, 0.0f, OscVariant::OldPhase12A);
        const float g2 = o2.process(272.0f, EDITH_VOICE_V1.brightness, 0.0f, 0.0f, OscVariant::FixedFourier);
        raw_old[i] = g1;
        rad_old[i] = g1 - 0.72f * p1;
        p1 = g1;

        raw_fix[i] = g2;
        rad_fix[i] = g2 - 0.90f * p2;
        p2 = g2;
    }

    for (int k = 1; k <= 10; ++k) {
        const float fk = 272.0f * static_cast<float>(k);
        const double r_old = 20.0 * std::log10(dft_mag_f32(raw_old, N, fk) + 1e-9);
        const double d_old = 20.0 * std::log10(dft_mag_f32(rad_old, N, fk) + 1e-9);
        const double r_fix = 20.0 * std::log10(dft_mag_f32(raw_fix, N, fk) + 1e-9);
        const double d_fix = 20.0 * std::log10(dft_mag_f32(rad_fix, N, fk) + 1e-9);
        std::printf("  H%2d (%4.0f Hz): OLD(raw=%+6.1f rad=%+6.1f) | FIX(raw=%+6.1f rad=%+6.1f)\n",
                    k, fk, r_old, d_old, r_fix, d_fix);
    }
}

size_t render_isolated_vowels(ExperimentalEngine& eng,
                              const ExperimentConfig& cfg,
                              int16_t* out_pcm,
                              size_t seg_start[5],
                              size_t seg_end[5],
                              float& out_max_raw) {
    eng.set_config(cfg);
    eng.reset_state();
    out_max_raw = 0.0f;

    const PhonemeEvent ev_a[] = {{PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelA, 280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_e[] = {{PhonemeId::VowelE,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_i[] = {{PhonemeId::VowelI,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_o[] = {{PhonemeId::VowelO,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_u[] = {{PhonemeId::VowelU,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent* list[] = {ev_a, ev_e, ev_i, ev_o, ev_u};
    const size_t counts[] = {3, 2, 2, 2, 2};

    size_t cursor = 0;
    for (int k = 0; k < 5; ++k) {
        eng.reset_state();
        seg_start[k] = cursor;
        cursor += eng.render_sequence(list[k], counts[k], out_pcm + cursor, MAX_PCM - cursor, 26.0f);
        seg_end[k] = cursor;
        if (eng.last_max_raw_mix() > out_max_raw) {
            out_max_raw = eng.last_max_raw_mix();
        }
    }
    return cursor;
}

void analyze_variant(const char* label,
                     const int16_t* pcm,
                     float f0_nom,
                     float max_raw_mix) {
    std::printf("\n--- %s (max|raw_mix|=%.3f) ---\n", label, max_raw_mix);

    // Mid-vowel sample centers: 260ms, 760ms, 1260ms, 1760ms, 2260ms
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
    size_t total_clips = 0;

    for (int k = 0; k < 5; ++k) {
        const PcmStats st = calc_stats(pcm + sound_start[k], sound_len);
        if (st.rms < min_rms) min_rms = st.rms;
        if (st.rms > max_rms) max_rms = st.rms;
        total_clips += st.clips;

        const size_t win_n = 2048;
        const int16_t* ptr = pcm + (mid_samples[k] - win_n / 2);

        float f0_est = f0_nom;
        peak_dft_i16(ptr, win_n, f0_nom, 15.0f, 1.0f, f0_est);

        double h_db[12]{};
        double max_h_db = -200.0;
        double e_lo = 0.0, e_hi = 0.0, sum_fh = 0.0, sum_e = 0.0;

        for (int h = 1; h <= 12; ++h) {
            const float target_f = f0_est * static_cast<float>(h);
            float actual_f = target_f;
            const double m = peak_dft_i16(ptr, win_n, target_f,
                                          12.0f * static_cast<float>(h) / 5.0f + 4.0f,
                                          2.0f, actual_f);
            h_db[h - 1] = 20.0 * std::log10(m + 1e-9);
            if (h_db[h - 1] > max_h_db) max_h_db = h_db[h - 1];
            const double pwr = m * m;
            sum_e += pwr;
            sum_fh += static_cast<double>(actual_f) * pwr;
            if (actual_f < 1100.0f) e_lo += pwr;
            else e_hi += pwr;
        }
        for (int h = 0; h < 12; ++h) {
            rel_env[k][h] = h_db[h] - max_h_db;
        }

        const double cent = sum_fh / (sum_e + 1e-12);
        const double hi_lo = 10.0 * std::log10((e_hi + 1e-12) / (e_lo + 1e-12));
        std::printf("  %-3s | rms=%.4f pk=%5d | cent=%4.0fHz hi/lo=%+5.1fdB | H1..H5={%+5.1f,%+5.1f,%+5.1f,%+5.1f,%+5.1f} | H1/H2=%+5.1f | H8=%+5.1f H10=%+5.1f H11=%+5.1f\n",
                    names[k], st.rms, st.peak, cent, hi_lo,
                    h_db[0], h_db[1], h_db[2], h_db[3], h_db[4],
                    h_db[0] - h_db[1], h_db[7], h_db[9], h_db[10]);
    }

    // Compute pairwise spectral separation (dB RMS across H1..H12)
    double min_sep = 1e9, sum_sep = 0.0;
    int pair_cnt = 0;
    int min_i = 0, min_j = 1;
    double sep_iu = 0.0, sep_ou = 0.0, sep_ei = 0.0;
    for (int i = 0; i < 5; ++i) {
        for (int j = i + 1; j < 5; ++j) {
            double sq = 0.0;
            for (int h = 0; h < 12; ++h) {
                const double d = rel_env[i][h] - rel_env[j][h];
                sq += d * d;
            }
            const double dist = std::sqrt(sq / 12.0);
            sum_sep += dist;
            ++pair_cnt;
            if (dist < min_sep) {
                min_sep = dist;
                min_i = i;
                min_j = j;
            }
            if (i == 2 && j == 4) sep_iu = dist;
            if (i == 3 && j == 4) sep_ou = dist;
            if (i == 1 && j == 2) sep_ei = dist;
        }
    }

    std::printf("  SUMMARY: RMS spread=%.2fx | clips=%zu | MeanPairSep=%.2f dB | MinPair(%s-%s)=%.2f dB | /i/-/u/=%.2f | /o/-/u/=%.2f | /e/-/i/=%.2f\n",
                max_rms / (min_rms + 1e-12), total_clips,
                sum_sep / pair_cnt, names[min_i], names[min_j], min_sep,
                sep_iu, sep_ou, sep_ei);
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2A DSP Root-Cause Fix & 2x2 A/B Verification ===\n");
    std::printf("sizeof(EdithEngine) = %zu bytes | sizeof(ExperimentalEngine) = %zu bytes\n\n",
                sizeof(EdithEngine), sizeof(ExperimentalEngine));

    test_oscillator_harmonics();

    // Verify exact bit-identity between src/ EdithEngine and ExperimentalEngine(Old, Old, 272)
    EdithEngine ref_engine;
    ref_engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    size_t ref_cursor = 0;
    {
        const PhonemeEvent ev_a[] = {{PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelA, 280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
        const PhonemeEvent ev_e[] = {{PhonemeId::VowelE,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
        const PhonemeEvent ev_i[] = {{PhonemeId::VowelI,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
        const PhonemeEvent ev_o[] = {{PhonemeId::VowelO,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
        const PhonemeEvent ev_u[] = {{PhonemeId::VowelU,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
        const PhonemeEvent* list[] = {ev_a, ev_e, ev_i, ev_o, ev_u};
        const size_t counts[] = {3, 2, 2, 2, 2};
        for (int k = 0; k < 5; ++k) {
            ref_engine.reset_state();
            ref_cursor += ref_engine.render_sequence(list[k], counts[k], g_ref_pcm + ref_cursor, MAX_PCM - ref_cursor, 26.0f);
        }
    }

    const ExperimentConfig cfgs[5] = {
        {OscVariant::OldPhase12A,  FormantVariant::OldPhase12A, 272.0f},
        {OscVariant::FixedFourier, FormantVariant::OldPhase12A, 272.0f},
        {OscVariant::OldPhase12A,  FormantVariant::FixedTuned,  272.0f},
        {OscVariant::FixedFourier, FormantVariant::FixedTuned,  272.0f},
        {OscVariant::FixedFourier, FormantVariant::FixedTuned,  254.0f}
    };
    const char* var_labels[5] = {
        "V1: OLD Osc + OLD Formants @ 272 Hz (Current Phase 1.2A)",
        "V2: FIXED Osc + OLD Formants @ 272 Hz",
        "V3: OLD Osc + FIXED Formants @ 272 Hz",
        "V4: FIXED Osc + FIXED Formants @ 272 Hz",
        "V5: FIXED Osc + FIXED Formants @ 254 Hz"
    };
    const char* var_files[5] = {
        "build_phase1_2a_fix/v1_old_osc_old_fmt_272.wav",
        "build_phase1_2a_fix/v2_new_osc_old_fmt_272.wav",
        "build_phase1_2a_fix/v3_old_osc_new_fmt_272.wav",
        "build_phase1_2a_fix/v4_new_osc_new_fmt_272.wav",
        "build_phase1_2a_fix/v5_new_osc_new_fmt_254.wav"
    };

    ExperimentalEngine exp_engine;
    size_t seg_start[5][5]{}, seg_end[5][5]{};
    size_t var_len[5]{};

    std::printf("\n=== STEP 3 & 4: 2x2 Matrix + F0 Alternative Acoustic Measurements ===");
    for (int v = 0; v < 5; ++v) {
        float max_raw = 0.0f;
        var_len[v] = render_isolated_vowels(exp_engine, cfgs[v], g_var_pcm[v], seg_start[v], seg_end[v], max_raw);
        if (v == 0) {
            size_t diff = 0;
            for (size_t i = 0; i < ref_cursor && i < var_len[0]; ++i) {
                if (g_ref_pcm[i] != g_var_pcm[0][i]) ++diff;
            }
            std::printf("\n[Parity Check] V1 vs src/ EdithEngine: %zu / %zu differing samples\n", diff, ref_cursor);
            if (diff != 0) {
                std::fprintf(stderr, "ERROR: V1 did not match unmodified src/ EdithEngine!\n");
                return 1;
            }
        }
        analyze_variant(var_labels[v], g_var_pcm[v], cfgs[v].f0_hz, max_raw);
        write_wav_file(var_files[v], g_var_pcm[v], var_len[v], SAMPLE_RATE);
    }

    // Interleaved A/B listening WAVs: [V1 /a/, V4 /a/, V1 /e/, V4 /e/, ...]
    auto write_ab = [&](const char* path, int va, int vb) {
        size_t ab_cur = 0;
        for (int k = 0; k < 5; ++k) {
            for (size_t i = seg_start[va][k]; i < seg_end[va][k] && ab_cur < MAX_PCM * 2; ++i) {
                g_mix_pcm[ab_cur++] = g_var_pcm[va][i];
            }
            for (size_t i = seg_start[vb][k]; i < seg_end[vb][k] && ab_cur < MAX_PCM * 2; ++i) {
                g_mix_pcm[ab_cur++] = g_var_pcm[vb][i];
            }
        }
        return write_wav_file(path, g_mix_pcm, ab_cur, SAMPLE_RATE);
    };
    write_ab("build_phase1_2a_fix/listen_ab_vowels_old_vs_272.wav", 0, 3);
    write_ab("build_phase1_2a_fix/listen_ab_vowels_272_vs_254.wav", 3, 4);

    // Connected /a-e-i-o-u/ sweep (V1 -> V4 -> V5)
    const PhonemeEvent seq_aeiou[] = {
        {PhonemeId::Silence, 120.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelA,  210.0f, 1.00f, 1.02f, 1.00f},
        {PhonemeId::VowelE,  200.0f, 1.02f, 1.05f, 1.00f},
        {PhonemeId::VowelI,  210.0f, 1.05f, 1.08f, 1.00f},
        {PhonemeId::VowelO,  210.0f, 1.04f, 1.00f, 1.00f},
        {PhonemeId::VowelU,  240.0f, 1.00f, 0.96f, 1.00f},
        {PhonemeId::Silence, 320.0f, 1.00f, 1.00f, 0.00f}
    };
    {
        size_t cur = 0;
        const int order[3] = {0, 3, 4};
        for (int idx : order) {
            exp_engine.set_config(cfgs[idx]);
            exp_engine.reset_state();
            cur += exp_engine.render_sequence(seq_aeiou, sizeof(seq_aeiou) / sizeof(seq_aeiou[0]),
                                              g_mix_pcm + cur, MAX_PCM * 2 - cur, 28.0f);
        }
        write_wav_file("build_phase1_2a_fix/listen_aeiuo_sweep_old_vs_new.wav", g_mix_pcm, cur, SAMPLE_RATE);
    }

    // Repeated vowel transitions: /a-i-a-i-a/, /o-u-o-u-o/, /i-e-a-o-u/
    const PhonemeEvent seq_trans[] = {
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
        {PhonemeId::Silence, 240.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelI,  150.0f, 1.02f, 1.04f, 1.00f},
        {PhonemeId::VowelE,  150.0f, 1.02f, 1.02f, 1.00f},
        {PhonemeId::VowelA,  150.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::VowelO,  150.0f, 1.00f, 0.98f, 1.00f},
        {PhonemeId::VowelU,  180.0f, 0.98f, 0.95f, 1.00f},
        {PhonemeId::Silence, 300.0f, 1.00f, 1.00f, 0.00f}
    };
    {
        size_t cur = 0;
        const int order[3] = {0, 3, 4};
        for (int idx : order) {
            exp_engine.set_config(cfgs[idx]);
            exp_engine.reset_state();
            cur += exp_engine.render_sequence(seq_trans, sizeof(seq_trans) / sizeof(seq_trans[0]),
                                              g_mix_pcm + cur, MAX_PCM * 2 - cur, 28.0f);
        }
        write_wav_file("build_phase1_2a_fix/listen_repeated_transitions.wav", g_mix_pcm, cur, SAMPLE_RATE);
    }

    // Emotion modes stability test on V4 (272 Hz)
    {
        const EmotionMode modes[5] = {
            EmotionMode::Normal, EmotionMode::Happy, EmotionMode::Sleepy, EmotionMode::Sad, EmotionMode::Excited
        };
        size_t cur = 0;
        std::printf("\n=== Emotion Preservation Check (V4: Fixed Osc + Fixed Formants @ 272 Hz) ===\n");
        for (EmotionMode m : modes) {
            exp_engine.set_config(cfgs[3]);
            EdithVoice base = EDITH_VOICE_V1;
            base.pitch = cfgs[3].f0_hz;
            exp_engine.set_voice(base, m);
            exp_engine.reset_state();
            const size_t start = cur;
            cur += exp_engine.render_sequence(seq_aeiou, sizeof(seq_aeiou) / sizeof(seq_aeiou[0]),
                                              g_mix_pcm + cur, MAX_PCM * 2 - cur, 28.0f);
            const PcmStats st = calc_stats(g_mix_pcm + start, cur - start);
            std::printf("  Mode %-8s | f0=%.1fHz | peak=%5d | rms=%.4f | clips=%zu\n",
                        emotion_mode_name(m), exp_engine.active_voice().pitch, st.peak, st.rms, st.clips);
        }
        write_wav_file("build_phase1_2a_fix/listen_emotions_v4_272.wav", g_mix_pcm, cur, SAMPLE_RATE);
    }

    // CPU Render Benchmark (V1 baseline vs V4 fixed)
    auto bench = [&](const ExperimentConfig& c) {
        exp_engine.set_config(c);
        exp_engine.reset_state();
        const auto t0 = std::chrono::steady_clock::now();
        size_t total_samp = 0;
        for (int iter = 0; iter < 50; ++iter) {
            exp_engine.reset_state();
            total_samp += exp_engine.render_sequence(seq_aeiou, sizeof(seq_aeiou) / sizeof(seq_aeiou[0]),
                                                     g_mix_pcm, MAX_PCM, 28.0f);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        const double audio_sec = static_cast<double>(total_samp) / static_cast<double>(SAMPLE_RATE);
        return us / (audio_sec * 1000.0); // ms CPU per 1s audio
    };
    const double cpu_v1 = bench(cfgs[0]);
    const double cpu_v4 = bench(cfgs[3]);
    std::printf("\n=== CPU Benchmark (Host x86_64) ===\n");
    std::printf("  V1 (Old): %.3f ms / 1.0s audio (%.1fx realtime)\n", cpu_v1, 1000.0 / cpu_v1);
    std::printf("  V4 (Fix): %.3f ms / 1.0s audio (%.1fx realtime)\n", cpu_v4, 1000.0 / cpu_v4);

    std::printf("\nAll listening & diagnostic WAVs written inside build_phase1_2a_fix/.\n");
    return 0;
}
