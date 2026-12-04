#include "edith_engine.hpp"
#include "edith_phonemes.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include "wav_writer.hpp"

#include <cmath>
#include <cstdio>

using namespace edith;

namespace {

constexpr size_t MAX_DIAG_SAMPLES = SAMPLE_RATE * 12;
int16_t g_diag_pcm[MAX_DIAG_SAMPLES];

struct SegmentSpan {
    const char* label;
    const char* phonetic_seq;
    const char* accuracy_note;
    size_t start_sample;
    size_t end_sample;
};

struct WavSummary {
    int16_t peak;
    double rms;
    size_t clips;
    double duration_sec;
};

WavSummary summarize_pcm(const int16_t* pcm, size_t count) {
    WavSummary s{0, 0.0, 0, 0.0};
    if (count == 0) return s;

    double sq = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const int32_t v = pcm[i];
        const int32_t av = (v < 0) ? -v : v;
        if (av > s.peak) s.peak = static_cast<int16_t>(av);
        if (av >= 32760) ++s.clips;
        const double nf = static_cast<double>(v) / 32768.0;
        sq += nf * nf;
    }
    s.rms = std::sqrt(sq / static_cast<double>(count));
    s.duration_sec = static_cast<double>(count) / static_cast<double>(SAMPLE_RATE);
    return s;
}

void print_segment_stats(const char* label,
                         const char* seq_str,
                         const char* note,
                         const int16_t* pcm,
                         size_t start,
                         size_t end) {
    if (end <= start) return;
    const WavSummary st = summarize_pcm(pcm + start, end - start);
    const double t0 = static_cast<double>(start) / static_cast<double>(SAMPLE_RATE);
    const double t1 = static_cast<double>(end) / static_cast<double>(SAMPLE_RATE);
    std::printf("  %-18s | %-22s | [%.2fs..%.2fs] | peak=%5d rms=%.4f clips=%zu | %s\n",
                label, seq_str, t0, t1, st.peak, st.rms, st.clips, note);
}

bool append_item(EdithEngine& engine,
                 const PhonemeEvent* evs,
                 size_t count,
                 int16_t* dst,
                 size_t max_total,
                 size_t& cursor,
                 float transition_ms,
                 SegmentSpan& out_span,
                 const char* label,
                 const char* phonetic_seq,
                 const char* note) {
    engine.reset_state();
    const size_t start = cursor;
    const size_t wrote = engine.render_sequence(
        evs, count, dst + cursor, max_total - cursor, transition_ms);
    if (wrote == 0) return false;
    cursor += wrote;
    out_span = SegmentSpan{label, phonetic_seq, note, start, cursor};
    return true;
}

