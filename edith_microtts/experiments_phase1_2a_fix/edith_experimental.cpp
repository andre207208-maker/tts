#include "edith_experimental.hpp"
#include <cmath>

namespace edith_exp {

using namespace edith;

namespace {

constexpr float PI_F = 3.14159265358979323846f;
constexpr float TWO_PI_F = 6.28318530717958647692f;

float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

float poly_blep(float t, float dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

// Tuned vowel table + preserved consonants stored in Flash/RODATA (0 RAM).
// Key adjustments for FormantVariant::FixedTuned:
// - /i/: damped low F1 (0.42), widened F2/F3 (240/280 Hz) so H9..H12 form a bright front cluster.
// - /e/: F1=475 (scaled 580 Hz -> H2), F2=1800 (scaled 2196 Hz -> H8) with BW=180 Hz.
// - /a/: F1=680 (scaled 830 Hz -> H3), F2=1120 (scaled 1366 Hz -> H5) with balanced BW.
// - /o/: F1=450 (scaled 549 Hz -> H2), F2=830 (scaled 1013 Hz -> H4) restoring lost F2.
// - /u/: F1=245 (scaled 299 Hz -> H1), suppressed F2=650 (0.30), trimmed gain=0.86.
constexpr PhonemeTarget FIXED_PHONEME_TABLE[static_cast<size_t>(PhonemeId::Count)] = {
    // Silence
    {
        {500.0f, 1500.0f, 2500.0f, 3500.0f},
        {100.0f, 120.0f, 160.0f, 200.0f},
        {0.0f, 0.0f, 0.0f, 0.0f},
        0.0f, 0.0f, 0.0f,
        3000.0f, 800.0f,
        5.0f, 5.0f, 0.0f, 5.0f,
        0.0f, false
    },
    // VowelA (/a/)
    {
        {680.0f, 1120.0f, 2480.0f, 3500.0f},
        {120.0f, 140.0f, 190.0f, 240.0f},
        {0.92f, 0.88f, 0.36f, 0.16f},
        1.00f, 0.05f, 0.00f,
        3500.0f, 900.0f,
        14.0f, 22.0f, 0.88f, 26.0f,
        0.92f, true
    },
    // VowelE (/e/)
    {
        {475.0f, 1800.0f, 2580.0f, 3650.0f},
        {125.0f, 180.0f, 220.0f, 260.0f},
        {0.76f, 0.96f, 0.48f, 0.20f},
        1.00f, 0.05f, 0.00f,
        3500.0f, 900.0f,
        14.0f, 20.0f, 0.88f, 25.0f,
        0.94f, true
    },
    // VowelI (/i/)
    {
        {240.0f, 2200.0f, 2900.0f, 3800.0f},
        {95.0f, 240.0f, 280.0f, 300.0f},
        {0.42f, 1.00f, 0.82f, 0.32f},
        1.00f, 0.06f, 0.00f,
        3800.0f, 900.0f,
        14.0f, 20.0f, 0.88f, 25.0f,
        0.96f, true
    },
    // VowelO (/o/)
    {
        {450.0f, 830.0f, 2380.0f, 3420.0f},
        {120.0f, 145.0f, 200.0f, 240.0f},
        {0.84f, 0.62f, 0.22f, 0.12f},
        1.00f, 0.05f, 0.00f,
        3200.0f, 900.0f,
        15.0f, 22.0f, 0.88f, 28.0f,
        0.96f, true
    },
    // VowelU (/u/)
    {
        {245.0f, 650.0f, 2220.0f, 3340.0f},
        {95.0f, 110.0f, 180.0f, 220.0f},
        {1.00f, 0.30f, 0.10f, 0.05f},
        1.00f, 0.06f, 0.00f,
        3000.0f, 900.0f,
        15.0f, 22.0f, 0.86f, 28.0f,
        0.86f, true
    },
    // ConsM
    {
        {265.0f, 1080.0f, 2200.0f, 3200.0f},
        {50.0f, 110.0f, 160.0f, 210.0f},
        {0.90f, 0.24f, 0.12f, 0.06f},
        0.92f, 0.04f, 0.00f,
        2800.0f, 900.0f,
        12.0f, 16.0f, 0.74f, 18.0f,
        0.72f, true
    },
    // ConsN
    {
        {280.0f, 1460.0f, 2450.0f, 3380.0f},
        {50.0f, 115.0f, 165.0f, 210.0f},
        {0.88f, 0.28f, 0.14f, 0.08f},
        0.92f, 0.04f, 0.00f,
        3000.0f, 900.0f,
        12.0f, 15.0f, 0.74f, 18.0f,
        0.72f, true
    },
    // ConsL
    {
        {340.0f, 1180.0f, 2650.0f, 3550.0f},
        {60.0f, 95.0f, 145.0f, 195.0f},
        {0.92f, 0.56f, 0.26f, 0.12f},
        0.98f, 0.05f, 0.00f,
        3200.0f, 900.0f,
        12.0f, 15.0f, 0.80f, 20.0f,
        0.84f, true
    },
    // ConsZ
    {
        {265.0f, 1620.0f, 2580.0f, 3600.0f},
        {55.0f, 110.0f, 160.0f, 210.0f},
        {0.78f, 0.42f, 0.22f, 0.12f},
        0.76f, 0.05f, 0.58f,
        4900.0f, 1200.0f,
        12.0f, 15.0f, 0.80f, 18.0f,
        0.78f, true
    },
    // ConsS
    {
        {400.0f, 1700.0f, 2700.0f, 3900.0f},
        {100.0f, 140.0f, 180.0f, 220.0f},
        {0.05f, 0.12f, 0.15f, 0.20f},
        0.00f, 0.04f, 0.96f,
        5500.0f, 1250.0f,
        14.0f, 16.0f, 0.82f, 20.0f,
        0.52f, false
    },
    // ConsSh
    {
        {380.0f, 1950.0f, 2650.0f, 3500.0f},
        {95.0f, 130.0f, 160.0f, 200.0f},
        {0.06f, 0.20f, 0.24f, 0.16f},
        0.00f, 0.08f, 0.92f,
        2850.0f, 950.0f,
        16.0f, 18.0f, 0.82f, 22.0f,
        0.58f, false
    },
    // ConsH
    {
        {520.0f, 1450.0f, 2500.0f, 3550.0f},
        {90.0f, 130.0f, 180.0f, 240.0f},
        {0.55f, 0.65f, 0.40f, 0.22f},
        0.00f, 0.85f, 0.15f,
        3600.0f, 1400.0f,
        14.0f, 16.0f, 0.72f, 18.0f,
        0.60f, true
    }
};

PhonemeTarget lerp_target(const PhonemeTarget& a, const PhonemeTarget& b, float t) {
    PhonemeTarget out = b;
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        out.f_hz[i] = lerpf(a.f_hz[i], b.f_hz[i], t);
        out.bw_hz[i] = lerpf(a.bw_hz[i], b.bw_hz[i], t);
        out.f_amp[i] = lerpf(a.f_amp[i], b.f_amp[i], t);
    }
    out.voicing = lerpf(a.voicing, b.voicing, t);
    out.aspiration = lerpf(a.aspiration, b.aspiration, t);
    out.frication = lerpf(a.frication, b.frication, t);
    out.fric_hz = lerpf(a.fric_hz, b.fric_hz, t);
    out.fric_bw_hz = lerpf(a.fric_bw_hz, b.fric_bw_hz, t);
    out.gain = lerpf(a.gain, b.gain, t);
    return out;
}

} // namespace

// --- ExpGlottalOscillator ---

void ExpGlottalOscillator::reset() {
    phase_ = 0.0f;
    tilt_lp_ = 0.0f;
}

float ExpGlottalOscillator::process(float freq_hz,
                                    float brightness,
                                    float vibrato_phase,
                                    float vibrato_depth,
                                    OscVariant variant) {
    const float vib = 1.0f + vibrato_depth * std::sin(vibrato_phase);
    const float f = clampf(freq_hz * vib, 50.0f, 1200.0f);
    const float dt = f / static_cast<float>(SAMPLE_RATE);

    phase_ += dt;
    if (phase_ >= 1.0f) {
        phase_ -= 1.0f;
    }

    // Rising sawtooth: s(phi) = -(2/pi) * sum_{k>=1} sin(2*pi*k*phi) / k
    float saw = 2.0f * phase_ - 1.0f;
    saw -= poly_blep(phase_, dt);

    const float fundamental = std::sin(TWO_PI_F * phase_);
    float raw_glottal = 0.0f;
    float tilt_cutoff = 0.0f;

    if (variant == OscVariant::OldPhase12A) {
        // Original buggy sign mixture: -0.4329 + 0.3200 cancels 74% of H1
        raw_glottal = (0.68f * saw) + (0.32f * fundamental);
        tilt_cutoff = 900.0f + clampf(brightness, 0.0f, 1.0f) * 2400.0f;
    } else {
        // Fixed Fourier phase alignment: falling saw (-saw) has +sin harmonics,
        // so +0.20*sin adds constructively to +0.80*(2/pi)*sin for H1 > H2 > H3.
        const float falling_saw = -saw;
        raw_glottal = (0.80f * falling_saw) + (0.20f * fundamental);
        tilt_cutoff = 1100.0f + clampf(brightness, 0.0f, 1.0f) * 2600.0f;
    }

    const float alpha = 1.0f - std::exp(-TWO_PI_F * tilt_cutoff / static_cast<float>(SAMPLE_RATE));
    tilt_lp_ += alpha * (raw_glottal - tilt_lp_);
    return tilt_lp_;
}

// --- ExperimentalEngine ---

ExperimentalEngine::ExperimentalEngine() {
    set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    reset_state();
}

void ExperimentalEngine::set_config(const ExperimentConfig& cfg) {
    cfg_ = cfg;
    EdithVoice v = base_voice_;
    v.pitch = cfg.f0_hz;
    set_voice(v, mode_);
}

void ExperimentalEngine::set_voice(const EdithVoice& voice, EmotionMode mode) {
    base_voice_ = voice;
    mode_ = mode;
    active_voice_ = apply_emotion_mode(voice, mode);
    cur_pitch_hz_ = active_voice_.pitch;
}

void ExperimentalEngine::reset_state() {
    osc_.reset();
    noise_.reset(0xED174001u);
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        formants_[i].reset();
    }
    fricative_filter_.reset();
    env_.reset();
    cur_state_ = get_target(PhonemeId::Silence);
    has_state_ = false;
    vibrato_phase_ = 0.0f;
    cur_pitch_hz_ = active_voice_.pitch;
    prev_glottal_ = 0.0f;
    max_raw_mix_ = 0.0f;
}

