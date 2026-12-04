#include "edith_dsp.hpp"
#include "edith_engine.hpp"
#include "edith_phonemes.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include "wav_writer.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace edith;

namespace {

constexpr float PI_F = 3.14159265358979323846f;
constexpr float TWO_PI_F = 6.28318530717958647692f;
constexpr size_t MAX_PCM = SAMPLE_RATE * 10;

int16_t g_old_wav[MAX_PCM];
int16_t g_new_wav[MAX_PCM];
int16_t g_ab_wav[MAX_PCM * 2];
int16_t g_probe_wav[SAMPLE_RATE * 4];

// Minimal WAV reader for exact comparison against build_phase1_2_diagnostic/diag_01_vowels.wav
size_t read_wav_mono16(const char* path, int16_t* out, size_t max_samples, uint32_t& out_sr) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return 0;

    uint8_t hdr[44];
    if (std::fread(hdr, 1, 44, f) != 44) {
        std::fclose(f);
        return 0;
    }
    if (std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "WAVE", 4) != 0) {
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

double dft_mag_at(const float* x, size_t n, float freq_hz) {
    double re = 0.0;
    double im = 0.0;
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
    double re = 0.0;
    double im = 0.0;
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

void print_check_1_and_3_linked_targets() {
    std::printf("=== CHECK 1 & 3: Verify Linked PHONEME_TABLE Targets ===\n");
    const PhonemeId vowels[] = {
        PhonemeId::VowelA, PhonemeId::VowelE, PhonemeId::VowelI,
        PhonemeId::VowelO, PhonemeId::VowelU
    };
    for (PhonemeId id : vowels) {
        const PhonemeTarget& t = get_phoneme_target(id);
        std::printf("  %-4s raw F={%.0f, %.0f, %.0f, %.0f} scaled(1.22x)={%.0f, %.0f, %.0f, %.0f} BW={%.0f, %.0f, %.0f, %.0f} amp={%.2f, %.2f, %.2f, %.2f} gain=%.2f\n",
                    phoneme_name(id),
                    t.f_hz[0], t.f_hz[1], t.f_hz[2], t.f_hz[3],
                    t.f_hz[0] * EDITH_VOICE_V1.formant_scale,
                    t.f_hz[1] * EDITH_VOICE_V1.formant_scale,
                    t.f_hz[2] * EDITH_VOICE_V1.formant_scale,
                    t.f_hz[3] * EDITH_VOICE_V1.formant_scale,
                    t.bw_hz[0], t.bw_hz[1], t.bw_hz[2], t.bw_hz[3],
                    t.f_amp[0], t.f_amp[1], t.f_amp[2], t.f_amp[3],
                    t.gain);
    }
}

void print_check_2_4_5_osc_and_filter_probe() {
    std::printf("\n=== CHECK 2, 4, 5, 8, 9: Glottal Source & Formant Filter Isolation ===\n");

    // 1) Measure raw GlottalOscillator harmonic spectrum vs radiated glottal spectrum
    constexpr size_t N = 2048;
    float raw_osc[N];
    float rad_osc[N];
    GlottalOscillator osc;
    osc.reset();
    float prev = 0.0f;
    // Warm up 512 samples
    for (int i = 0; i < 512; ++i) {
        prev = osc.process(272.0f, EDITH_VOICE_V1.brightness, 0.0f, 0.0f);
    }
    for (size_t i = 0; i < N; ++i) {
        const float g = osc.process(272.0f, EDITH_VOICE_V1.brightness, 0.0f, 0.0f);
        raw_osc[i] = g;
        rad_osc[i] = g - 0.72f * prev;
        prev = g;
    }

    std::printf("  [GlottalOscillator @ 272.0 Hz (vibrato=0) Harmonic Levels]\n");
    for (int k = 1; k <= 12; ++k) {
        const float fk = 272.0f * static_cast<float>(k);
        const double m_raw = dft_mag_at(raw_osc, N, fk);
        const double m_rad = dft_mag_at(rad_osc, N, fk);
        std::printf("    H%2d (%4.0f Hz): raw_osc = %+6.1f dB | rad_preemph = %+6.1f dB\n",
                    k, fk,
                    20.0 * std::log10(m_raw + 1e-9),
                    20.0 * std::log10(m_rad + 1e-9));
    }

    // 2) Probe FormantFilter bank using white noise (isolating true filter peaks from f0 harmonics)
    const PhonemeId vowels[] = {
        PhonemeId::VowelA, PhonemeId::VowelE, PhonemeId::VowelI,
        PhonemeId::VowelO, PhonemeId::VowelU
    };

    std::printf("\n  [White-Noise Formant Bank Transfer Check (+F1+F2+F3+F4 vs +F1-F2+F3-F4)]\n");
    size_t probe_cursor = 0;
    for (PhonemeId id : vowels) {
        const PhonemeTarget& raw = get_phoneme_target(id);
        FormantFilter f_plus[NUM_FORMANTS];
        FormantFilter f_alt[NUM_FORMANTS];
        for (size_t i = 0; i < NUM_FORMANTS; ++i) {
            const float fc = raw.f_hz[i] * EDITH_VOICE_V1.formant_scale;
            f_plus[i].reset();
            f_plus[i].set_params(fc, raw.bw_hz[i], static_cast<float>(SAMPLE_RATE));
            f_alt[i].reset();
            f_alt[i].set_params(fc, raw.bw_hz[i], static_cast<float>(SAMPLE_RATE));
        }

        NoiseGenerator ng;
        ng.reset(0x12345678u);
        float out_plus[N];
        float out_alt[N];
        double ch_sq[NUM_FORMANTS]{};
        for (size_t i = 0; i < N; ++i) {
            const float x = ng.next_white();
            float yp = 0.0f;
            float ya = 0.0f;
            for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                const float yk_p = raw.f_amp[k] * f_plus[k].process(x);
                const float yk_a = raw.f_amp[k] * f_alt[k].process(x);
                yp += yk_p;
                const float sgn = (k & 1u) ? -1.0f : 1.0f;
                ya += sgn * yk_a;
                ch_sq[k] += static_cast<double>(yk_a) * static_cast<double>(yk_a);
            }
            out_plus[i] = yp;
            out_alt[i] = ya;
            if (probe_cursor < SAMPLE_RATE * 4) {
                const float v = std::tanh(ya * 1.5f);
                g_probe_wav[probe_cursor++] = static_cast<int16_t>(v * 20000.0f);
            }
        }

        const float fc1 = raw.f_hz[0] * EDITH_VOICE_V1.formant_scale;
        const float fc2 = raw.f_hz[1] * EDITH_VOICE_V1.formant_scale;
        const float fc3 = raw.f_hz[2] * EDITH_VOICE_V1.formant_scale;
        const float f_mid = 0.5f * (fc1 + fc2);
        const double p_f1 = 20.0 * std::log10(dft_mag_at(out_plus, N, fc1) + 1e-9);
        const double p_mid = 20.0 * std::log10(dft_mag_at(out_plus, N, f_mid) + 1e-9);
        const double p_f2 = 20.0 * std::log10(dft_mag_at(out_plus, N, fc2) + 1e-9);

        const double a_f1 = 20.0 * std::log10(dft_mag_at(out_alt, N, fc1) + 1e-9);
        const double a_mid = 20.0 * std::log10(dft_mag_at(out_alt, N, f_mid) + 1e-9);
        const double a_f2 = 20.0 * std::log10(dft_mag_at(out_alt, N, fc2) + 1e-9);
        const double a_f3 = 20.0 * std::log10(dft_mag_at(out_alt, N, fc3) + 1e-9);

        std::printf("    %-4s | F1=%.0f F2=%.0f F3=%.0f | SameSign(F1/mid/F2)=%+.1f/%+.1f/%+.1f | AltSign(F1/mid/F2/F3)=%+.1f/%+.1f/%+.1f/%+.1f dB | chRMS={%.3f,%.3f,%.3f,%.3f}\n",
                    phoneme_name(id), fc1, fc2, fc3,
                    p_f1, p_mid, p_f2,
                    a_f1, a_mid, a_f2, a_f3,
                    std::sqrt(ch_sq[0] / N), std::sqrt(ch_sq[1] / N),
                    std::sqrt(ch_sq[2] / N), std::sqrt(ch_sq[3] / N));
    }

    write_wav_file("build_phase1_2a_verification/formant_noise_probe.wav", g_probe_wav, probe_cursor, SAMPLE_RATE);
}

bool compare_old_vs_new_and_build_ab() {
    std::printf("\n=== CHECK 6, 7, 8, 10: Identical-Condition A/B Comparison ===\n");

    uint32_t old_sr = 0;
    const size_t n_old = read_wav_mono16("build_phase1_2_diagnostic/diag_01_vowels.wav", g_old_wav, MAX_PCM, old_sr);
    if (n_old == 0 || old_sr != SAMPLE_RATE) {
        std::fprintf(stderr, "ERROR: Failed to read build_phase1_2_diagnostic/diag_01_vowels.wav\n");
        return false;
    }

    // Also read build_phase1_2a/vowels_1_2a.wav into g_ab_wav temporarily to check linkage identity
    uint32_t p12a_sr = 0;
    const size_t n_p12a = read_wav_mono16("build_phase1_2a/vowels_1_2a.wav", g_ab_wav, MAX_PCM, p12a_sr);

    // Render identical sequence with current Phase 1.2A EdithEngine
    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    size_t cursor = 0;
    size_t seg_start[5]{}, seg_end[5]{};
    const PhonemeEvent ev_a[] = {{PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelA, 280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_e[] = {{PhonemeId::VowelE,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_i[] = {{PhonemeId::VowelI,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_o[] = {{PhonemeId::VowelO,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_u[] = {{PhonemeId::VowelU,  280.0f, 1.0f, 1.0f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};

    const PhonemeEvent* list[] = {ev_a, ev_e, ev_i, ev_o, ev_u};
    const size_t counts[] = {3, 2, 2, 2, 2};
    const char* names[] = {"/a/", "/e/", "/i/", "/o/", "/u/"};

    for (int k = 0; k < 5; ++k) {
        engine.reset_state();
        seg_start[k] = cursor;
        cursor += engine.render_sequence(list[k], counts[k], g_new_wav + cursor, MAX_PCM - cursor, 26.0f);
        seg_end[k] = cursor;
    }

    std::printf("  Old WAV samples: %zu | New WAV samples: %zu | build_phase1_2a WAV samples: %zu\n",
                n_old, cursor, n_p12a);
    if (n_old != cursor) {
        std::fprintf(stderr, "WARNING: Sample count mismatch!\n");
    }

    size_t diff_old_new = 0;
    const size_t min_len = (n_old < cursor) ? n_old : cursor;
    for (size_t i = 0; i < min_len; ++i) {
        if (g_old_wav[i] != g_new_wav[i]) ++diff_old_new;
    }
    size_t diff_p12a_new = 0;
    if (n_p12a == cursor && p12a_sr == SAMPLE_RATE) {
        for (size_t i = 0; i < cursor; ++i) {
            if (g_ab_wav[i] != g_new_wav[i]) ++diff_p12a_new;
        }
    } else {
        diff_p12a_new = cursor;
    }
    std::printf("  Differing samples (OLD vs NEW): %zu / %zu\n", diff_old_new, min_len);
    std::printf("  Differing samples (build_phase1_2a vs live NEW): %zu / %zu\n\n", diff_p12a_new, cursor);

    // Measure vibrato-aware true harmonic peaks H1..H10 in steady middle of each vowel
    const size_t mid_samples[5] = {
        static_cast<size_t>(0.260f * SAMPLE_RATE),
        static_cast<size_t>(0.760f * SAMPLE_RATE),
        static_cast<size_t>(1.260f * SAMPLE_RATE),
        static_cast<size_t>(1.760f * SAMPLE_RATE),
        static_cast<size_t>(2.260f * SAMPLE_RATE)
    };

    std::printf("  [Vibrato-Aware True Harmonic Profiles H1..H10 (dBFS) in OLD vs NEW]\n");
    for (int k = 0; k < 5; ++k) {
        const size_t c = mid_samples[k];
        const size_t win_n = 2048;
        const int16_t* o_ptr = g_old_wav + (c - win_n / 2);
        const int16_t* n_ptr = g_new_wav + (c - win_n / 2);

        float o_f0 = 272.0f, n_f0 = 272.0f;
        peak_dft_i16(o_ptr, win_n, 272.0f, 15.0f, 1.0f, o_f0);
        peak_dft_i16(n_ptr, win_n, 272.0f, 15.0f, 1.0f, n_f0);

        std::printf("  %s (OLD f0~%.0f Hz vs NEW f0~%.0f Hz):\n", names[k], o_f0, n_f0);
        std::printf("    H#  | OLD (dB) | NEW (dB) | Delta\n");
        for (int h = 1; h <= 10; ++h) {
            float dummy = 0.0f;
            const double mo = 20.0 * std::log10(peak_dft_i16(o_ptr, win_n, o_f0 * static_cast<float>(h), 12.0f * static_cast<float>(h) / 5.0f + 4.0f, 2.0f, dummy) + 1e-9);
            const double mn = 20.0 * std::log10(peak_dft_i16(n_ptr, win_n, n_f0 * static_cast<float>(h), 12.0f * static_cast<float>(h) / 5.0f + 4.0f, 2.0f, dummy) + 1e-9);
            std::printf("    H%-2d | %+7.1f  | %+7.1f  | %+6.1f dB\n", h, mo, mn, mn - mo);
        }
    }

    // Build interleaved A/B WAV: [OLD /a/, NEW /a/, OLD /e/, NEW /e/, ...]
    size_t ab_cursor = 0;
    for (int k = 0; k < 5; ++k) {
        const size_t len = seg_end[k] - seg_start[k];
        for (size_t i = 0; i < len && ab_cursor < MAX_PCM * 2; ++i) {
            g_ab_wav[ab_cursor++] = g_old_wav[seg_start[k] + i];
        }
        for (size_t i = 0; i < len && ab_cursor < MAX_PCM * 2; ++i) {
            g_ab_wav[ab_cursor++] = g_new_wav[seg_start[k] + i];
        }
    }

    bool ok = true;
    ok = write_wav_file("build_phase1_2a_verification/verify_1_2a_vowels.wav", g_new_wav, cursor, SAMPLE_RATE) && ok;
    ok = write_wav_file("build_phase1_2a_verification/ab_old_vs_new_vowels.wav", g_ab_wav, ab_cursor, SAMPLE_RATE) && ok;
    return ok;
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2A Root-Cause Verification ===\n");
    print_check_1_and_3_linked_targets();
    print_check_2_4_5_osc_and_filter_probe();
    if (!compare_old_vs_new_and_build_ab()) {
        return 1;
    }
    std::printf("\nVerification WAVs written to build_phase1_2a_verification/.\n");
    return 0;
}
