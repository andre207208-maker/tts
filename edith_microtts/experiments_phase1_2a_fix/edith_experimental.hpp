#ifndef EDITH_EXPERIMENTAL_HPP
#define EDITH_EXPERIMENTAL_HPP

#include "edith_dsp.hpp"
#include "edith_phonemes.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include <cstddef>
#include <cstdint>

namespace edith_exp {

enum class OscVariant : uint8_t {
    OldPhase12A = 0, // 0.68*saw + 0.32*sin, tilt=900+2400*b, rad_r=0.72
    FixedFourier = 1 // 0.80*(-saw) + 0.20*sin, tilt=1100+2600*b, rad_r=0.90
};

enum class FormantVariant : uint8_t {
    OldPhase12A = 0, // Current src/edith_phonemes.cpp table, no Q-comp
    FixedTuned = 1   // Harmonic-aligned vowel formants + wider F2/F3 + Q^0.25 comp
};

struct ExperimentConfig {
    OscVariant osc = OscVariant::OldPhase12A;
    FormantVariant formants = FormantVariant::OldPhase12A;
    float f0_hz = 272.0f;
};

class ExpGlottalOscillator {
public:
    void reset();
    float process(float freq_hz,
                  float brightness,
                  float vibrato_phase,
                  float vibrato_depth,
                  OscVariant variant);

private:
    float phase_ = 0.0f;
    float tilt_lp_ = 0.0f;
};

// Isolated experimental engine mirroring EdithEngine's zero-heap ESP32 layout.
class ExperimentalEngine {
public:
    ExperimentalEngine();

    void set_config(const ExperimentConfig& cfg);
    void set_voice(const edith::EdithVoice& voice, edith::EmotionMode mode = edith::EmotionMode::Normal);
    const edith::EdithVoice& active_voice() const { return active_voice_; }
    const ExperimentConfig& config() const { return cfg_; }

    size_t render_sequence(const edith::PhonemeEvent* events,
                           size_t event_count,
                           int16_t* out_pcm,
                           size_t max_samples,
                           float transition_ms = 26.0f);

    void reset_state();

    // Diagnostic telemetry for last render_sequence() call
    float last_max_raw_mix() const { return max_raw_mix_; }

private:
    ExperimentConfig cfg_{};
    edith::EdithVoice base_voice_{};
    edith::EdithVoice active_voice_{};
    edith::EmotionMode mode_ = edith::EmotionMode::Normal;

    ExpGlottalOscillator osc_;
    edith::NoiseGenerator noise_;
    edith::FormantFilter formants_[edith::NUM_FORMANTS];
    edith::FormantFilter fricative_filter_;
    edith::AdsrEnvelope env_;

    edith::PhonemeTarget cur_state_{};
    bool has_state_ = false;
    float vibrato_phase_ = 0.0f;
    float cur_pitch_hz_ = 272.0f;
    float prev_glottal_ = 0.0f;
    float max_raw_mix_ = 0.0f;

    const edith::PhonemeTarget& get_target(edith::PhonemeId id) const;
    edith::PhonemeTarget scale_target(const edith::PhonemeTarget& raw, const edith::EdithVoice& v) const;
    void update_filters_from_state(const edith::PhonemeTarget& target);
    float step_sample(const edith::PhonemeTarget& state, float pitch_hz, float env_amp);
};

} // namespace edith_exp

#endif // EDITH_EXPERIMENTAL_HPP