const PhonemeTarget& ExperimentalEngine::get_target(PhonemeId id) const {
    if (cfg_.formants == FormantVariant::OldPhase12A) {
        return get_phoneme_target(id);
    }
    const size_t idx = static_cast<size_t>(id);
    if (idx >= static_cast<size_t>(PhonemeId::Count)) {
        return FIXED_PHONEME_TABLE[0];
    }
    return FIXED_PHONEME_TABLE[idx];
}

PhonemeTarget ExperimentalEngine::scale_target(const PhonemeTarget& raw, const EdithVoice& v) const {
    PhonemeTarget scaled = raw;
    if (raw.scale_formants) {
        for (size_t i = 0; i < NUM_FORMANTS; ++i) {
            scaled.f_hz[i] = clampf(raw.f_hz[i] * v.formant_scale, 120.0f, 8800.0f);
        }
    }
    const float bright_delta = (v.brightness - 0.5f) * 0.45f;
    scaled.f_amp[2] = clampf(raw.f_amp[2] * (1.0f + bright_delta), 0.0f, 1.0f);
    scaled.f_amp[3] = clampf(raw.f_amp[3] * (1.0f + bright_delta * 1.4f), 0.0f, 1.0f);

    if (cfg_.formants == FormantVariant::FixedTuned && raw.scale_formants) {
        // Mild Q-aware compensation ((fc/bw)/6)^0.25 at control rate so higher-Q
        // RBJ constant-0dB-peak formants maintain natural spectral projection.
        for (size_t i = 0; i < NUM_FORMANTS; ++i) {
            const float bw = (scaled.bw_hz[i] > 25.0f) ? scaled.bw_hz[i] : 25.0f;
            const float q_norm = (scaled.f_hz[i] / bw) / 6.0f;
            const float q_lift = clampf(std::sqrt(std::sqrt(q_norm)), 0.78f, 1.45f);
            scaled.f_amp[i] *= q_lift;
        }
    }
    return scaled;
}

