#ifndef EDITH_ENGINE_HPP
#define EDITH_ENGINE_HPP

#include "edith_dsp.hpp"
#include "edith_phonemes.hpp"
#include "edith_tuning.hpp"
#include "edith_types.hpp"
#include "edith_voice.hpp"
#include <cstddef>
#include <cstdint>

namespace edith {

// Streaming mathematical speech synthesizer engine.
// Zero dynamic memory allocation: all DSP state lives inside the instance.
class EdithEngine {
public:
    EdithEngine();

    void set_voice(const EdithVoice& voice, EmotionMode mode = EmotionMode::Normal);
    void set_tuning(const VoiceTuningProfile& profile, EmotionMode mode = EmotionMode::Normal);
    const EdithVoice& active_voice() const { return active_voice_; }
    const VoiceTuningProfile& active_tuning() const { return *tuning_; }
    EmotionMode active_mode() const { return mode_; }

    // Renders a single PhonemeEvent into an int16_t PCM buffer.
    // Returns the number of samples actually written (<= max_samples).
    size_t render_phoneme(const PhonemeEvent& ev,
                          int16_t* out_pcm,
                          size_t max_samples);

    // Renders a sequence of PhonemeEvents with smooth coarticulation
    // transitions across phoneme boundaries.
    // Returns total samples written (<= max_samples).
    size_t render_sequence(const PhonemeEvent* events,
                           size_t event_count,
                           int16_t* out_pcm,
                           size_t max_samples,
                           float transition_ms = 26.0f);

    // Resets oscillator, filter delays, and coarticulation state.
    void reset_state();

private:
    EdithVoice base_voice_{};
    EdithVoice active_voice_{};
    EmotionMode mode_ = EmotionMode::Normal;
    const VoiceTuningProfile* tuning_ = &TUNING_VARIANT_A_REF;

    GlottalOscillator osc_;
    NoiseGenerator noise_;
    FormantFilter formants_[NUM_FORMANTS];
    FormantFilter fricative_filter_;
    AdsrEnvelope env_;

    // Smoothed acoustic state for coarticulation across phonemes
    PhonemeTarget cur_state_{};
    bool has_state_ = false;
    float vibrato_phase_ = 0.0f;
    float cur_pitch_hz_ = 272.0f;
    float prev_glottal_ = 0.0f;

    const PhonemeTarget& resolve_target(PhonemeId id) const;
    const PhonemeTarget* resolve_diphthong_end(PhonemeId id) const;

    // Updates biquad filter coefficients from smoothed state
    void update_filters_from_state(const PhonemeTarget& target);

    // Synthesizes one control block (<= CONTROL_BLOCK_SIZE samples)
    float step_sample(const PhonemeTarget& state, float pitch_hz, float env_amp);
};

} // namespace edith

#endif // EDITH_ENGINE_HPP
