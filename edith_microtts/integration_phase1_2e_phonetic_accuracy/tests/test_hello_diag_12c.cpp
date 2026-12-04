#include "edith_engine.hpp"
#include "edith_phonemes.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include "wav_writer.hpp"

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

float peak_hz(const int16_t* x, size_t n, float lo, float hi, float step) {
    double best = -1.0;
    float best_f = lo;
    for (float f = lo; f <= hi + 0.01f; f += step) {
        const double m = dft_mag(x, n, f);
        if (m > best) {
            best = m;
            best_f = f;
        }
    }
    return best_f;
}

double rms_of(const int16_t* x, size_t n) {
    double sq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double v = static_cast<double>(x[i]) / 32768.0;
        sq += v * v;
    }
    return std::sqrt(sq / static_cast<double>(n));
}

double zcr_hz_of(const int16_t* x, size_t n) {
    size_t zc = 0;
    for (size_t i = 1; i < n; ++i) {
        if ((x[i - 1] >= 0 && x[i] < 0) || (x[i - 1] < 0 && x[i] >= 0)) ++zc;
    }
    return 0.5 * static_cast<double>(zc) * static_cast<double>(SAMPLE_RATE) / static_cast<double>(n);
}

void write_seq(const char* path, const PhonemeEvent* seq, size_t count, float trans_ms = 24.0f) {
    EdithEngine eng;
    eng.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    const size_t n = eng.render_sequence(seq, count, g_pcm, MAX_PCM, trans_ms);
    write_wav_file(path, g_pcm, n, SAMPLE_RATE);
    std::printf("  Wrote %-44s (%zu smp, %.1fms)\n",
                path, n, 1000.0 * static_cast<double>(n) / SAMPLE_RATE);
}

} // namespace

int main() {
    std::printf("=== Step 2: Phase 1.2C Hello (/h/ -> /@/ -> /l/ -> /oU/) Diagnostic ===\n");

    // 1. Each phoneme independently (both at clear 180ms ref duration and combined sheet)
    const PhonemeEvent p_h[]   = {{PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::ConsH,       160.0f, 0.96f, 0.96f, 0.85f}, {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent p_sch[] = {{PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelSchwa,  180.0f, 0.98f, 0.99f, 0.90f}, {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent p_l[]   = {{PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::ConsL,       180.0f, 1.00f, 1.02f, 0.95f}, {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent p_ou[]  = {{PhonemeId::Silence, 60.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::DiphthongOU, 265.0f, 1.06f, 0.96f, 1.10f}, {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}};

    write_seq("build/diag_12c_hello_1_h.wav",   p_h,   3);
    write_seq("build/diag_12c_hello_2_schwa.wav", p_sch, 3);
    write_seq("build/diag_12c_hello_3_l.wav",   p_l,   3);
    write_seq("build/diag_12c_hello_4_oU.wav",  p_ou,  3);

    // 2. Each adjacent phoneme pair (using exact 1.2C hello durations & pitch contour)
    const PhonemeEvent pair_h_sch[] = {
        {PhonemeId::Silence,    80.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,      48.0f, 0.95f, 0.96f, 0.68f},
        {PhonemeId::VowelSchwa, 60.0f, 0.96f, 0.99f, 0.74f},
        {PhonemeId::Silence,   120.0f, 1.00f, 1.00f, 0.00f}
    };
    const PhonemeEvent pair_sch_l[] = {
        {PhonemeId::Silence,    80.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::VowelSchwa, 60.0f, 0.96f, 0.99f, 0.74f},
        {PhonemeId::ConsL,      65.0f, 0.99f, 1.07f, 0.88f},
        {PhonemeId::Silence,   120.0f, 1.00f, 1.00f, 0.00f}
    };
    const PhonemeEvent pair_l_ou[] = {
        {PhonemeId::Silence,     80.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsL,       65.0f, 0.99f, 1.07f, 0.88f},
        {PhonemeId::DiphthongOU,265.0f, 1.07f, 0.96f, 1.12f},
        {PhonemeId::Silence,    120.0f, 1.00f, 1.00f, 0.00f}
    };

    write_seq("build/diag_12c_pair_1_h_schwa.wav", pair_h_sch, 4);
    write_seq("build/diag_12c_pair_2_schwa_l.wav", pair_sch_l, 4);
    write_seq("build/diag_12c_pair_3_l_oU.wav",    pair_l_ou,  4);

    // 3. Complete 1.2C Hello word + 15ms frame trajectory
    const PhonemeEvent hello_12c[] = {
        {PhonemeId::Silence,     100.0f, 1.00f, 1.00f, 0.00f},
        {PhonemeId::ConsH,        48.0f, 0.95f, 0.96f, 0.68f},
        {PhonemeId::VowelSchwa,   60.0f, 0.96f, 0.99f, 0.74f},
        {PhonemeId::ConsL,        65.0f, 0.99f, 1.07f, 0.88f},
        {PhonemeId::DiphthongOU, 265.0f, 1.07f, 0.96f, 1.12f},
        {PhonemeId::Silence,     180.0f, 1.00f, 1.00f, 0.00f}
    };
    EdithEngine eng;
    eng.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    const size_t n = eng.render_sequence(hello_12c, 6, g_pcm, MAX_PCM, 24.0f);
    write_wav_file("build/diag_12c_hello_full.wav", g_pcm, n, SAMPLE_RATE);

    std::printf("\n15ms Trajectory across Phase 1.2C Hello (active speech starts @ 100ms):\n");
    std::printf("  t(ms) | Phoneme |   RMS  | ZCR(Hz) |  F1(Hz) |  F2(Hz)\n");
    const size_t hop = static_cast<size_t>(0.015f * SAMPLE_RATE);
    const size_t win = static_cast<size_t>(0.024f * SAMPLE_RATE);
    for (size_t pos = static_cast<size_t>(0.090f * SAMPLE_RATE);
         pos + win <= static_cast<size_t>(0.560f * SAMPLE_RATE);
         pos += hop) {
        const float ms = 1000.0f * static_cast<float>(pos) / static_cast<float>(SAMPLE_RATE);
        const char* seg = "SIL";
        if (ms >= 100.0f && ms < 148.0f) seg = "/h/";
        else if (ms < 208.0f) seg = "/@/";
        else if (ms < 273.0f) seg = "/l/";
        else if (ms < 538.0f) seg = "/oU/";
        const double r = rms_of(g_pcm + pos, win);
        const double z = zcr_hz_of(g_pcm + pos, win);
        const float f1 = peak_hz(g_pcm + pos, win, 180.0f, 950.0f, 20.0f);
        const float f2 = peak_hz(g_pcm + pos, win, 700.0f, 2600.0f, 25.0f);
        std::printf("  %5.1f | %-7s | %.4f | %7.0f | %7.0f | %7.0f\n", ms, seg, r, z, f1, f2);
    }
    return 0;
}