void ExperimentalEngine::update_filters_from_state(const PhonemeTarget& state) {
    const float fs = static_cast<float>(SAMPLE_RATE);
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        formants_[i].set_params(state.f_hz[i], state.bw_hz[i], fs);
    }
    fricative_filter_.set_params(state.fric_hz, state.fric_bw_hz, fs);
}

float ExperimentalEngine::step_sample(const PhonemeTarget& state, float pitch_hz, float env_amp) {
    vibrato_phase_ += TWO_PI_F * 5.2f / static_cast<float>(SAMPLE_RATE);
    if (vibrato_phase_ >= TWO_PI_F) {
        vibrato_phase_ -= TWO_PI_F;
    }
    const float vib_depth = 0.005f + 0.015f * clampf(active_voice_.emotion_level, 0.0f, 1.0f);

    const float glottal = osc_.process(pitch_hz, active_voice_.brightness, vibrato_phase_, vib_depth, cfg_.osc);

    // Lip radiation coefficient: r=0.72 in old Phase 1.2A vs r=0.90 in fixed variant
    // for a balanced +6 dB/oct upper-harmonic lift against glottal rolloff.
    const float rad_r = (cfg_.osc == OscVariant::OldPhase12A) ? 0.72f : 0.90f;
    const float glottal_rad = glottal - rad_r * prev_glottal_;
    prev_glottal_ = glottal;

    const float white_noise = noise_.next_white();
    const float shaped_noise = noise_.next_shaped(active_voice_.brightness);

    const float breath_amt = clampf(state.aspiration + active_voice_.breathiness * state.voicing, 0.0f, 1.0f);
    const float tract_in = state.voicing * glottal_rad + breath_amt * 0.42f * shaped_noise;

    float formant_sum = 0.0f;
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        const float sign = (i & 1u) ? -1.0f : 1.0f;
        formant_sum += sign * state.f_amp[i] * formants_[i].process(tract_in);
    }
    const float bank_gain = (cfg_.osc == OscVariant::OldPhase12A) ? 4.80f : 6.20f;
    formant_sum *= bank_gain;

    const float fric_out = state.frication * 0.55f * fricative_filter_.process(white_noise);
    const float raw_mix = (formant_sum + fric_out) * state.gain * env_amp;
    const float abs_raw = (raw_mix < 0.0f) ? -raw_mix : raw_mix;
    if (abs_raw > max_raw_mix_) {
        max_raw_mix_ = abs_raw;
    }
    return soft_limit(raw_mix * 0.95f);
}