bool run_group_1_vowels(EdithEngine& engine) {
    std::printf("\n[Group 1] diag_01_vowels.wav — Individual Vowel Comparisons (/a/, /e/, /i/, /o/, /u/)\n");
    size_t cursor = 0;
    SegmentSpan spans[5]{};

    const PhonemeEvent ev_a[] = {{PhonemeId::Silence, 120.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::VowelA, 280.0f, 1.00f, 1.00f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_e[] = {{PhonemeId::VowelE,  280.0f, 1.00f, 1.00f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_i[] = {{PhonemeId::VowelI,  280.0f, 1.00f, 1.00f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_o[] = {{PhonemeId::VowelO,  280.0f, 1.00f, 1.00f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent ev_u[] = {{PhonemeId::VowelU,  280.0f, 1.00f, 1.00f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};

    if (!append_item(engine, ev_a, 3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[0], "Vowel /a/", "SIL + /a/ + SIL", "Steady open vowel")) return false;
    if (!append_item(engine, ev_e, 2, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[1], "Vowel /e/", "/e/ + SIL", "Mid-front vowel")) return false;
    if (!append_item(engine, ev_i, 2, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[2], "Vowel /i/", "/i/ + SIL", "High-front vowel")) return false;
    if (!append_item(engine, ev_o, 2, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[3], "Vowel /o/", "/o/ + SIL", "Mid-back rounded vowel")) return false;
    if (!append_item(engine, ev_u, 2, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[4], "Vowel /u/", "/u/ + SIL", "High-back rounded vowel")) return false;

    for (const auto& sp : spans) {
        print_segment_stats(sp.label, sp.phonetic_seq, sp.accuracy_note, g_diag_pcm, sp.start_sample, sp.end_sample);
    }

    const WavSummary tot = summarize_pcm(g_diag_pcm, cursor);
    std::printf("  TOTAL: %zu samples (%.2fs), peak=%d, rms=%.4f, clips=%zu\n", cursor, tot.duration_sec, tot.peak, tot.rms, tot.clips);
    return write_wav_file("build_phase1_2_diagnostic/diag_01_vowels.wav", g_diag_pcm, cursor, SAMPLE_RATE);
}

bool run_group_2_cv_pairs(EdithEngine& engine) {
    std::printf("\n[Group 2] diag_02_cv_pairs.wav — Consonant-Vowel (CV) Combinations\n");
    size_t cursor = 0;
    SegmentSpan spans[8]{};

    const PhonemeEvent cv_ma[]  = {{PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f}, {PhonemeId::ConsM, 100.0f, 0.98f, 1.00f, 0.95f}, {PhonemeId::VowelA, 220.0f, 1.00f, 1.02f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent cv_na[]  = {{PhonemeId::ConsN,  100.0f, 0.98f, 1.00f, 0.95f}, {PhonemeId::VowelA, 220.0f, 1.00f, 1.02f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent cv_la[]  = {{PhonemeId::ConsL,  100.0f, 0.98f, 1.00f, 0.95f}, {PhonemeId::VowelA, 220.0f, 1.00f, 1.02f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent cv_li[]  = {{PhonemeId::ConsL,  100.0f, 0.98f, 1.00f, 0.95f}, {PhonemeId::VowelI, 220.0f, 1.00f, 1.02f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent cv_sa[]  = {{PhonemeId::ConsS,  120.0f, 1.00f, 1.00f, 1.00f}, {PhonemeId::VowelA, 220.0f, 1.00f, 1.02f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent cv_sha[] = {{PhonemeId::ConsSh, 120.0f, 1.00f, 1.00f, 1.00f}, {PhonemeId::VowelA, 220.0f, 1.00f, 1.02f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent cv_za[]  = {{PhonemeId::ConsZ,  120.0f, 0.98f, 1.00f, 1.00f}, {PhonemeId::VowelA, 220.0f, 1.00f, 1.02f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};
    const PhonemeEvent cv_ha[]  = {{PhonemeId::ConsH,  100.0f, 1.00f, 1.00f, 1.00f}, {PhonemeId::VowelA, 220.0f, 1.00f, 1.02f, 1.0f}, {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}};

    if (!append_item(engine, cv_ma,  4, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[0], "CV /m a/",  "/m/ + /a/",  "Bilabial nasal + vowel")) return false;
    if (!append_item(engine, cv_na,  3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[1], "CV /n a/",  "/n/ + /a/",  "Alveolar nasal + vowel")) return false;
    if (!append_item(engine, cv_la,  3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[2], "CV /l a/",  "/l/ + /a/",  "Liquid + open vowel")) return false;
    if (!append_item(engine, cv_li,  3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[3], "CV /l i/",  "/l/ + /i/",  "Liquid + high front vowel")) return false;
    if (!append_item(engine, cv_sa,  3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[4], "CV /s a/",  "/s/ + /a/",  "Unvoiced sibilant + vowel")) return false;
    if (!append_item(engine, cv_sha, 3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[5], "CV /sh a/", "/sh/ + /a/", "Unvoiced postalveolar + vowel")) return false;
    if (!append_item(engine, cv_za,  3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[6], "CV /z a/",  "/z/ + /a/",  "Voiced sibilant + vowel")) return false;
    if (!append_item(engine, cv_ha,  3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[7], "CV /h a/",  "/h/ + /a/",  "Unvoiced aspirate + vowel")) return false;

    for (const auto& sp : spans) {
        print_segment_stats(sp.label, sp.phonetic_seq, sp.accuracy_note, g_diag_pcm, sp.start_sample, sp.end_sample);
    }

    const WavSummary tot = summarize_pcm(g_diag_pcm, cursor);
    std::printf("  TOTAL: %zu samples (%.2fs), peak=%d, rms=%.4f, clips=%zu\n", cursor, tot.duration_sec, tot.peak, tot.rms, tot.clips);
    return write_wav_file("build_phase1_2_diagnostic/diag_02_cv_pairs.wav", g_diag_pcm, cursor, SAMPLE_RATE);
}

bool run_group_3_repeated_syllables(EdithEngine& engine) {
    std::printf("\n[Group 3] diag_03_repeated_syllables.wav — Repeated Syllables (Coarticulation & Segmentation)\n");
    size_t cursor = 0;
    SegmentSpan spans[5]{};

    const PhonemeEvent rep_mama[] = {
        {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::ConsM, 90.0f, 0.98f, 1.00f, 0.95f}, {PhonemeId::VowelA, 170.0f, 1.00f, 1.05f, 1.05f},
        {PhonemeId::ConsM, 90.0f, 1.00f, 0.98f, 0.90f}, {PhonemeId::VowelA, 190.0f, 0.98f, 0.95f, 0.95f},
        {PhonemeId::Silence, 240.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent rep_nana[] = {
        {PhonemeId::ConsN, 90.0f, 0.98f, 1.00f, 0.95f}, {PhonemeId::VowelA, 170.0f, 1.00f, 1.05f, 1.05f},
        {PhonemeId::ConsN, 90.0f, 1.00f, 0.98f, 0.90f}, {PhonemeId::VowelA, 190.0f, 0.98f, 0.95f, 0.95f},
        {PhonemeId::Silence, 240.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent rep_lalala[] = {
        {PhonemeId::ConsL, 85.0f, 0.98f, 1.00f, 0.95f}, {PhonemeId::VowelA, 150.0f, 1.00f, 1.04f, 1.00f},
        {PhonemeId::ConsL, 85.0f, 1.04f, 1.02f, 0.95f}, {PhonemeId::VowelA, 150.0f, 1.02f, 1.06f, 1.05f},
        {PhonemeId::ConsL, 85.0f, 1.06f, 1.00f, 0.95f}, {PhonemeId::VowelA, 180.0f, 1.00f, 0.96f, 0.95f},
        {PhonemeId::Silence, 240.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent rep_sisi[] = {
        {PhonemeId::ConsS, 110.0f, 1.00f, 1.00f, 1.00f}, {PhonemeId::VowelI, 160.0f, 1.02f, 1.06f, 1.05f},
        {PhonemeId::ConsS, 110.0f, 1.00f, 1.00f, 0.95f}, {PhonemeId::VowelI, 180.0f, 1.00f, 0.96f, 0.95f},
        {PhonemeId::Silence, 240.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent rep_hoho[] = {
        {PhonemeId::ConsH, 90.0f, 1.00f, 1.00f, 1.00f}, {PhonemeId::VowelO, 170.0f, 1.00f, 1.05f, 1.05f},
        {PhonemeId::ConsH, 90.0f, 1.00f, 1.00f, 0.95f}, {PhonemeId::VowelO, 190.0f, 1.02f, 0.96f, 0.95f},
        {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}
    };

    if (!append_item(engine, rep_mama,   6, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[0], "ma-ma",    "/m/+/a/+/m/+/a/",         "Exact CV repetition")) return false;
    if (!append_item(engine, rep_nana,   5, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[1], "na-na",    "/n/+/a/+/n/+/a/",         "Exact CV repetition")) return false;
    if (!append_item(engine, rep_lalala, 7, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[2], "la-la-la", "/l/+/a/+/l/+/a/+/l/+/a/", "3-syllable liquid chain")) return false;
    if (!append_item(engine, rep_sisi,   5, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[3], "si-si",    "/s/+/i/+/s/+/i/",         "Unvoiced/voiced alternation")) return false;
    if (!append_item(engine, rep_hoho,   5, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[4], "ho-ho",    "/h/+/o/+/h/+/o/",         "Aspirate/vowel alternation")) return false;

    for (const auto& sp : spans) {
        print_segment_stats(sp.label, sp.phonetic_seq, sp.accuracy_note, g_diag_pcm, sp.start_sample, sp.end_sample);
    }

    const WavSummary tot = summarize_pcm(g_diag_pcm, cursor);
    std::printf("  TOTAL: %zu samples (%.2fs), peak=%d, rms=%.4f, clips=%zu\n", cursor, tot.duration_sec, tot.peak, tot.rms, tot.clips);
    return write_wav_file("build_phase1_2_diagnostic/diag_03_repeated_syllables.wav", g_diag_pcm, cursor, SAMPLE_RATE);
}

bool run_group_4_word_like(EdithEngine& engine) {
    std::printf("\n[Group 4] diag_04_word_like.wav — Simple English Word-Like Sequences (Existing Inventory Only)\n");
    size_t cursor = 0;
    SegmentSpan spans[9]{};

    const PhonemeEvent w_see[] = {
        {PhonemeId::Silence, 100.0f, 1.0f, 1.0f, 0.0f},
        {PhonemeId::ConsS, 125.0f, 1.00f, 1.00f, 1.00f}, {PhonemeId::VowelI, 240.0f, 1.02f, 1.06f, 1.05f},
        {PhonemeId::Silence, 260.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent w_she[] = {
        {PhonemeId::ConsSh, 130.0f, 1.00f, 1.00f, 1.00f}, {PhonemeId::VowelI, 240.0f, 1.02f, 1.06f, 1.05f},
        {PhonemeId::Silence, 260.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent w_me[] = {
        {PhonemeId::ConsM, 100.0f, 0.98f, 1.02f, 0.95f}, {PhonemeId::VowelI, 240.0f, 1.02f, 1.04f, 1.05f},
        {PhonemeId::Silence, 260.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent w_zoo[] = {
        {PhonemeId::ConsZ, 130.0f, 0.98f, 1.00f, 1.00f}, {PhonemeId::VowelU, 250.0f, 1.00f, 0.96f, 1.05f},
        {PhonemeId::Silence, 260.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent w_no[] = {
        {PhonemeId::ConsN, 100.0f, 0.98f, 1.02f, 0.95f}, {PhonemeId::VowelO, 250.0f, 1.04f, 0.96f, 1.05f},
        {PhonemeId::Silence, 260.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent w_moon[] = {
        {PhonemeId::ConsM, 100.0f, 0.98f, 1.00f, 0.95f}, {PhonemeId::VowelU, 210.0f, 1.02f, 1.00f, 1.05f}, {PhonemeId::ConsN, 120.0f, 0.98f, 0.94f, 0.90f},
        {PhonemeId::Silence, 260.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent w_home[] = {
        {PhonemeId::ConsH, 90.0f, 1.00f, 1.00f, 1.00f}, {PhonemeId::VowelO, 210.0f, 1.04f, 0.98f, 1.05f}, {PhonemeId::ConsM, 120.0f, 0.98f, 0.94f, 0.90f},
        {PhonemeId::Silence, 260.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent w_hello[] = {
        {PhonemeId::ConsH, 85.0f, 1.00f, 1.02f, 0.95f}, {PhonemeId::VowelE, 150.0f, 1.00f, 1.06f, 1.00f},
        {PhonemeId::ConsL, 95.0f, 1.06f, 1.08f, 0.95f}, {PhonemeId::VowelO, 250.0f, 1.08f, 1.14f, 1.05f},
        {PhonemeId::Silence, 260.0f, 1.0f, 1.0f, 0.0f}
    };
    const PhonemeEvent w_yes_approx[] = {
        {PhonemeId::VowelI, 80.0f, 1.04f, 1.06f, 0.95f}, {PhonemeId::VowelE, 160.0f, 1.04f, 0.98f, 1.05f}, {PhonemeId::ConsS, 130.0f, 1.00f, 1.00f, 1.00f},
        {PhonemeId::Silence, 220.0f, 1.0f, 1.0f, 0.0f}
    };

    if (!append_item(engine, w_see,  4, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[0], "\"see\"",   "/s/+/i/",           "Exact match in inventory")) return false;
    if (!append_item(engine, w_she,  3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[1], "\"she\"",   "/sh/+/i/",          "Exact match in inventory")) return false;
    if (!append_item(engine, w_me,   3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[2], "\"me\"",    "/m/+/i/",           "Exact match in inventory")) return false;
    if (!append_item(engine, w_zoo,  3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[3], "\"zoo\"",   "/z/+/u/",           "Exact match in inventory")) return false;
    if (!append_item(engine, w_no,   3, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[4], "\"no\"",    "/n/+/o/",           "Approx: monophthong /o/ vs /oU/")) return false;
    if (!append_item(engine, w_moon, 4, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[5], "\"moon\"",  "/m/+/u/+/n/",       "Exact match in inventory")) return false;
    if (!append_item(engine, w_home, 4, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[6], "\"home\"",  "/h/+/o/+/m/",       "Approx: monophthong /o/ vs /oU/")) return false;
    if (!append_item(engine, w_hello,5, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[7], "\"hello\"", "/h/+/e/+/l/+/o/",   "Approx: /e/ vs /E/, /o/ vs /oU/")) return false;
    if (!append_item(engine, w_yes_approx, 4, g_diag_pcm, MAX_DIAG_SAMPLES, cursor, 26.0f, spans[8], "\"yes\"*", "/i/+/e/+/s/",     "Approx: no /j/ glide or lax /E/")) return false;

    for (const auto& sp : spans) {
        print_segment_stats(sp.label, sp.phonetic_seq, sp.accuracy_note, g_diag_pcm, sp.start_sample, sp.end_sample);
    }

    const WavSummary tot = summarize_pcm(g_diag_pcm, cursor);
    std::printf("  TOTAL: %zu samples (%.2fs), peak=%d, rms=%.4f, clips=%zu\n", cursor, tot.duration_sec, tot.peak, tot.rms, tot.clips);
    return write_wav_file("build_phase1_2_diagnostic/diag_04_word_like.wav", g_diag_pcm, cursor, SAMPLE_RATE);
}

} // namespace

int main() {
    std::printf("=== EDITH MicroTTS Phase 1.2 Diagnostic Speech Test (Unmodified Engine) ===\n");
    std::printf("Voice: EDITH_VOICE_V1 (f0=%.1f Hz, speed=%.2fx, formant=%.2fx) | Mode: Normal\n",
                EDITH_VOICE_V1.pitch, EDITH_VOICE_V1.speed, EDITH_VOICE_V1.formant_scale);

    EdithEngine engine;
    engine.set_voice(EDITH_VOICE_V1, EmotionMode::Normal);

    bool ok = true;
    ok = run_group_1_vowels(engine) && ok;
    ok = run_group_2_cv_pairs(engine) && ok;
    ok = run_group_3_repeated_syllables(engine) && ok;
    ok = run_group_4_word_like(engine) && ok;

    if (!ok) {
        std::fprintf(stderr, "Diagnostic generation FAILED.\n");
        return 1;
    }

    std::printf("\nDiagnostic WAVs written inside build_phase1_2_diagnostic/.\n");
    return 0;
}