size_t ExperimentalEngine::render_sequence(const PhonemeEvent* events,
                                           size_t event_count,
                                           int16_t* out_pcm,
                                           size_t max_samples,
                                           float transition_ms) {
    if (!events || event_count == 0 || !out_pcm || max_samples == 0) {
        return 0;
    }

    max_raw_mix_ = 0.0f;
    size_t written = 0;
    const float fs = static_cast<float>(SAMPLE_RATE);

    for (size_t e = 0; e < event_count && written < max_samples; ++e) {
        const PhonemeEvent& ev = events[e];
        const PhonemeTarget& raw_target = get_target(ev.phoneme);
        const PhonemeTarget target = scale_target(raw_target, active_voice_);

        const float scaled_ms = clampf(ev.duration_ms / active_voice_.speed, 12.0f, 3000.0f);
        uint32_t total_samples = static_cast<uint32_t>(scaled_ms * fs / 1000.0f);
        if (total_samples == 0u) total_samples = 1u;
        if (written + total_samples > max_samples) {
            total_samples = static_cast<uint32_t>(max_samples - written);
        }

        const bool prev_is_sound = (e > 0) && (events[e - 1].phoneme != PhonemeId::Silence);
        const bool next_is_sound = (e + 1 < event_count) && (events[e + 1].phoneme != PhonemeId::Silence);
        const bool cur_is_sound = (ev.phoneme != PhonemeId::Silence);

        const float eff_attack = (cur_is_sound && prev_is_sound) ? 4.0f : target.attack_ms;
        const float eff_release = (cur_is_sound && next_is_sound) ? 6.0f : target.release_ms;

        env_.configure(total_samples, eff_attack, target.decay_ms, target.sustain_level, eff_release);

        if (!has_state_) {
            cur_state_ = target;
            has_state_ = true;
            cur_pitch_hz_ = active_voice_.pitch * ev.pitch_start_mul;
        }

        const PhonemeTarget start_state = cur_state_;
        uint32_t trans_samples = static_cast<uint32_t>(clampf(transition_ms, 4.0f, 120.0f) * fs / 1000.0f);
        if (trans_samples > (total_samples * 45u) / 100u) {
            trans_samples = (total_samples * 45u) / 100u;
        }
        if (trans_samples == 0u) trans_samples = 1u;
        const uint32_t tail_start = (total_samples > trans_samples) ? (total_samples - trans_samples) : 0u;

        float mode_end_bias = 1.0f;
        if (mode_ == EmotionMode::Happy) mode_end_bias = 1.04f;
        else if (mode_ == EmotionMode::Sad) mode_end_bias = 0.95f;
        else if (mode_ == EmotionMode::Excited) mode_end_bias = 1.06f;

        const float pitch_start = active_voice_.pitch * ev.pitch_start_mul;
        const float pitch_end = active_voice_.pitch * ev.pitch_end_mul * mode_end_bias;
        const float stress = clampf(ev.stress, 0.0f, 1.3f);

        uint32_t i = 0;
        while (i < total_samples) {
            const float pos = static_cast<float>(i) / static_cast<float>(total_samples);
            const float trans_t = (i < trans_samples)
                                      ? (static_cast<float>(i) / static_cast<float>(trans_samples))
                                      : 1.0f;
            const float smooth_t = 0.5f * (1.0f - std::cos(PI_F * trans_t));
            cur_state_ = lerp_target(start_state, target, smooth_t);
            update_filters_from_state(cur_state_);

            const float target_pitch = lerpf(pitch_start, pitch_end, pos);
            cur_pitch_hz_ = lerpf(cur_pitch_hz_, target_pitch, 0.35f);

            const uint32_t block_len = ((total_samples - i) < CONTROL_BLOCK_SIZE)
                                           ? (total_samples - i)
                                           : static_cast<uint32_t>(CONTROL_BLOCK_SIZE);

            for (uint32_t b = 0; b < block_len; ++b) {
                float env_val = env_.next();

                float head_blend = 0.0f;
                if (cur_is_sound && prev_is_sound && i < trans_samples) {
                    const float head_t = static_cast<float>(i) / static_cast<float>(trans_samples);
                    head_blend = 0.5f * (1.0f + std::cos(PI_F * head_t));
                }

                float tail_blend = 0.0f;
                if (cur_is_sound && next_is_sound && i >= tail_start) {
                    const uint32_t tail_len = total_samples - tail_start;
                    const float tail_t = (tail_len > 1u)
                                             ? (static_cast<float>(i - tail_start) / static_cast<float>(tail_len - 1u))
                                             : 1.0f;
                    tail_blend = 0.5f * (1.0f - std::cos(PI_F * tail_t));
                }

                const float edge_blend = (head_blend > tail_blend) ? head_blend : tail_blend;
                if (edge_blend > 0.0f) {
                    const float floor_env = 0.58f + 0.42f * env_val;
                    env_val = lerpf(env_val, floor_env, edge_blend);
                }

                float sample_f = 0.0f;
                if (ev.phoneme == PhonemeId::Silence) {
                    prev_glottal_ = 0.0f;
                } else {
                    sample_f = step_sample(cur_state_, cur_pitch_hz_, env_val * stress);
                }

                const float clamped = clampf(sample_f, -0.999f, 0.999f);
                out_pcm[written++] = static_cast<int16_t>(clamped * 32767.0f);
                ++i;
            }
        }
    }

    return written;
}

} // namespace edith_exp
